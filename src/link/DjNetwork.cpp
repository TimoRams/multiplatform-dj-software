#include "app/DjNetwork.h"
#include "LinkCatalog.h"
#include "waveform/WaveformCache.h"
#include <QSqlDatabase>
#include "library/CoverArtExtractor.h"
#include "library/usb/PlayerWaveform.h"
#include <QPainter>
#include <cmath>
#include "deck/DjEngine.h"
#include "domain/TrackData.h"
#include <QFileInfo>
#include <QFutureWatcher>
#include <QNetworkDatagram>
#include <QProcess>
#include <QRandomGenerator>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <unistd.h>
#endif
#include <QtConcurrentRun>

namespace
{
using djlink::laptopPacket;
QByteArray packColumns(const QVector<TrackData::RgbWaveformFrame>& frames)
{
    QByteArray columns;
    if (!frames.isEmpty() && frames.size() <= 512 * 1024) {
        columns.resize(2 * frames.size());
        auto* out = columns.data();
        for (const auto& frame : frames) {
            const float top = std::max({ 0.00001f, frame.bass, frame.mid, frame.treble });
            auto channel = [top](float v) { return qRound(qBound(0.f, v / top, 1.f) * 7); };
            const quint16 value = (channel(frame.bass) << 13) | (channel(frame.mid) << 10)
                | (channel(frame.treble) << 7) | (qRound(qBound(0.f, frame.peak, 1.f) * 31) << 2);
            qToBigEndian(value, out);
            out += 2;
        }
    }
    return columns;
}

void prepareWaveform(djlink::Export& song, const QVector<TrackData::RgbWaveformFrame>& frames)
{
    auto rgb = packColumns(frames);
    if (rgb.isEmpty())
        return;
    QByteArray bands;
    bands.reserve(3 * frames.size());
    for (const auto& frame : frames)
        for (const float v : {frame.bass, frame.mid, frame.treble})
            bands.append(char(qRound(qBound(0.f, v, 1.f) * 127)));
    song.setWaveform(std::move(rgb), std::move(bands));
}

void loadPlayerMedia(djlink::Export& song, bool artwork, QThread* owner)
{
    const QFileInfo info(song.path);
    if (!info.isFile() || info.isSymLink() || info.canonicalFilePath() != song.path)
        return;
    if (artwork) {
        song.setArtwork(CoverArtExtractor::extractCoverArt(song.path).first);
        return;
    }
    if (!song.columns.isEmpty() || owner->isInterruptionRequested())
        return;
    WaveformCache::Payload data;
    if (WaveformCache::loadForFile(song.path, TrackData::WAVEFORM_POINTS_PER_SECOND, &data, true)
        && data.spectralPointsPerSecond == 150)
        prepareWaveform(song, data.spectral);
    if (!song.columns.isEmpty() || owner->isInterruptionRequested())
        return;

    // Unanalysed track. Reuse the USB exporter's block decoder, without
    // modifying the library, reanalysing beats or touching the audio device.
    juce::AudioFormatManager formats;
    brockdj::audio::registerAudioFormats(formats);
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(
        juce::File(juce::String::fromUTF8(song.path.toUtf8().constData()))));
    if (!reader || !std::isfinite(reader->sampleRate) || reader->sampleRate < 1
        || !reader->numChannels || reader->lengthInSamples <= 0
        || reader->lengthInSamples * 150.0 / reader->sampleRate > 512 * 1024)
        return;
    const auto peaks = brockdj::player::readWaveform(*reader, owner);
    QVector<TrackData::RgbWaveformFrame> frames;
    frames.reserve(peaks.size());
    for (const auto& p : peaks)
        frames.append({p.full, 0, p.low, p.mid, p.high});
    prepareWaveform(song, frames);
}

void setName(QByteArray& packet, int offset)
{
    const QString name = QStringLiteral("BrockDJ");
    qToBigEndian<quint16>(name.utf16(), name.size(), packet.data() + offset);
}
}

DjNetwork::DjNetwork(QObject* parent)
    : QObject(parent)
{
    clock.setInterval(100);
    connect(&clock, &QTimer::timeout, this, &DjNetwork::tick);
}

QVariantList DjNetwork::adapters() const
{
    QVariantList result;
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!nic.flags().testFlag(QNetworkInterface::IsUp)
            || nic.flags().testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto& e : nic.addressEntries()) {
            if (e.ip().protocol() != QAbstractSocket::IPv4Protocol || e.prefixLength() <= 0
                || e.prefixLength() >= 31 || e.broadcast().isNull())
                continue;
            const auto label = nic.humanReadableName() + " · " + e.ip().toString();
            const bool emulator = nic.name() == "brockdj0";
            QVariantMap adapter { { "name", emulator ? "Emulator · " + label : label },
                { "ip", e.ip().toString() }, { "emulator", emulator } };
            if (emulator)
                result.prepend(adapter);
            else
                result.append(adapter);
        }
    }
    return result;
}

void DjNetwork::setupEmulator()
{
#ifdef Q_OS_LINUX
    if (running() || preparing)
        return;
    if (QNetworkInterface::interfaceFromName("brockdj0").isValid())
        return report(tr("brockdj0 present · select it under Network in the emulator"));
    if (!QFileInfo::exists("/dev/net/tun") || !QFileInfo::exists("/usr/bin/nmcli"))
        return report(tr("TAP needs NetworkManager, nmcli and /dev/net/tun."));
    if (QNetworkInterface::allAddresses().contains(QHostAddress("169.254.77.1")))
        return report(tr("169.254.77.1 is already in use."));
    const auto uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto* process = new QProcess(this);
    preparing = true;
    report(tr("Setting up the persistent emulator network …"));
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            preparing = false;
            report(process->errorString());
            process->deleteLater();
        }
    });
    connect(process, &QProcess::finished, this,
        [this, process, uuid, created = false](int code, QProcess::ExitStatus exit) mutable {
            if (exit == QProcess::NormalExit && !code && !created) {
                created = true;
                process->start("/usr/bin/nmcli", { "--wait", "10", "connection", "up", "uuid", uuid });
                return;
            }
            preparing = false;
            if (exit == QProcess::NormalExit && !code)
                report(tr("In the emulator choose Network → brockdj0 and restart if needed."));
            else
                report(tr("TAP error · %1")
                        .arg(QString::fromLocal8Bit(process->readAllStandardError()).trimmed().left(180)));
            process->deleteLater();
        });
    // Persistent, user-owned TAP. No forwarding, bridge, default route or shell.
    process->start("/usr/bin/nmcli",
        { "connection", "add", "save", "yes", "type", "tun", "mode", "tap", "ifname", "brockdj0", "con-name",
            "brockdj0", "connection.uuid", uuid, "tun.owner", QString::number(getuid()), "tun.pi", "no",
            "connection.autoconnect", "yes", "ipv4.method", "manual", "ipv4.addresses", "169.254.77.1/16",
            "ipv4.never-default", "yes", "ipv6.method", "disabled" });
#endif
}

QString DjNetwork::diagnostics() const
{
    if (!running() || address.ip().isNull())
        return { };
    int active = 0;
    for (const auto& p : peers)
        if (p.player() && p.statusAt >= 0)
            ++active;
    return tr("%1  ·  %2 LINK packets  ·  %3 announcements  ·  Decks with live status %4")
        .arg(address.ip().toString())
        .arg(received)
        .arg(announced).arg(active);
}

void DjNetwork::report(QString text)
{
    status = std::move(text);
    emit changed();
}

void DjNetwork::start(QString ip, int mode)
{
    if (preparing || running() || mode < 0 || mode > 2)
        return;
    const bool active = mode != 0;
    stop();
    address = { };
    const bool automatic = ip == "auto";
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!nic.flags().testFlag(QNetworkInterface::IsUp) || nic.flags().testFlag(QNetworkInterface::IsLoopBack))
            continue;
        const auto hardware = QByteArray::fromHex(nic.hardwareAddress().toLatin1());
        if (active && hardware.size() != 6)
            continue;
        for (const auto& e : nic.addressEntries()) {
            if (e.ip().protocol() != QAbstractSocket::IPv4Protocol || e.broadcast().isNull()
                || e.prefixLength() <= 0 || e.prefixLength() >= 31)
                continue;
            if (automatic)
                candidates.append(djlink::Adapter{e, nic.index(), hardware});
            else if (e.ip().toString() == ip) {
                address = e;
                interfaceIndex = nic.index();
                mac = hardware;
            }
        }
    }
    if (address.ip().isNull() && candidates.isEmpty())
        return report(tr("No suitable IPv4 interface."));
    for (int port : { 50000, 50001, 50002, 51337 }) {
        auto* socket = new QUdpSocket(this);
        sockets.append(socket);
        if (!socket->bind(QHostAddress::AnyIPv4, port, QUdpSocket::DontShareAddress)) {
            const auto reason = socket->errorString();
            stop();
            return report(tr("UDP %1 · %2").arg(port).arg(reason));
        }
        connect(socket, &QUdpSocket::readyRead, this, [this, socket] { receive(socket); });
    }
    // A laptop announcement alone does not subscribe to CDJ transport status.
    number = active ? 5 : 0;
    laptop = mode == 2;
    presenceSequence = 0;
    announced = received = 0;
    introduced.clear();
    nextAnnouncement = 4000;
    elapsed.start();
    clock.start();
    report(automatic ? tr("Automatic · Waiting for players on the DJ network …")
                     : active ? tr("Checking for a free player number …") : tr("Passive · Received messages only"));
}

void DjNetwork::stop()
{
    clock.stop();
    candidates.clear();
    number = 0;
    laptop = false;
    unshare();
    for (auto* socket : std::as_const(sockets)) {
        socket->close();
        socket->deleteLater();
    }
    sockets.clear();
    qDeleteAll(stages);
    stages.clear();
    peers.clear();
    emit updated();
    report({ });
}

void DjNetwork::receive(QUdpSocket* socket)
{
    if (!running() || !sockets.contains(socket))
        return;
    const auto port = socket->localPort();
    int budget = 128;
    while (budget-- && socket->hasPendingDatagrams()) {
        const auto packet = socket->receiveDatagram(2048);
        const auto ip = packet.senderAddress();
        if (!candidates.isEmpty()) {
            const int match = djlink::discoveryAdapter(candidates, packet.interfaceIndex(), ip, port, packet.data());
            if (match < 0)
                continue;
            const auto selected = candidates.at(match);
            candidates.clear();
            address = selected.address;
            interfaceIndex = selected.index;
            mac = selected.mac;
            elapsed.restart();
            report(tr("Player detected · %1 · %2")
                .arg(QNetworkInterface::interfaceFromIndex(interfaceIndex).humanReadableName(), localIp()));
        }
        if (packet.interfaceIndex() && packet.interfaceIndex() != quint32(interfaceIndex))
            continue;
        if (ip == address.ip() || ip.isMulticast() || ip.isLoopback() || ip == address.broadcast()
            || !ip.isInSubnet(address.ip(), address.prefixLength()))
            continue;
        const auto data = packet.data();
        // Players may ask for the laptop identity repeatedly until the user selects LINK.
        if (number && elapsed.elapsed() >= 4000 && port == 50002 && data.size() == 36
            && data.startsWith(djlink::magic) && data[10] == 0x10
            && (laptop || (server && server->targets.contains(ip) && !shared.isEmpty())))
            introduce(ip);
        if (server && !shared.isEmpty() && server->targets.contains(ip) && port == 50002 && data.size() >= 36
            && data.startsWith(djlink::magic)) {
            if (djlink::asksForLaptopMedia(data)) {
                if (!mediaRequested.contains(ip))
                    report(tr("Sharing · Player requested the source"));
                mediaRequested.insert(ip);
                sendMedia(ip, djlink::byte(data, 47));
            }
            if (data[10] == 0x1c)
                report(tr("Player reports media unavailable"));
            if (data[10] == 0x46) {
                // Preserve the initial session greeting. Some players only
                // request display settings once per source selection.
                if (!acknowledged.contains(ip)) {
                    socket->writeDatagram(laptopPacket(0x16, 48), ip, 50002);
                    acknowledged.insert(ip);
                }
                socket->writeDatagram(djlink::displaySettings(playerDisplay), ip, 50002);
            }
        }
        auto event = djlink::decode(port, data);
        if (!event || event->model.isEmpty() || (port != 51337 && !event->number))
            continue;
        if (port != 51337)
            ++received;
        const auto id
            = ip.toString() + "/" + (event->token.isEmpty() ? QString::number(event->number) : event->token);
        if (!peers.contains(id) && peers.size() >= 48)
            continue;
        auto& peer = peers[id];
        peer.ip = ip;
        peer.number = event->number;
        peer.seen = elapsed.elapsed();
        if (port == 50000)
            peer.deviceType = event->fields.value("deviceType").toInt();
        auto& m = peer.fields;
        if (event->fields.contains("track")) {
            if (peer.statusAt < 0 || m.value("track") != event->fields["track"]
                || (event->fields["source"].toInt() != 17
                    && (m.value("slot") != event->fields["slot"] || m.value("kind") != event->fields["kind"]))
                || m.value("source") != event->fields["source"]) {
                m.clear();
                peer.grid.clear();
                peer.columns.clear();
                peer.generation = ++generation;
                peer.requested = false;
                peer.playhead = {};
            }
            m.remove("renewing");
            peer.statusAt = peer.seen;
            if (peer.pendingTrack && event->fields["source"].toInt() == 17
                && event->fields["track"].toUInt() == peer.pendingTrack) {
                peer.pendingTrack = 0;
                report(tr("Player %1 · Track confirmed").arg(peer.number));
            }
        }
        if (event->fields.contains("mix"))
            peer.mixAt = peer.seen;
        if (event->fields.contains("faderCommand"))
            peer.faderAt = peer.seen;
        if (event->fields.contains("channels"))
            peer.channelsAt = peer.seen;
        if (event->fields.contains("mixer"))
            peer.mixerAt = peer.seen;
        peer.playhead.observe(peer.seen, event->fields, peer.grid);
        if (peer.statusAt >= 0 && event->fields.contains("position")) {
            // Precise position carries tenths of a BPM. Keep the more precise
            // status tempo and avoid alternating between two rounded values.
            event->fields.remove("bpm");
            event->fields.remove("pitch");
        }
        if (event->fields.contains("sourceBpm") && !event->fields.contains("bpm")) {
            m.remove("bpm");
            m.remove("pitch");
        }
        m.insert(event->fields);
        m["model"] = event->model;
        m["number"] = peer.number;
        m["ip"] = ip.toString();
        m["uid"] = id;
        m["protocol"] = port == 51337 ? "StageLinQ" : "PRO DJ LINK";
        if (peer.number && (peer.number == number || (peer.number == 17 && (server || laptop)))) {
            if (peer.number == 17) {
                unshare();
                laptop = false;
                report(tr("Sharing · Source 17 already in use"));
            } else if (number == 5 && elapsed.elapsed() < 4000)
                number = 6;
            else {
                number = 0;
                unshare();
                report(tr("Player number in use · Passive"));
            }
        }
    }
    if (socket->hasPendingDatagrams())
        QTimer::singleShot(0, socket, [this, socket] { receive(socket); });
}

void DjNetwork::query(Peer& peer, const QString& id)
{
    const auto& m = peer.fields;
    if (peer.requested || !m.value("track").toUInt())
        return;
    const auto source = m.value("source").toInt();
    if (source == 17 && server && !shared.isEmpty() && server->catalog && server->targets.contains(peer.ip)) {
        const auto* song = server->catalog->track(m.value("track").toUInt());
        if (!song)
            return;
        peer.requested = true;
        peer.fields["cues"] = editedCues.value(song->id, song->cues);
        peer.fields["album"] = song->album;
        peer.fields["genre"] = song->genre;
        peer.fields["title"] = song->title;
        peer.fields["artist"] = song->artist;
        peer.fields["duration"] = song->seconds;
        peer.fields["key"] = song->musicalKey;
        peer.fields["detail"] = tr("Loading waveform …");
        emit server->requestWaveform(song->id);
        return;
    }
    if (source == 17 && server && server->peer == peer.ip && server->song.id == m.value("track").toUInt()) {
        peer.requested = true;
        report(tr("Deck %1 reports the shared track").arg(peer.number));
        peer.fields["cues"] = editedCues.value(server->song.id, server->song.cues);
        peer.fields["album"] = server->song.album;
        peer.fields["title"] = server->song.title;
        peer.fields["artist"] = server->song.artist;
        peer.fields["duration"] = server->song.seconds;
        peer.fields["wave"] = djlink::previewImage(server->song.preview);
        peer.columns = server->song.columns;
        peer.grid = editedGrids.value(server->song.id, server->song.grid);
        peer.fields["gridChecked"] = true;
        peer.fields["key"] = server->song.musicalKey;
        if (peer.columns.isEmpty())
            emit server->requestWaveform(server->song.id);
        return;
    }
    const int kind = m.value("kind").toInt();
    if (jobs >= 2 || (kind != 1 && kind != 6))
        return;
    QHostAddress host;
    for (auto it = peers.cbegin(); it != peers.cend(); ++it) {
        if (it->number == source && source > 0) {
            if (!host.isNull() && host != it->ip)
                return;
            host = it->ip;
        }
    }
    if (host.isNull()) {
        peer.fields["detail"] = tr("Waiting for source device");
        return;
    }
    peer.requested = true;
    const bool gridOnly = peer.grid.isEmpty() && !peer.columns.isEmpty();
    peer.fields["detail"] = gridOnly ? tr("Loading beatgrid …") : tr("Loading metadata …");
    ++jobs;
    auto* watcher = new QFutureWatcher<QVariantMap>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id, gen = peer.generation] {
        --jobs;
        watcher->deleteLater();
        auto it = peers.find(id);
        if (it == peers.end() || it->generation != gen)
            return;
        auto fields = watcher->result();
        // During source startup CDJs may acknowledge the query but send
        // empty replies. Retry once without erasing a usable snapshot.
        it->fields["gridChecked"] = true;
        if (((!fields.contains("columns") && it->columns.isEmpty()) || (!fields.contains("grid") && it->grid.isEmpty()))
            && !it->fields.contains("retried")) {
            it->fields["retried"] = true;
            QTimer::singleShot(2500, this, [this,id,gen] {
                auto p = peers.find(id);
                if (p != peers.end() && p->generation == gen)
                    p->requested = false;
            });
        }
        if (fields.contains("grid"))
            it->grid = fields.take("grid").toByteArray();
        if (fields.contains("columns"))
            it->columns = fields.take("columns").toByteArray();
        it->fields.insert(fields);
        it->fields["detail"]
            = !it->columns.isEmpty() ? QString {} : fields.contains("wave")
            ? tr("Overview only · no detail data") : tr("No DBServer waveform available");
    });
    watcher->setFuture(
        QtConcurrent::run(djlink::fetch, host, number, m.value("slot").toInt(), m.value("track").toUInt(), gridOnly, kind));
}

void DjNetwork::stage(QString id)
{
    if (!peers.contains(id))
        return;
    if (auto* session = stages.take(id)) {
        const auto retry = session->ended;
        delete session;
        if (!retry)
            return;
    }
    const auto& p = peers[id];
    const auto port = p.fields.value("port").toUInt();
    if (number && !p.number && port >= 1024 && stages.size() < 8)
        stages.insert(id, new djlink::StageState(this, p.ip, port));
}

void DjNetwork::retry(QString id)
{
    if (auto it = peers.find(id); it != peers.end()) {
        it->generation = ++generation;
        it->requested = false;
    }
}

void DjNetwork::tick()
{
    if (!candidates.isEmpty())
        return;
    const auto now = elapsed.elapsed();
    if (server && !shared.isEmpty() && number && !mediaRequested.isEmpty()) {
        // Extended laptop status does not claim tempo master. A simple 0x16
        // belongs to session setup and should not reset an established mount.
        auto packet = laptopPacket(0x29, 56);
        packet[35] = 56;
        packet[36] = 17;
        packet[39] = char(0xc0);
        packet[41] = packet[49] = 16;
        packet[53] = 9;
        packet[54] = char(0xff);
        for (const auto& ip : std::as_const(mediaRequested))
            sockets[2]->writeDatagram(packet, ip, 50002);
    }
    const auto removed = peers.removeIf([now](auto i) { return now - i.value().seen > 7000; });
    for (const auto& id : stages.keys())
        if (!peers.contains(id))
            delete stages.take(id);
    if (number == 6 && now >= 4000) {
        for (const auto& p : std::as_const(peers)) {
            if (p.number == 6) {
                number = 0;
                unshare();
                report(tr("Number in use · Passive"));
                break;
            }
        }
    }
    if (number && now >= 4000 && server && server->catalog && !shared.isEmpty()) {
        // Each (address, number) has its own transport state. Mounts and
        // access grants belong to the network endpoint shared by the decks.
        QSet<QHostAddress> players;
        int decks = 0;
        for (const auto& p : std::as_const(peers)) {
            if (p.player()) {
                players.insert(p.ip);
                ++decks;
            }
        }
        if (players != server->targets) {
            server->setTargets(players);
            introduced.intersect(players);
            acknowledged.intersect(players);
            mediaRequested.intersect(players);
            mounted.intersect(players);
            nextAnnouncement = now;
        }
        const auto summary = decks == 0 ? tr("Library · %1 tracks · Waiting for player").arg(server->catalog->size())
            : tr("Library · %1 tracks · Decks %2 · Devices %3").arg(server->catalog->size()).arg(decks).arg(players.size());
        if (shared != summary) {
            shared = summary;
            emit changed();
        }
    }
    if (number && now >= nextAnnouncement) {
        announce();
        if (nextAnnouncement == 4000)
            report(laptop && number ? tr("Sharing · Source 17 + Monitor %1").arg(number)
                    : number    ? tr("Active · Monitor %1 · Unencrypted").arg(number)
                                : tr("Number in use · Passive"));
        nextAnnouncement = now + 1500;
    }
    for (auto it = peers.begin(); it != peers.end(); ++it) {
        if (it->pendingTrack && now >= it->pendingUntil) {
            it->pendingTrack = 0;
            report(tr("Player %1 · No load confirmation").arg(it->number));
        }
        // Discovery can continue even after the player stops sending status
        // to the laptop. Renew only the handshake, never the active mount.
        if (server && !shared.isEmpty() && server->targets.contains(it->ip)
            && it->statusAt >= 0 && now - it->statusAt > 1000 && now - it->statusAt <= 2500
            && introduced.contains(it->ip) && !it->fields.value("renewing").toBool()) {
            it->fields["renewing"] = true;
            introduce(it->ip);
        }
        if (it->mixAt >= 0 && now - it->mixAt > 1500) {
            it->mixAt = -1;
            it->fields.remove("mix");
        }
        if (it->faderAt >= 0 && now - it->faderAt > 2500) {
            it->faderAt = -1;
            it->fields.remove("faderCommand");
        }
        if (it->channelsAt >= 0 && now - it->channelsAt > 2500) {
            it->channelsAt = -1;
            it->fields.remove("channels");
        }
        if (it->mixerAt >= 0 && now - it->mixerAt > 2500) {
            it->mixerAt = -1;
            for (auto key : {"master", "sync", "handoff", "bpm", "pitch", "barBeat", "sourceBpm"})
                it->fields.remove(key);
        }
        if (it->statusAt >= 0 && now - it->statusAt > 2500 && !it->playhead.hasPositionSince(now - 2500)) {
            it->statusAt = -1;
            it->generation = ++generation;
            for (auto key : { "track", "title", "artist", "key", "playing", "master", "onAir", "sync", "wave",
                     "detail", "beat", "position", "duration", "looping", "loopStart", "loopEnd", "loopBeats",
                     "album", "genre", "cues", "reverse", "held", "barBeat", "pitch", "bpm", "playState",
                     "bpmSync", "slipping", "emergency", "unsafeEject", "sourceBpm", "jogMode", "cueBeats", "handoff" })
                it->fields.remove(key);
            it->grid.clear();
            it->columns.clear();
        }
        if (number && now >= 4000 && it->statusAt >= 0)
            query(*it, it.key());
    }
    if (removed) {
        QSet<QHostAddress> present;
        for (const auto& p : std::as_const(peers))
            present.insert(p.ip);
        introduced.intersect(present);
        mediaRequested.intersect(present);
        mounted.intersect(present);
        acknowledged.intersect(present);
    }
    emit updated();
}

QVariantList DjNetwork::devices() const
{
    QVariantList result;
    for (const auto& p : peers) {
        auto fields = p.fields;
        if (fields.value("looping").toBool()) {
            const auto loop = djlink::displayLoop(fields, p.grid);
            fields["loopStart"] = loop.start;
            fields["loopEnd"] = loop.end;
            fields["loopAligned"] = loop.aligned;
        }
        if (!p.columns.isEmpty())
            fields["waveSeconds"] = p.columns.size() / 300.;
        fields["hasDetail"] = !p.columns.isEmpty();
        fields["gridBeats"] = p.grid.isEmpty() ? 0 : (p.grid.size() - 20) / 16;
        fields["player"] = p.number >= 1 && p.number <= 6 && p.statusAt >= 0;
        fields["canShare"] = number && elapsed.elapsed() >= 4000 && p.player();
        fields["canLoad"] = loadReady(p) && !server->catalog && server->peer == p.ip;
        fields["canLoadLibrary"] = loadReady(p) && bool(server->catalog);
        fields["mounted"] = mounted.contains(p.ip);
        fields["loading"] = p.pendingTrack != 0;
        fields["linkPlayer"] = p.player();
        const auto now = elapsed.elapsed();
        if (p.statusAt >= 0 && fields.value("track").toUInt()) {
            if (!p.columns.isEmpty() || !p.grid.isEmpty() || !p.playhead.estimated(now)) {
                fields["position"] = p.playhead.position(now);
                fields["approx"] = p.playhead.estimated(now);
            }
        }
        auto* session = stages.value(fields.value("uid").toString());
        fields["canStage"] = !p.number && (number || session) && fields.value("port").toUInt() >= 1024;
        if (session) {
            fields["stageStatus"] = session->status;
            fields["listening"] = !session->ended;
        }
        result.append(fields);
        if (session) {
            for (auto it = session->decks.cbegin(); it != session->decks.cend(); ++it) {
                auto deck = it.value();
                if (deck.value("title").toString().isEmpty() && !deck.value("playing").toBool())
                    continue;
                deck["number"] = it.key();
                deck["model"] = fields.value("model");
                deck["ip"] = fields.value("ip");
                deck["protocol"] = "StageLinQ";
                deck["player"] = true;
                deck["track"] = true;
                result.append(deck);
            }
        }
    }
    return result;
}

void DjNetwork::introduce(QHostAddress peer)
{
    auto hello = laptopPacket(17, 296);
    hello[36] = 17;
    hello[37] = 1;
    setName(hello, 40);
    sockets[2]->writeDatagram(hello, peer, 50002);
    introduced.insert(peer);
}

void DjNetwork::announce()
{
    auto broadcast = [this](const QByteArray& data) {
        QNetworkDatagram packet(data, address.broadcast(), 50000);
        packet.setInterfaceIndex(interfaceIndex);
        packet.setSender(address.ip(), 50000);
        if (sockets[0]->writeDatagram(packet) == data.size())
            ++announced;
        else
            report(tr("LINK · %1").arg(sockets[0]->errorString()));
    };
    // A mounted laptop still receives 0x0a, but the CDJ-3000 drops 0x0b
    // precision updates when the monitor identity expires. Keep both leases
    // on the existing sockets. Do not restart the media handshake.
    broadcast(djlink::announcement(number, address.ip(), mac, peers.size() + 1));
    if (laptop || (server && !shared.isEmpty())) {
        broadcast(djlink::announcement(17, address.ip(), mac, peers.size()+1));
        broadcast(djlink::laptopPresence(address.ip(), mac, presenceSequence++));
        for (const auto& peer : std::as_const(peers))
            if (peer.number >= 1 && peer.number <= 6 && !introduced.contains(peer.ip))
                introduce(peer.ip);
    }
    if (server && !shared.isEmpty()) {
        for (const auto& target : server->targets) {
            if (!introduced.contains(target))
                introduce(target);
            if (!mediaRequested.contains(target))
                sockets[2]->writeDatagram(laptopPacket(0x16, 48), target, 50002);
        }
    }
}

void DjNetwork::sendMedia(QHostAddress target, quint8 slot)
{
    auto packet = laptopPacket(6, 192);
    packet[39] = 17;
    packet[43] = char(slot);
    setName(packet, 44);
    const auto* catalog = server->catalog.get();
    qToBigEndian<quint16>(catalog ? qMin(catalog->size(),65535) : 1, packet.data()+166);
    qToBigEndian<quint32>(catalog ? catalog->playlistCount() : 0, packet.data()+172);
    packet[170] = 1;
    sockets[2]->writeDatagram(packet, target, 50002);
}

void DjNetwork::share(QString device, QObject* deck, bool edits)
{
    if (server || !number || elapsed.elapsed() < 4000 || !peers.contains(device))
        return;
    const auto& target = peers[device];
    if (!target.player())
        return;
    for (const auto& p : std::as_const(peers))
        if (p.number == 17)
            return report(tr("Source 17 already in use."));
    auto* player = qobject_cast<DjEngine*>(deck);
    if (!player || player->readOnlyExternalTrack() || !player->getTrackData())
        return;
    auto* track = player->getTrackData();
    const auto path = player->trackFilePath();
    const auto title = player->trackTitle();
    const auto artist = player->trackArtist();
    const int duration = qRound(player->trackDurationSec());
    const auto bpm = track->getBpm();
    const auto ext = QFileInfo(path).suffix().toLower();
    const QMap<QString, int> formats { { "mp3", 1 }, { "m4a", 4 }, { "flac", 5 }, { "wav", 11 },
        { "aif", 12 }, { "aiff", 12 } };
    if (!formats.contains(ext) || duration <= 0 || !QFileInfo(path).isAbsolute()
        || QFileInfo(path).isSymLink())
        return report(tr("Please load a local MP3, M4A, FLAC, WAV or AIFF track."));
    const auto id = QRandomGenerator::global()->bounded(1, 0x7fffffff);
    djlink::Export song { quint32(id), path, title.left(160), artist.left(160), duration, qRound(bpm * 100),
        formats[ext], "BrockDJ-" + QByteArray::number(id) + "." + ext.toLatin1() };
    for (const auto& value : player->hotCues()) {
        const auto cue = value.toMap();
        if (cue.value("set").toBool())
            song.addCue(cue.value("index", -1).toInt() + 1, cue.value("positionSec", -1).toDouble(),
                        0, cue.value("label").toString(), cue.value("color").toString());
    }
    song.addPerformance(player->memoryCues(), player->savedLoops());
    song.musicalKey = player->trackKey();
    song.album = player->trackAlbum().left(160);
    if (const auto frames = track->getRgbWaveformSnapshot())
        prepareWaveform(song, *frames);
    if (const auto grid = track->getBeatGridSnapshot()) {
        QList<QPair<double,int>> markers;
        for (const auto& beat : *grid)
            markers.append({beat.positionSec, beat.beatInBar});
        song.setGrid(markers);
    }
    song.libraryId = player->localTrackId();
    if (edits && song.libraryId.isEmpty())
        return report(tr("Add the track to the library first to sync it."));
    serve(new djlink::LinkSource(song, address.ip(), target.ip, this), edits);
}

void DjNetwork::shareLibrary(bool edits)
{
    if (server || !number || address.ip().isNull())
        return report(tr("Sharing needs a free player number."));
    for (const auto& peer : std::as_const(peers))
        if (peer.number == 17)
            return report(tr("Source 17 already in use."));
    const auto db = QSqlDatabase::database("library_conn", false);
    if (!db.isOpen())
        return report(tr("Library not open."));
    serve(new djlink::LinkSource(db.databaseName(), address.ip(), {}, this), edits);
}

void DjNetwork::serve(djlink::LinkSource* s, bool edits)
{
    editedCues.clear();
    editedGrids.clear();
    if (edits) {
        const auto db = QSqlDatabase::database("library_conn", false);
        if (!db.isOpen() || db.databaseName().isEmpty()) {
            delete s;
            return report(tr("Library not open."));
        }
        s->editDatabase = db.databaseName();
    }
    connect(s, &djlink::LinkSource::editSaved, this,
        [this, s](quint32 track, const QString& id, const QVariantList& cues, const QByteArray& shifted) {
            emit playerEditStored(id, !shifted.isEmpty());
            if (server != s)
                return;
            editedCues.insert(track, cues);
            if (!shifted.isEmpty())
                editedGrids.insert(track, shifted);
            for (auto& peer : peers) {
                if (peer.fields.value("source").toInt() != 17 || peer.fields.value("track").toUInt() != track
                    || !s->targets.contains(peer.ip))
                    continue;
                peer.fields["cues"] = cues;
                if (!shifted.isEmpty())
                    peer.grid = shifted;
            }
            report(shifted.isEmpty() ? tr("Player cues saved") : tr("Grid shift saved"));
            emit updated();
        });
    acknowledged.clear();
    mediaRequested.clear();
    s->loadMedia = loadPlayerMedia;
    server = s;
    mounted.clear();
    connect(s, &djlink::LinkSource::mountChanged, this, [this, s](QHostAddress ip, bool active) {
        if (server != s || !s->targets.contains(ip))
            return;
        if (active)
            mounted.insert(ip);
        else
            mounted.remove(ip);
        emit updated();
    });
    connect(s, &djlink::LinkSource::gridReady, this, [this, s](quint32 track, const QByteArray& grid) {
        if (server != s)
            return;
        for (auto& peer : peers) {
            if (peer.fields.value("source").toInt() == 17 && peer.fields.value("track").toUInt() == track
                && s->targets.contains(peer.ip)) {
                if (!grid.isEmpty())
                    peer.grid = editedGrids.value(track, grid);
                peer.fields["gridChecked"] = true;
            }
        }
    });
    connect(s, &djlink::LinkSource::waveformReady, this,
        [this, s](quint32 track, const QByteArray& columns, const QByteArray& preview) {
            if (server != s)
                return;
            for (auto& peer : peers) {
                if (peer.fields.value("source").toInt() != 17 || peer.fields.value("track").toUInt() != track
                    || !s->targets.contains(peer.ip))
                    continue;
                peer.columns = columns;
                if (!columns.isEmpty())
                    peer.fields["duration"] = columns.size() / 300.0;
                peer.fields["wave"] = djlink::previewImage(preview);
                peer.fields["detail"] = columns.isEmpty() ? tr("No local detail waveform") : QString{};
            }
        });
    connect(s, &djlink::LinkSource::failed, this, [this, s](QString e) {
        if (server == s) {
            unshare();
            report(e);
        }
    });
    connect(s, &djlink::LinkSource::transferError, this, [this, s](const QString& reason) {
        if (server == s)
            report(tr("Sharing · Transfer error · %1").arg(reason));
    });
    connect(s, &djlink::LinkSource::listening, this, [this, s] {
        if (server != s)
            return;
        shared = s->catalog ? tr("Library · %1 tracks · Waiting for player").arg(s->catalog->size())
                            : s->song.title + " · " + s->peer.toString();
        if (elapsed.elapsed() >= 4000)
            nextAnnouncement = 0;
        report(tr("Sharing active · Do not stop during playback"));
    });
    report(tr("Preparing share …"));
    s->start();
}

void DjNetwork::unshare()
{
    if (auto* s = server.data()) {
        server = nullptr;
        mounted.clear();
        for (auto& peer : peers)
            peer.pendingTrack = 0;
        acknowledged.clear();
        mediaRequested.clear();
        s->requestInterruption();
        s->quit();
        connect(s, &QThread::finished, s, &QObject::deleteLater);
        if (s->isFinished())
            s->deleteLater();
        shared.clear();
        report(tr("Sharing stopped"));
    }
}

bool DjNetwork::loadReady(const Peer& p) const
{
    return running() && server && !shared.isEmpty() && server->targets.contains(p.ip)
        && mounted.contains(p.ip) && p.player()
        && p.statusAt >= 0 && elapsed.elapsed() - p.statusAt < 750 && !p.pendingTrack
        && !p.fields.value("playing").toBool() && !p.fields.value("onAir").toBool();
}

void DjNetwork::load(QString device)
{
    if (server && !server->catalog)
        sendLoad(device, server->song.id);
}

void DjNetwork::loadLibrary(QString device, QString trackId)
{
    if (!libraryShared() || shared.isEmpty())
        return report(tr("No active library share"));
    const auto* song = server->catalog->libraryTrack(trackId);
    if (!song)
        return report(tr("Track missing from share · Share the library again"));
    sendLoad(device, song->id);
}

void DjNetwork::sendLoad(const QString& device, quint32 track)
{
    auto peer = peers.find(device);
    if (peer == peers.end() || !loadReady(*peer))
        return report(tr("Player not ready · check source, playback and On Air"));
    const auto packet = djlink::loadTrackCommand(peer->number, track);
    if (packet.isEmpty() || sockets[2]->writeDatagram(packet, peer->ip, 50002) != packet.size())
        return report(tr("Load request failed"));
    peer->pendingTrack = track;
    peer->pendingUntil = elapsed.elapsed() + 12000;
    report(tr("Player %1 · Load request sent").arg(peer->number));
    emit updated();
}

void LinkWaveform::sample(DjNetwork* network, const QString& id, double position)
{
    if (!network)
        return;
    const auto it = network->peers.constFind(id);
    if (it == network->peers.cend())
        return;
    if (!overview && it->statusAt >= 0)
        position = it->playhead.position(network->elapsed.elapsed());
    const double next = overview ? 0 : position;
    const auto markers = it->fields.value("cues").toList();
    const auto loop = djlink::displayLoop(it->fields, it->grid);
    const double in = loop.start, out = loop.end;
    const double length = it->fields.value("duration").toDouble();
    if (markers == cues && in == loopStart && out == loopEnd && length == duration
        && cursor == next && lastSpan == seconds && columns.constData() == it->columns.constData()
        && grid.constData() == it->grid.constData())
        return;
    cues = markers;
    loopStart = in;
    loopEnd = out;
    duration = length;
    cursor = next;
    lastSpan = seconds;
    columns = it->columns;
    grid = it->grid;
    update();
}

void LinkWaveform::paint(QPainter* painter)
{
    const int w = int(width()), h = int(height()), count = columns.size() / 2;
    if ((!count && overview && duration <= 0) || w < 1 || h < 2 || !std::isfinite(cursor))
        return;
    const double span = overview ? (count ? count : duration * 150) : qBound(2., seconds, 32.) * 150;
    const double start = overview ? 0 : cursor * 150 - span / 2;
    const double scale = w / span;
    const int center = overview ? h : h / 2;
    // Anchor peak buckets to the track, not the changing left edge of the
    // viewport. Translate the finished pixels rather than reselecting peaks
    // (and their colours) for every fractional pixel of motion.
    auto drawColumns = [&](QPainter& target, int origin, int width) {
        auto sampleAt = [&](int i) { return qFromBigEndian<quint16>(columns.constData() + i * 2); };
        auto amplitude = [](int v) { return (v >> 2) & 31; };
        for (int x = 0; x < width; ++x) {
            const double pos = (origin + x) / scale;
            if (pos < 0 || pos >= count)
                continue;
            const int i = int(pos);
            int value = sampleAt(i);
            const int end = qMin(count, int((origin + x + 1) / scale));
            for (int j = i + 1; j < end; ++j) {
                const int other = sampleAt(j);
                if (amplitude(other) > amplitude(value))
                    value = other;
            }
            const int next = scale > 1 && i + 1 < count ? sampleAt(i + 1) : value;
            auto blend = [&](int a, int b) { return a + (b - a) * (pos - i); };
            const int extent = qRound(blend(amplitude(value), amplitude(next)) * (center - 1) / 31.);
            if (!extent)
                continue;
            auto channel = [&](int shift) { return 45 + qRound(30 * blend(value >> shift & 7, next >> shift & 7)); };
            const QColor color(channel(13), channel(10), channel(7));
            target.fillRect(x, center - extent, 1, overview ? extent : 2 * extent, color);
        }
    };
    if (overview && count) {
        drawColumns(*painter, 0, w);
    } else if (count) {
        const double left = start * scale;
        if (stripSource.constData() != columns.constData() || stripScale != scale
            || strip.width() != 2 * w + 4 || strip.height() != h
            || left < stripOrigin + 1 || left + w > stripOrigin + strip.width() - 1) {
            if (strip.size() != QSize(2 * w + 4, h))
                strip = QImage(2 * w + 4, h, QImage::Format_ARGB32_Premultiplied);
            if (!strip.isNull()) {
                strip.fill(Qt::transparent);
                stripOrigin = int(std::floor(left)) - w / 2 - 2;
                stripScale = scale;
                stripSource = columns;
                QPainter cache(&strip);
                drawColumns(cache, stripOrigin, strip.width());
            }
        }
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        painter->drawImage(QPointF(stripOrigin - left, 0), strip);
        painter->restore();
    } else {
        strip = {};
        stripSource.clear();
    }
    if (!overview && !grid.isEmpty()) {
        // Grid records carry the bar beat and absolute source milliseconds.
        const int beats = (int(grid.size()) - 20) / 16;
        auto at = [&](int i) { return qFromLittleEndian<quint32>(grid.constData() + 24 + i * 16) * 0.15; };
        int lo = 0, hi = beats;
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (at(mid) < start) lo = mid + 1;
            else hi = mid;
        }
        for (int i = lo; i < beats && i < lo + 256 && at(i) < start + span; ++i) {
            const int x = qRound((at(i) - start) * scale);
            const bool bar = grid[20 + i * 16] == 1;
            painter->fillRect(x, 0, 1, h, QColor(220, 227, 236, bar ? 135 : 52));
            const auto ink = bar ? QColor(255, 170, 75) : QColor(230, 235, 243, 210);
            painter->fillRect(x, 0, bar ? 3 : 1, bar ? 8 : 4, ink);
            painter->fillRect(x, h - (bar ? 6 : 3), bar ? 3 : 1, bar ? 6 : 3, ink);
        }
    }
    if (cues.isEmpty() && loopEnd <= loopStart)
        return;
    // Quantize only once, using the same rounding as the grid lines.
    auto xAt = [&](double time) { return qRound((time * 150 - start) * scale); };
    auto shade = [&](int a, int b, QColor ink, bool active) {
        if (b < 0 || a >= w)
            return;
        const int left = qMax(0, a), right = qMin(w, b);
        QColor wash = ink;
        wash.setAlpha(active ? 55 : 18);
        painter->fillRect(left, 0, qMax(1, right - left), h, wash);
        const int border = active ? 2 : 1;
        painter->fillRect(left, active ? 0 : h - 2, right - left, 2, ink);
        painter->fillRect(a, 0, border, h, ink);
        painter->fillRect(b, 0, border, h, ink);
        if (active) {
            painter->fillRect(a, h - 3, 8, 3, ink);
            painter->fillRect(b - 6, h - 3, 8, 3, ink);
        }
    };
    struct Tag {
        int x;
        QColor ink;
        QString text, name;
    };
    QList<Tag> hot, memory;
    for (const auto& value : std::as_const(cues)) {
        const auto cue = value.toMap();
        const int slot = cue.value("slot").toInt();
        const double time = cue.value("ms").toDouble() / 1000;
        const double end = cue.value("endMs").toDouble() / 1000;
        QColor ink(cue.value("color").toString());
        if (!ink.isValid())
            ink = slot ? QColor("#63e2ac") : QColor("#ffd086");
        ink.setAlpha(255);
        if (ink.lightness() < 90)
            ink.setHsl(ink.hslHue(), ink.hslSaturation(), 130);
        const int x = xAt(time);
        if (end > time)
            shade(x, xAt(end), ink, false);
        if (x >= 0 && x < w)
            (slot ? hot : memory).append(Tag{x, ink, slot ? QString::number(slot) : end > time ? "L" : "M",
                                            cue.value("label").toString()});
    }
    if (loopEnd > loopStart)
        shade(xAt(loopStart), xAt(loopEnd), QColor("#ffba52"), true);

    auto font = painter->font();
    font.setPixelSize(overview ? 11 : 12);
    font.setWeight(QFont::Bold);
    painter->setFont(font);
    const int height = overview ? 16 : 19;
    const QColor dark(10, 11, 14, 230);
    auto drawLane = [&](QList<Tag>& tags, bool top) {
        std::stable_sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) { return a.x < b.x; });
        const int y = top ? 0 : h - height;
        const int edge = top ? height : y - 1;
        const int step = height + 3;
        int free = 0;
        for (int i = 0; i < tags.size(); ++i) {
            const auto& tag = tags[i];
            const int x = tag.x;
            // Keep the stem at the exact sample even if neighbouring badges
            // need to move to stay legible near either edge of the viewport.
            const int limit = w - height - (tags.size() - i - 1) * step;
            const int left = qMax(free, qMin(x + 2, limit));
            const int next = i + 1 < tags.size() ? qMin(tags[i+1].x, limit + step) : w;
            const int room = qMin(125, next - left - height - 12);
            const auto name = !overview && room > 24
                ? painter->fontMetrics().elidedText(tag.name, Qt::ElideRight, room) : QString{};
            const int extra = name.isEmpty() ? 0 : painter->fontMetrics().horizontalAdvance(name) + 10;
            free = left + step + extra;
            const int inset = qMin(height, h / 3);
            painter->fillRect(x - 1, inset, 3, h - 2 * inset, dark);
            painter->fillRect(x, inset, 1, h - 2 * inset, tag.ink);
            if (left + height > w)
                continue;
            painter->fillRect(qMin(x, left), edge, qAbs(left - x) + 1, 1, tag.ink);
            const QRect badge(left, y, height, height);
            painter->fillRect(badge.adjusted(-1, -1, 1, 1), dark);
            painter->fillRect(badge, tag.ink);
            painter->setPen(qGray(tag.ink.rgb()) > 135 ? Qt::black : Qt::white);
            painter->drawText(badge, Qt::AlignCenter, tag.text);
            if (extra) {
                const QRect label(left + height, y, extra, height);
                painter->fillRect(label, dark);
                painter->setPen(Qt::white);
                painter->drawText(label, Qt::AlignCenter, name);
            }
        }
    };
    drawLane(hot, true);
    drawLane(memory, false);
}
