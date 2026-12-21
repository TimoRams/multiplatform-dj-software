#include "LinkSource.h"
#include "LinkCatalog.h"
#include <QFileInfo>
#include <QNetworkDatagram>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QBuffer>
#include <QImageReader>
#include <QThreadPool>
#include <QPointer>
#include <cmath>
#include <QElapsedTimer>
#ifdef Q_OS_LINUX
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <QUdpSocket>

namespace djlink
{
namespace
{
    QByteArray words(std::initializer_list<quint32> items)
    {
        QByteArray bytes;
        for (auto v : items)
            bytes += be(v);
        return bytes;
    }
    QByteArray opaque(const QByteArray& data)
    {
        return be(data.size()) + data + QByteArray((4 - data.size() % 4) % 4, 0);
    }
}

// RPC v2, portmapper, mount v1, NFS v2. Expose one read-only file and no
// physical directory. Reject malformed credentials and cap every read.
QByteArray Export::rpc(QByteArrayView p, int service, quint16 mount, quint16 nfs, QFile& file,
        const QByteArray& accessGroup, LinkCatalog* catalog) const
{
    if (p.size() < 40 || word(p, 4) != 0 || word(p, 8) != 2 || word(p, 12) != quint32(service))
        return { };
    const auto proc = word(p, 20);
    const auto header = words({ word(p, 0), 1, 0, 0, 0, 0 });
    const auto request = p;
    p = p.sliced(24);
    for (int i = 0; i < 2; ++i) {
        if (p.size() < 8 || word(p, 4) > 400)
            return { };
        const int length = 8 + ((word(p, 4) + 3) & ~3u);
        if (length > p.size())
            return { };
        p = p.sliced(length);
    }
    if (!proc)
        return header;
    if (service == 100000 && proc == 3 && p.size() >= 16)
        return header + be(word(p, 0) == 100005 ? mount : word(p, 0) == 100003 ? nfs : 0);
    const QByteArray root(32, 0);
    const QByteArray handle = be(id) + QByteArray(28, 0);
    if (service == 100005) {
        if (proc == 5)
            return header + be(1) + opaque("/C/") + be(1) + opaque(accessGroup) + words({ 0, 0 });
        if (proc == 1)
            return header + be(0) + root;
        if (proc == 3 || proc == 4)
            return header;
        return { };
    }
    if (service != 100003 || p.size() < 32)
        return { };
    if (catalog) {
        if (const auto* selected = catalog->lookup(p, proc)) {
            if (auto* stream = catalog->open(*selected))
                return selected->rpc(request, service, mount, nfs, *stream, accessGroup);
            return header + be(70);
        }
        if (p.first(32) != root || proc == 6)
            return header + be(70);
    }
    // CDJs advance by the requested range. An 8 KiB short read in the
    // middle of a 32 KiB request leaves holes in the player's audio cache.
    constexpr quint32 maxRead = 0xfc00;
    const quint32 size = catalog ? 0 : file.size();
    auto attrs = [&](bool dir) {
        return words({ dir ? 2u : 1u, dir ? 0040555u : 0100444u, 1, 0, 0, dir ? 0u : size, 8192, 0,
            quint32((quint64(size) + 511) / 512), 1, dir ? 0u : id, 0, 0, 0, 0, 0, 0 });
    };
    const bool dir = p.first(32) == root;
    if (!dir && p.first(32) != handle)
        return header + be(70);
    if (proc == 1)
        return header + be(0) + attrs(dir);
    if (proc == 17)
        return header + words({ 0, maxRead, 8192, size / 8192 + 1, 0, 0 });
    if (proc == 4 && dir && p.size() >= 36 && word(p, 32) <= 256 && p.size() >= 36 + word(p, 32)) {
        auto name = p.sliced(36, word(p, 32)).toByteArray();
        name.replace(QByteArray(1, 0), QByteArray { });
        if (name == "C" || name == ".")
            return header + be(0) + root + attrs(true);
        if (!catalog && (name == alias || name == "/" + alias))
            return header + be(0) + handle + attrs(false);
    }
    if (proc == 6 && !dir && p.size() >= 44) {
        const auto offset = word(p, 32);
        if (offset >= size || !word(p, 36))
            return header + be(0) + attrs(false) + be(0);
        if (!file.seek(offset))
            return header + be(5);
        const auto count = qMin(qMin(word(p, 36), maxRead), size - offset);
        const auto data = file.read(count);
        if (!count || data.size() != count || file.error() != QFile::NoError)
            return header + be(5);
        return header + be(0) + attrs(false) + opaque(data);
    }
    return header + be(2);
}

static QByteArray little(quint32 n)
{
    QByteArray bytes(4, Qt::Uninitialized);
    qToLittleEndian(n, bytes.data());
    return bytes;
}

void Export::setArtwork(const QByteArray& encoded)
{
    if (encoded.isEmpty() || encoded.size() > 24 * 1024 * 1024)
        return;
    QBuffer buffer;
    buffer.setData(encoded);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto size = reader.size();
    if (!size.isValid() || qint64(size.width()) * size.height() > 32000000)
        return;
    reader.setAutoTransform(true);
    reader.setScaledSize(size.scaled(240, 240, Qt::KeepAspectRatioByExpanding));
    const auto image = reader.read();
    if (image.isNull())
        return;
    const auto square = image.copy((image.width()-240)/2, (image.height()-240)/2, 240, 240)
                            .convertToFormat(QImage::Format_RGB32);
    auto jpeg = [](const QImage& input) {
        QBuffer output;
        output.open(QIODevice::WriteOnly);
        return input.save(&output, "JPEG", 90) ? output.data() : QByteArray{};
    };
    mediumCover = jpeg(square);
    smallCover = jpeg(square.scaled(80, 80, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
}

void Export::setGrid(const QList<QPair<double, int>>& markers)
{
    grid.clear();
    // BrockDJ extends a grid before time zero for cueing. CDJs use unsigned
    // absolute milliseconds. Retain the original beat-in-bar after trimming.
    qsizetype first = 0;
    while (first < markers.size() && markers[first].first < 0)
        ++first;
    const auto count = markers.size() - first;
    if (!count || count > 65535)
        return;
    QByteArray entries;
    entries.reserve(count * 16);
    double previous = -1;
    for (auto i = first; i < markers.size(); ++i) {
        const auto [time, beat] = markers[i];
        if (!std::isfinite(time) || time <= previous || time < 0 || time > 65535 || beat < 1 || beat > 255)
            return;
        const double interval = i + 1 < markers.size() ? markers[i+1].first - time : time - previous;
        const int tempo = count == 1 ? bpm100
            : (std::isfinite(interval) && interval >= 0.092 ? qRound(6000 / interval) : 0);
        if (tempo <= 0 || tempo > 65535)
            return;
        entries += char(beat);
        entries += char(0);
        entries += little(tempo).left(2);
        entries += little(qRound(time * 1000));
        entries += QByteArray(8, char(255));
        previous = time;
    }
    grid = little(0x80000) + little(count) + little(entries.size()) + little(1) + little(1) + entries;
}

void Export::setWaveform(QByteArray rgb, QByteArray levels)
{
    const int count = rgb.size() / 2;
    if (!count || count > 512 * 1024 || rgb.size() != count * 2 || levels.size() != count * 3)
        return;
    columns = std::move(rgb);
    bands = std::move(levels);
    mono = little(count) + little(1) + little(count) + little(150) + little(1);
    mono.reserve(20 + count);
    for (int i = 0; i < count; ++i) {
        const auto height = (byte(columns, 2*i+1) >> 2) & 31;
        const auto brightness = (byte(columns, 2*i+1) >> 7) | ((byte(columns, 2*i) & 3) << 1);
        mono += char(height | (brightness << 5));
    }
    preview = QByteArray(904, 0);
    rgbOverview.clear();
    bandOverview.clear();
    for (int i = 0; i < 1200; ++i) {
        const int start = i * count / 1200;
        const int end = qMax(start + 1, (i+1) * count / 1200);
        int height = 0, low = 0, mid = 0, high = 0;
        for (int j = start; j < end; ++j) {
            height = qMax(height, byte(mono, 20+j) & 31);
            low = qMax(low, int(byte(bands, 3*j)));
            mid = qMax(mid, int(byte(bands, 3*j+1)));
            high = qMax(high, int(byte(bands, 3*j+2)));
        }
        const char color[] = {char(height * 127 / 31), 0, 0, char(low), char(mid), char(high)};
        rgbOverview.append(color, 6);
        bandOverview.append(color+3, 3);
        const int k = 2 * (i / 3);
        preview[k] = char(qMax(int(preview[k]), qMax(1, height)));
        preview[k+1] = char(qMax(int(preview[k+1]), high * 7 / 127));
        const int tiny = 800 + i/12;
        preview[tiny] = char(qMax(int(preview[tiny]), qMax(1, height / 2)));
    }
    preview.replace(900, 4, be(0x9eeb7810));
}

int Export::mediaCost() const
{
    return 1024 + preview.size() + columns.size() + rgbOverview.size() + bandOverview.size()
        + bands.size() + mono.size() + grid.size() + smallCover.size() + mediumCover.size();
}

// The outer byte count is LE and covers the aligned buffer. ANLZ's own
// lengths are BE and exclude alignment padding.
static QByteArray atom(const char* type, quint32 stride, quint32 flags, const QByteArray& data)
{
    if (data.isEmpty())
        return {};
    const quint32 header = flags == 0xffffffffu ? 20 : 24;
    auto result = QByteArray(type, 4) + words({header, header + quint32(data.size()), stride, quint32(data.size())/stride});
    if (header == 24)
        result += be(flags);
    result += data;
    result += QByteArray((4 - result.size() % 4) % 4, 0);
    return little(result.size()) + result;
}

void Export::addCue(int slot, double start, double end, QString label, QString color)
{
    if (slot < 0 || slot > 8 || !std::isfinite(start) || !std::isfinite(end)
        || start < 0 || start > 65535 || end > 65535 || (end != 0 && end <= start))
        return;
    const int ms = qRound(start * 1000), out = qRound(end * 1000);
    if (end && out <= ms)
        return;
    int index = 0, memory = 0;
    for (const auto& value : std::as_const(cues)) {
        const auto cue = value.toMap();
        const int other = cue.value("slot").toInt(), time = cue.value("ms").toInt();
        if (other == slot && (slot || (time == ms && cue.value("endMs").toInt() == out)))
            return;
        if (!other)
            ++memory;
        if (slot ? other && other < slot : other || time <= ms)
            ++index;
    }
    if (!slot && memory >= 10)
        return;
    label = label.remove(QChar::Null).left(64);
    if (!label.isEmpty() && label.back().isHighSurrogate())
        label.chop(1);
    cues.insert(index, QVariantMap{{"slot", slot}, {"ms", ms}, {"endMs", out},
                                   {"label", label}, {"color", color.left(9)}});
}

void Export::addPerformance(const QVariantList& memory, const QVariantList& loops)
{
    for (const auto& value : loops) {
        const auto loop = value.toMap();
        if (loop.value("set").toBool() && loop.value("outSec").toDouble() > 0)
            addCue(0, loop.value("inSec", -1).toDouble(), loop.value("outSec").toDouble(),
                   loop.value("label").toString(), loop.value("color").toString());
    }
    for (const auto& value : memory) {
        const auto cue = value.toMap();
        addCue(0, cue.value("positionSec", -1).toDouble(), 0, cue.value("label").toString(), cue.value("color").toString());
    }
}

// Extended players use milliseconds and UTF-16LE. Older players read
// memory first, then A-C, in 150 Hz frames with an exact time sidecar.
static void encodeCues(const QVariantList& cues, bool extended, QByteArray& entries,
                       QByteArray& times, int& hot, int& memory)
{
    const int totalMemory = std::count_if(cues.begin(), cues.end(), [](const QVariant& cue) {
        return !cue.toMap().value("slot").toInt();
    });
    for (int i = 0; i < cues.size(); ++i) {
        const int index = extended ? i : (i + cues.size() - totalMemory) % cues.size();
        const auto cue = cues[index].toMap();
        const int slot = cue.value("slot").toInt();
        const int ms = cue.value("ms").toInt(), end = cue.value("endMs").toInt();
        if (!extended) {
            if (slot > 3)
                continue;
            entries += little(0x100 | (slot << 16) | int(end > 0)) + QByteArray(8, 0)
                + little(ms * 3 / 20) + little(end ? qMax(0, end * 3 / 20 - 1) : 0) + QByteArray(16, 0);
            times += little(ms) + little(end ? end : ms);
        } else {
            const QString label = cue.value("label").toString();
            const int bytes = label.isEmpty() ? 0 : (label.size() + 1) * 2;
            QByteArray record(0x7c + bytes, 0);
            auto put = [&](int pos, quint32 n) { qToLittleEndian(n, record.data() + pos); };
            put(0, record.size());
            record[4] = slot;
            record[6] = end ? 2 : 1;
            qToLittleEndian<quint16>(1000, record.data() + 10);
            put(12, ms);
            put(16, end ? quint32(end) : 0xffffffffu);
            qToLittleEndian<quint16>(slot || !memory ? 0xffff : memory - 1, record.data() + 32);
            qToLittleEndian<quint16>(slot || memory + 1 >= totalMemory ? 0xffff : memory + 1, record.data() + 34);
            record[0x34] = 0x56;
            qToLittleEndian<quint16>(bytes, record.data() + 0x48);
            qToLittleEndian<quint16>(label.utf16(), label.size(), record.data() + 0x4a);
            const int at = 0x4a + bytes;
            record[at] = 0x2c;
            const QColor color(cue.value("color").toString());
            if (slot && color.isValid()) {
                record[at + 5] = char(color.red());
                record[at + 6] = char(color.green());
                record[at + 7] = char(color.blue());
            }
            entries += record;
        }
        slot ? ++hot : ++memory;
    }
}

QByteArray Export::reply(const Message& m, QList<QVariantList>& menu, qint64 size, bool saved) const
{
    auto send = [&](quint16 type, QVariantList args) { return Message { m.id, type, args }.encode(); };
    if (!m.type && m.args.size() == 2)
        return send(0, { 17, m.args[1] });
    if (!m.type)
        return send(0x4000, { 0, 17 });
    // CDJ-3000 clears track filtering before opening a source.
    if (m.type == 0x3007 && m.args.size() >= 2 && !m.args[1].toUInt())
        return send(0x4000, { m.type, 0 });
    auto blob = [&](quint16 type, const QByteArray& data, int tail = -1) {
        QVariantList args {m.type, data.isEmpty() ? 50 : 0, int(data.size()), data};
        if (tail >= 0)
            args.append(tail);
        return send(type, args);
    };
    const bool match = id && m.args.value(1).toUInt() == id;
    // A generic menu error causes CDJ-3000 to retry legacy cue reads
    // indefinitely. Declare absent payloads with their own response types.
    const QByteArray empty;
    switch (m.type) {
    case 0x3006: return blob(0x4d02, QByteArray(160, 0));
    case 0x2205: // VBR notification
    case 0x3201:
    case 0x3203:
    case 0x3503:
    case 0x2005: return {}; // Player-generated preview notification, no reply or disk write.
    case 0x2003:
    case 0x2103: return blob(0x4002, match ? (m.args.value(2).toUInt() ? mediumCover : smallCover) : empty);
    case 0x2004: return blob(0x4402, id && m.args.value(2).toUInt() == id ? preview : empty);
    case 0x2101: // Separate hot cue banks are unsupported.
    case 0x2201:
    case 0x2105:
    case 0x2705:
    case 0x2104:
    case 0x2b04: {
        const bool extended = m.type == 0x2b04 || m.type == 0x2705;
        const bool read = match && (saved || m.type == 0x2104 || m.type == 0x2b04);
        QByteArray entries, times;
        int hot = 0, memory = 0;
        if (read)
            encodeCues(cues, extended, entries, times, hot, memory);
        const int status = !read ? 50 : entries.isEmpty() ? 1 : 0;
        if (extended)
            return send(0x4e02, {m.type, status, int(entries.size()), entries, hot + memory});
        QVariantList args{m.type, status, int(entries.size()), entries, 36, hot, memory, int(times.size()), times};
        args << 0 << empty; // The legacy envelope includes the final empty pair even on refusal.
        return send(0x4702, args);
    }
    case 0x2605: return send(0x4000, {m.type, saved ? 0 : 1});
    case 0x2804: return send(0x4000, {m.type, match ? int(quint16(gridOffset)) : 0});
    case 0x2204: return blob(0x4602, match ? grid : empty, match ? int(quint16(gridOffset)) : 0);
    // An unavailable VBR seek map still has a fixed 400-word table
    // and a trailing sample count. Never claim a non-zero seek offset.
    case 0x2504: return blob(0x4502, match ? QByteArray(1604, 0) : empty);
    case 0x2904: return blob(0x4a02, match ? mono : empty);
    case 0x2a04: return send(0x4c02, { m.type, 50, 0, empty });
    case 0x2c04:
    case 0x2d04: {
        const auto type = little(m.args.value(2).toUInt());
        const auto ext = little(m.args.value(3).toUInt()).left(3);
        QByteArray payload;
        if (match && ext == "EXT") {
            if (type == "PWV4") payload = atom("PWV4", 6, 0, rgbOverview);
            if (type == "PWV5") payload = atom("PWV5", 2, 0x00960305, columns);
            if (type == "PWV3" && mono.size() > 20) payload = atom("PWV3", 1, 0x00960000, mono.mid(20));
        } else if (match && ext == "2EX") {
            if (type == "PWV6") payload = atom("PWV6", 3, 0xffffffffu, bandOverview);
            if (type == "PWV7") payload = atom("PWV7", 3, 0x00960000, bands);
        }
        return blob(0x4f02, payload, payload.isEmpty() ? 0 : 1);
    }
    case 0x3100: return send(0x4000, { m.type, m.args.value(1).toUInt() == id ? 0u : 0xffffffffu });
    }
    if (m.type == 0x3000) {
        const int start = m.args.value(1).toInt();
        const int count = m.args.value(2).toInt();
        if (start < 0 || start > menu.size() || count < 0 || count > 1024)
            return send(0x4003, { m.type });
        auto out = send(0x4001, { 1, start });
        for (int i = start; i < qMin(start + count, int(menu.size())); ++i)
            out += send(0x4101, menu[i]);
        return out + send(0x4201, { });
    }
    menu.clear();
    auto item = [&](quint32 key, int type, QString text = { }, quint32 parent = 0) {
        const bool song = type == 4 && m.type != 0x2102;
        menu.append({ parent, key, int(text.size() + 1) * 2, text, 2, QString { }, type,
            song ? 0x01000000 : 0, song ? id : 0u, song ? 2 : 0, song ? (format >= 5 ? 257 : 256) : 0, 0 });
    };
    if (m.type == 0x1000)
        item(4, 0x83, "TRACK");
    else if (m.type == 0x1004)
        item(id, 4, title);
    else if (m.type == 0x2002 && m.args.value(1).toUInt() == id) {
        item(id, 4, title);
        item(artistId, 7, artist);
        if (!album.isEmpty())
            item(albumId, 2, album);
        item(seconds, 11);
        item(bpm100, 13);
        if (!musicalKey.isEmpty())
            item(1, 15, musicalKey);
        if (!genre.isEmpty())
            item(1, 6, genre);
    } else if (m.type == 0x2602 && match) {
        // Post-load delivery information. Do not send any account data.
        item(0, 0x36);
        item(artistId, 7, artist);
        item(0, 15, musicalKey);
        item(seconds, 11);
        item(id, 4, title, id);
        item(id, 35);
        item(albumId, 2, album);
        item(bpm100, 13);
        item(id, 0x37);
        item(0, 0x0e);
        item(format, 0x12);
        item(1, 6, genre);
        item(0, 0x4f, {}, id);
        menu.last()[8] = 1;
    } else if (m.type == 0x2102 && match) {
        item(format, 0x2304, {}, 1);
        menu.last()[10] = 0x100;
        item(seconds, 11);
        item(bpm100, 13);
        item(id, 35);
        item(id, 0, "/" + QString::fromLatin1(alias), size);
        item(1, 47);
        item(0, 15, musicalKey);
    } else {
        return send(0x4003, { m.type });
    }
    return send(0x4000, { m.type, int(menu.size()) });
}

LinkSource::LinkSource(Export track, QHostAddress ip, QHostAddress remote, QObject* parent)
    : QThread(parent)
    , targets{remote}
    , song(std::move(track))
    , local(ip)
    , peer(remote)
{
}

LinkSource::LinkSource(QString path, QHostAddress ip, QSet<QHostAddress> players, QObject* parent)
    : QThread(parent)
    , targets(std::move(players))
    , database(std::move(path))
    , catalog(std::make_unique<LinkCatalog>())
    , local(ip)
{
}

LinkSource::~LinkSource()
{
    requestInterruption();
    quit();
    wait();
}

void LinkSource::setTargets(const QSet<QHostAddress>& players)
{
    if (!catalog || targets == players)
        return;
    targets = players;
    emit targetsChanged(players);
}

void LinkSource::run()
{
    QFile file(song.path);
    QUdpSocket mapper, mount, nfs;
    int clients = 0;
    QTcpServer lookup, db;
    if (catalog) {
        if (!catalog->read(database)) {
            emit failed(tr("Library unreadable or no audio files available."));
            return;
        }
    } else if (!QFileInfo(song.path).isFile() || !file.open(QIODevice::ReadOnly) || file.size() <= 0
        || file.size() > 0xffffffffll) {
        emit failed(tr("File unavailable or larger than 4 GiB."));
        return;
    }
    if (!mapper.bind(local, 50111, QUdpSocket::DontShareAddress) || !mount.bind(local, 0)
        || !nfs.bind(local, 0) || !lookup.listen(local, 12523) || !db.listen(local, 0)) {
        emit failed(tr("Link Export needs free ports UDP 50111 and TCP 12523."));
        return;
    }

#ifdef Q_OS_LINUX
    // Large NFSv2 replies must be fragmentable on standard Ethernet.
    const int policy = IP_PMTUDISC_DONT;
    if (::setsockopt(int(nfs.socketDescriptor()), IPPROTO_IP, IP_MTU_DISCOVER, &policy, sizeof(policy)) != 0) {
        emit failed(tr("LINK Export · UDP fragmentation unavailable."));
        return;
    }
#endif
    // The owner enables updates only after listening() has been delivered.
    auto allowed = targets;
    // A peer may edit only data it has requested in this share. Invalidate
    // other readers on commit until they request the new revision.
    QHash<QHostAddress, QSet<quint32>> cueReaders, gridReaders;
    connect(this, &LinkSource::targetsChanged, &mapper, [&](QSet<QHostAddress> next) {
        allowed = std::move(next);
        for (auto* readers : {&cueReaders, &gridReaders})
            readers->removeIf([&](auto it) { return !allowed.contains(it.key()); });
        for (auto* server : { &lookup, &db })
            for (auto* client : server->findChildren<QTcpSocket*>())
                if (!allowed.contains(client->peerAddress()))
                    client->abort();
    }, Qt::QueuedConnection);
    QElapsedTimer warning;
    auto serve = [&](QUdpSocket& socket, int service) {
        connect(&socket, &QUdpSocket::readyRead, &socket, [&, service] {
            while (socket.hasPendingDatagrams() && !isInterruptionRequested()) {
                const auto d = socket.receiveDatagram(2048);
                const auto remote = d.senderAddress();
                if (!allowed.contains(remote))
                    continue;
                auto result = song.rpc(d.data(), service, mount.localPort(), nfs.localPort(), file,
                    remote.toString().toLatin1() + "/255.255.255.255", catalog.get());
                if (result.isEmpty())
                    continue;
                if (service == 100003 && word(d.data(), 20) == 6 && result.size() >= 28
                    && word(result, 24) && (!warning.isValid() || warning.elapsed() > 3000)) {
                    warning.start();
                    emit transferError(tr("Audio read error for %1 (NFS %2)").arg(remote.toString()).arg(word(result, 24)));
                }
                if (socket.writeDatagram(result, remote, d.senderPort()) == result.size()) {
                    if (service == 100005) {
                        const auto proc = word(d.data(), 20);
                        if (proc == 1 || proc == 3 || proc == 4)
                            emit mountChanged(remote, proc == 1);
                    }
                } else if (!warning.isValid() || warning.elapsed() > 3000) {
                    warning.start();
                    emit transferError(socket.errorString());
                }
            }
        });
    };
    serve(mapper, 100000);
    serve(mount, 100005);
    serve(nfs, 100003);
    // Keep decoding off the socket event loop. Jobs complete in request order
    // per connection, while other clients and NFS audio reads stay responsive.
    QCache<quint64, Export> media(32 * 1024 * 1024);
    // Publish a private overlay only after SQLite commits. Keep the catalog
    // immutable for GUI readers and retain the original grid for wire reads.
    QHash<quint32, Export> edits;
    QHash<quint32, QByteArray> shiftedGrids;
    QSet<quint32> writing;
    QThreadPool writer;
    writer.setMaxThreadCount(1);
    QThreadPool pool;
    pool.setMaxThreadCount(2);
    pool.setThreadPriority(QThread::LowPriority);
    struct Waiting {
        QPointer<QTcpSocket> client;
        QTimer* pump;
        Message request;
        QPointer<QTimer> deadline;
    };
    QHash<quint64, QList<Waiting>> pending;
    // Keep beatgrid requests independent of full-track audio decoding.
    enum class Part { Waveform, Artwork, Grid };
    auto cacheKey = [](quint32 id, Part part) { return quint64(id) * 3 + quint64(part); };
    auto schedule = [&](const Export& track, Part part) {
        const auto key = cacheKey(track.id, part);
        if (pending.contains(key))
            return;
        pending.insert(key, {});
        pool.start([&, key, part, item = track]() mutable {
            if (isInterruptionRequested())
                return;
            if (part == Part::Grid)
                item.readGrid(database);
            else
                loadMedia(item, part == Part::Artwork, this);
            QMetaObject::invokeMethod(&mapper, [&, key, part, item = std::move(item)] {
                // A missing grid may become available when analysis finishes.
                if (part == Part::Artwork || (part == Part::Grid ? !item.grid.isEmpty() : !item.columns.isEmpty()))
                    media.insert(key, new Export(item), item.mediaCost());
                if (part == Part::Waveform)
                    emit waveformReady(item.id, item.columns, item.preview);
                if (part == Part::Grid)
                    emit gridReady(item.id, item.grid);
                const auto requests = pending.take(key);
                for (const auto& wait : requests) {
                    if (!wait.deadline)
                        continue;
                    wait.deadline->stop();
                    wait.deadline->deleteLater();
                    const auto client = wait.client;
                    if (!client || client->state() != QAbstractSocket::ConnectedState
                        || !allowed.contains(client->peerAddress()))
                        continue;
                    QList<QVariantList> unused;
                    client->write(item.reply(wait.request, unused, 0));
                    client->setProperty("mediaPending", false);
                    wait.pump->start(0);
                }
            }, Qt::QueuedConnection);
        }, part == Part::Grid ? 1 : 0);
    };
    connect(this, &LinkSource::requestWaveform, &mapper, [&](quint32 id) {
        const auto* track = catalog ? catalog->track(id) : (song.id == id ? &song : nullptr);
        for (auto part : {Part::Grid, Part::Waveform}) {
            const auto key = cacheKey(id, part);
            if (part == Part::Grid && shiftedGrids.contains(id)) {
                emit gridReady(id, shiftedGrids.value(id));
            } else if (const auto* cached = media.object(key)) {
                if (part == Part::Grid)
                    emit gridReady(id, cached->grid);
                else
                    emit waveformReady(id, cached->columns, cached->preview);
            } else if (track && loadMedia && pending.size() < 12) {
                schedule(*track, part);
            } else if (!pending.contains(key) && part == Part::Waveform) {
                emit waveformReady(id, {}, {});
            }
        }
    }, Qt::QueuedConnection);
    auto accept = [&](QTcpServer& server, bool discovery) {
        connect(&server, &QTcpServer::newConnection, &server, [&, discovery] {
            while (auto* s = server.nextPendingConnection()) {
                if (!allowed.contains(s->peerAddress()) || clients >= 8) {
                    s->abort();
                    s->deleteLater();
                    continue;
                }
                ++clients;
                s->setReadBufferSize(8192);
                auto* timeout = new QTimer(s);
                timeout->setInterval(15000);
                connect(timeout, &QTimer::timeout, s, &QTcpSocket::abort);
                timeout->start();
                connect(s, &QTcpSocket::disconnected, s, [&, s] {
                    --clients;
                    s->deleteLater();
                });
                auto* pump = new QTimer(s);
                pump->setSingleShot(true);
                connect(s, &QTcpSocket::readyRead, pump, [pump] { pump->start(0); });
                connect(pump, &QTimer::timeout, s,
                    [&, s, timeout, pump, discovery, input = QByteArray { }, greeted = false,
                        menus = QHash<int,CatalogMenu> { }]() mutable {
                        if (s->property("mediaPending").toBool() || !allowed.contains(s->peerAddress()))
                            return;
                        if (s->bytesToWrite() > 2 * 1024 * 1024) {
                            pump->start(25);
                            return;
                        }
                        timeout->start();
                        input += s->readAll();
                        if (input.size() > 16384)
                            return s->abort();
                        if (discovery) {
                            if (input.size() < 19)
                                return;
                            if (input == be(15) + QByteArray("RemoteDBServer\0", 15))
                                s->write(be(db.serverPort()).right(2));
                            return s->disconnectFromHost();
                        }
                        if (!greeted) {
                            if (input.size() < 5)
                                return;
                            if (!input.startsWith(QByteArray(1, 17) + be(1)))
                                return s->abort();
                            s->write(input.left(5));
                            input.remove(0, 5);
                            greeted = true;
                        }
                        while (!input.isEmpty()) {
                            Message m;
                            const int used = m.parse(input);
                            if (!used)
                                break;
                            if (s->bytesToWrite() > 2 * 1024 * 1024) {
                                pump->start(25);
                                return;
                            }
                            if (used < 0)
                                return s->abort();
                            if (m.type == 0x100)
                                return s->disconnectFromHost();
                            input.remove(0, used);
                            const int context = (m.args.value(0).toUInt() >> 16) & 255;
                            if (!menus.contains(context) && menus.size() >= 16)
                                return s->abort();
                            auto& menu = menus[context];
                            const auto trackId = m.args.value(1).toUInt();
                            const auto host = s->peerAddress();
                            if (!editDatabase.isEmpty() && (m.type == 0x2104 || m.type == 0x2b04 || m.type == 0x2204)
                                && (catalog ? catalog->track(trackId) != nullptr : trackId == song.id)) {
                                auto& seen = (m.type == 0x2204 ? gridReaders : cueReaders)[host];
                                if (seen.size() >= 1024)
                                    seen.clear();
                                seen.insert(trackId);
                            }
                            const bool gridWrite = m.type == 0x2605;
                            const bool cueWrite = m.type == 0x2105 || m.type == 0x2705;
                            const auto edited = edits.constFind(trackId);
                            if (edited != edits.cend() && (m.type == 0x2104 || m.type == 0x2b04
                                || m.type == 0x2804 || (m.type == 0x2204 && !edited->grid.isEmpty()))) {
                                s->write(edited->reply(m, menu.rows, 0));
                                continue;
                            }
                            if (gridWrite || cueWrite) {
                                const auto* original = catalog ? catalog->track(trackId)
                                    : (song.id == trackId ? &song : nullptr);
                                if (!original || editDatabase.isEmpty() || writing.contains(trackId)
                                    || writing.size() >= 8
                                    || !(gridWrite ? gridReaders : cueReaders).value(host).contains(trackId)) {
                                    s->write(Export{}.reply(m, menu.rows, 0));
                                    continue;
                                }
                                Export item = edited != edits.cend() ? *edited : *original;
                                if (gridWrite && item.grid.isEmpty()) {
                                    if (const auto* baseline = media.object(cacheKey(trackId, Part::Grid)))
                                        item.grid = baseline->grid;
                                }
                                writing.insert(trackId);
                                s->setProperty("mediaPending", true);
                                writer.start([&, item, m, host, client = QPointer<QTcpSocket>(s), pump]() mutable {
                                    QByteArray shifted;
                                    const bool ok = !isInterruptionRequested() && item.applyEdit(editDatabase, m, shifted);
                                    QMetaObject::invokeMethod(&mapper, [&, item, m, host, client, pump, ok, shifted] {
                                        writing.remove(item.id);
                                        if (ok) {
                                            auto& readers = shifted.isEmpty() ? cueReaders : gridReaders;
                                            for (auto it = readers.begin(); it != readers.end(); ++it)
                                                if (it.key() != host)
                                                    it.value().remove(item.id);
                                            edits.insert(item.id, item);
                                            if (!shifted.isEmpty())
                                                shiftedGrids.insert(item.id, shifted);
                                            emit editSaved(item.id, item.libraryId, item.cues, shifted);
                                        } else {
                                            emit transferError(tr("Player change rejected · check lock, local changes or format"));
                                        }
                                        if (client && client->state() == QAbstractSocket::ConnectedState
                                            && allowed.contains(client->peerAddress())) {
                                            QList<QVariantList> unused;
                                            client->write(item.reply(m, unused, 0, ok));
                                            client->setProperty("mediaPending", false);
                                            pump->start(0);
                                        }
                                    }, Qt::QueuedConnection);
                                });
                                return;
                            }
                            const bool artwork = m.type == 0x2003 || m.type == 0x2103;
                            if (loadMedia && (artwork || m.type == 0x2004 || m.type == 0x2904
                                || m.type == 0x2204 || m.type == 0x2c04 || m.type == 0x2d04)) {
                                const auto id = m.args.value(m.type == 0x2004 ? 2 : 1).toUInt();
                                const auto* track = catalog ? catalog->track(id) : (song.id == id ? &song : nullptr);
                                const auto part = m.type == 0x2204 ? Part::Grid
                                    : artwork ? Part::Artwork : Part::Waveform;
                                const auto key = cacheKey(id, part);
                                if (const auto* cached = media.object(key)) {
                                    s->write(cached->reply(m, menu.rows, 0));
                                    continue;
                                }
                                if (track && (pending.contains(key) || pending.size() < 12)) {
                                    schedule(*track, part);
                                    s->setProperty("mediaPending", true);
                                    // Do not let an optional full-file decode stall the DB session.
                                    auto* deadline = new QTimer(s);
                                    deadline->setSingleShot(true);
                                    pending[key].append({s, pump, m, deadline});
                                    connect(deadline, &QTimer::timeout, s, [&, key, s, pump, deadline, m] {
                                        pending[key].removeIf([deadline](const Waiting& w) {
                                            return !w.client || w.deadline == deadline;
                                        });
                                        deadline->deleteLater();
                                        QList<QVariantList> unused;
                                        s->write(Export{}.reply(m, unused, 0));
                                        s->setProperty("mediaPending", false);
                                        pump->start(0);
                                    });
                                    deadline->start(1500);
                                    return;
                                }
                            }
                            // The file-info request precedes the first audio reads.
                            // Warm just this track, never a whole page of search results.
                            if (loadMedia && m.type == 0x2102 && pending.size() < 2) {
                                const auto id = m.args.value(1).toUInt();
                                const auto* track = catalog ? catalog->track(id) : (song.id == id ? &song : nullptr);
                                const auto key = cacheKey(id, Part::Waveform);
                                if (track && !media.contains(key))
                                    schedule(*track, Part::Waveform);
                            }
                            const auto response = catalog ? catalog->reply(m, menu)
                                : song.reply(m, menu.rows, file.size());
                            if (!response.isEmpty())
                                s->write(response);
                        }
                        // A player may stay on a loaded track for several minutes.
                        if (input.isEmpty())
                            timeout->stop();
                    });
            }
        });
    };
    accept(lookup, true);
    accept(db, false);
    emit listening();
    if (!isInterruptionRequested())
        exec();
    writer.waitForDone();
    pool.clear();
    pool.waitForDone();
}
}
