#include "DjLinkProtocol.h"

#include <QBuffer>
#include <QDeadlineTimer>
#include <QImage>
#include <QTcpSocket>
#include <algorithm>
#include <cmath>

namespace djlink
{
namespace
{
    QString utf16(QByteArrayView s)
    {
        QString text(s.size() / 2, Qt::Uninitialized);
        qFromBigEndian<quint16>(s.data(), text.size(), text.data());
        if (text.endsWith(QChar::Null))
            text.chop(1);
        return text;
    }
}

LoopRange displayLoop(const QVariantMap& fields, QByteArrayView grid)
{
    LoopRange range{fields.value("loopStart").toDouble(), fields.value("loopEnd").toDouble()};
    const int beats = fields.value("loopBeats").toInt();
    const int count = (grid.size() - 20) / 16;
    if (range.end <= range.start)
        return range;

    // Prefer a uniquely matching stored loop, including off-grid loops.
    constexpr double unit = 0.065536;
    const auto cues = fields.value("cues").toList();
    LoopRange saved;
    for (const auto& entry : cues) {
        const auto cue = entry.toMap();
        const double a = cue.value("ms").toDouble() / 1000.;
        const double b = cue.value("endMs").toDouble() / 1000.;
        if (b <= a || a < range.start - 0.0005 || a > range.start + unit + 0.0005
            || b < range.end - 0.0005 || b > range.end + unit + 0.0005)
            continue;
        if (saved.aligned && (saved.start != a || saved.end != b))
            return range;
        saved = {a, b, true};
    }
    if (saved.aligned)
        return saved;
    if (beats < 1 || beats >= count)
        return range;

    // Status timestamps are coarse. Only use grid precision when *both*
    // endpoints agree with one grid interval of the reported beat length.
    auto time = [&](int i) { return qFromLittleEndian<quint32>(grid.data() + 24 + i * 16) / 1000.; };
    int lo = 0, hi = count - beats;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (time(mid) < range.start - 0.0005)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (int i = lo; i < count - beats && time(i) <= range.start + unit + 0.0005; ++i) {
        const double end = time(i + beats);
        if (end < range.end - 0.0005 || end > range.end + unit + 0.0005)
            continue;
        return {time(i), end, true};
    }
    return range;
}

QVariantList decodeCues(const Message& message)
{
    QVariantList cues;
    const bool extended = message.type == 0x4e02;
    if ((!extended && message.type != 0x4702) || message.args.value(1).toUInt())
        return {};
    const auto records = message.args.value(3).toByteArray();
    const auto times = message.args.value(8).toByteArray();
    if (records.size() != message.args.value(2).toUInt())
        return {};
    QByteArrayView data(records);
    while (!data.isEmpty() && cues.size() < 64) {
        if (data.size() < 36)
            return {};
        const auto len = extended ? qFromLittleEndian<quint32>(data.data()) : 36u;
        if (len < (extended ? 0x4au : 36u) || len > data.size())
            return {};
        const int slot = byte(data, extended ? 4 : 2);
        const bool loop = extended ? byte(data, 6) == 2 : byte(data, 0) != 0;
        const int rate = extended ? qFromLittleEndian<quint16>(data.data() + 10) : 150;
        if (!rate)
            return {};
        double ms = qFromLittleEndian<quint32>(data.data() + 12) * 1000. / rate;
        double end = loop ? (qFromLittleEndian<quint32>(data.data() + 16) + (extended ? 0. : 1.)) * 1000. / rate : 0;
        QString label, color;
        if (extended) {
            const int bytes = qFromLittleEndian<quint16>(data.data() + 0x48);
            const int at = 0x4a + bytes;
            if (at > int(len) || bytes % 2)
                return {};
            label.resize(qMin(bytes / 2, 128));
            qFromLittleEndian<quint16>(data.data() + 0x4a, label.size(), label.data());
            label.remove(QChar::Null);
            if (at + 8 <= int(len)) {
                const QColor rgb(byte(data, at + 5), byte(data, at + 6), byte(data, at + 7));
                if (rgb != Qt::black)
                    color = rgb.name();
            }
        } else if (times.size() >= (cues.size() + 1) * 8) {
            const auto* t = times.constData() + cues.size() * 8;
            ms = qFromLittleEndian<quint32>(t);
            if (loop)
                end = qFromLittleEndian<quint32>(t + 4);
        }
        if (slot > 8 || ms > 65535000 || end > 65535000 || (loop && end <= ms))
            return {};
        cues.append(QVariantMap{{"slot", slot}, {"ms", qRound(ms)}, {"endMs", qRound(end)},
                                 {"label", label}, {"color", color}});
        data = data.sliced(len);
    }
    return data.isEmpty() ? cues : QVariantList{};
}

std::optional<Event> decode(quint16 port, QByteArrayView p)
{
    Event e;
    if (port == 51337) {
        if (p.size() < 38 || !p.startsWith("smaa"))
            return { };
        e.token = p.sliced(4, 16).toByteArray().toHex();
        p = p.sliced(20);
        for (auto key : { "name", "action", "software", "version" }) {
            if (p.size() < 4)
                return { };
            const auto length = word(p, 0);
            if (length > 512 || length % 2 || length + 4 > p.size())
                return { };
            e.fields[key] = utf16(p.sliced(4, length));
            p = p.sliced(4 + length);
        }
        if (p.size() != 2 || e.fields["action"] != "DISCOVERER_HOWDY_")
            return { };
        e.fields["port"] = qFromBigEndian<quint16>(p.data());
        e.model = e.fields["name"].toString();
        return e;
    }
    if (!p.startsWith(magic) || p.size() < 36)
        return { };
    e.model = QString::fromLatin1(p.sliced(port == 50000 ? 12 : 11, 20)).section(QChar::Null, 0, 0).trimmed();
    const auto type = byte(p, 10);
    e.number = byte(p, 33);
    auto& m = e.fields;
    if (port == 50000 && type == 6 && p.size() >= 54) {
        e.number = byte(p, 36);
        m["deviceType"] = byte(p, 52);
    } else if (port == 50002 && type == 10 && p.size() >= 208) {
        const auto flags = byte(p, 137);
        const int state = byte(p, 123);
        m["playing"] = bool(flags & 64) || state == 3 || state == 4 || state == 7;
        // P1 and PLAY can stay set when the platter is held. P2's low
        // nibble distinguishes stop/hold (E) from motion (A).
        m["held"] = (byte(p, 139) & 0x0f) == 0x0e;
        m["reverse"] = byte(p, 157) == 1 && !m.value("held").toBool() && (state == 3 || state == 4);
        m["master"] = bool(flags & 32);
        m["sync"] = bool(flags & 16);
        m["onAir"] = bool(flags & 8);
        m["source"] = byte(p, 40);
        m["slot"] = byte(p, 41);
        m["kind"] = byte(p, 42);
        m["track"] = word(p, 44);
        m["beat"] = word(p, 160) == 0xffffffff ? 0u : word(p, 160);
        m["barBeat"] = byte(p, 166);
        m["playState"] = state;
        m["firmware"] = QString::fromLatin1(p.sliced(124, 4)).section(QChar::Null, 0, 0).trimmed();
        m["bpmSync"] = bool(flags & 2) && bool(flags & 16);
        m["slipping"] = byte(p, 157) == 0x0b;
        m["jogMode"] = byte(p, 157) == 9 ? "VINYL" : byte(p, 157) == 13 ? "CDJ" : "";
        m["emergency"] = state == 0x12 || byte(p, 186) == 1;
        m["unsafeEject"] = byte(p, 184) == 1 || byte(p, 185) == 1;
        const int countdown = qFromBigEndian<quint16>(p.data() + 164);
        m["cueBeats"] = countdown <= 256 ? countdown : -1;
        m["handoff"] = byte(p, 159);
        // Older status variants end before the optional beat-count field.
        const bool extended = p.size() >= 0x1c2;
        const double start = extended ? word(p, 0x1b6) * 0.065536 : 0;
        const double end = extended ? word(p, 0x1be) * 0.065536 : 0;
        const int beats = p.size() >= 0x1ca ? qFromBigEndian<quint16>(p.data() + 0x1c8) : 0;
        const bool valid = state >= 3 && state <= 9 && start < end && end <= 65535;
        m["looping"] = state == 4 || valid;
        m["loopStart"] = valid ? start : 0;
        m["loopEnd"] = valid ? end : 0;
        m["loopBeats"] = valid || state == 4 ? beats : 0;
    } else if ((port == 50001 || port == 50002) && type == 0x39 && p.size() >= 0xe6
               && e.model.startsWith("DJM-")) {
        // Optional DJM state, independent of the four/six on-air flags.
        QVariantList strips;
        const int count = e.model.startsWith("DJM-V10") ? 6 : 4;
        for (int i = 0; i < count; ++i) {
            const int base = 36 + i * 24;
            strips.append(QVariantMap{{"fader", byte(p, base + 11)}, {"cue", bool(byte(p, base + 9))},
                                      {"high", byte(p, base + 3)}, {"mid", byte(p, base + 4)},
                                      {"low", byte(p, base + 6)}, {"trim", byte(p, base + 1)}});
        }
        m["mix"] = QVariantMap{{"strips", strips}, {"cross", byte(p, 0xb4)}, {"master", byte(p, 0xb7)},
                               {"fxOn", bool(byte(p, 0xcc))}, {"depth", byte(p, 0xcb)},
                               {"low", bool(byte(p, 0xc6))}, {"mid", bool(byte(p, 0xc7))},
                               {"high", bool(byte(p, 0xc8))}};
        return e;
    } else if (port == 50001 && type == 2 && p.size() >= 40) {
        // Momentary commands, never infer a channel fader position from them.
        QStringList actions;
        for (int i = 0; i < 4; ++i) {
            const int command = byte(p, 36 + i);
            if (command <= 1)
                actions.append(QStringLiteral("CH %1 %2").arg(i + 1).arg(command ? "STOP" : "START"));
        }
        m["faderCommand"] = actions.join("  ·  ");
        return e;
    } else if (port == 50001 && type == 3 && p.size() >= 0x2d) {
        QVariantList channels;
        for (int i = 0; i < (p.size() >= 0x35 ? 6 : 4); ++i)
            channels.append(bool(byte(p, i < 4 ? 36 + i : 41 + i)));
        m["channels"] = channels;
        return e;
    } else if (port == 50001 && type == 0x28 && p.size() >= 96) {
        m["barBeat"] = byte(p, 92);
    } else if (port == 50001 && type == 0x0b && p.size() >= 60) {
        m["duration"] = word(p, 36);
        if (word(p, 40) > 65535000)
            return {};
        m["position"] = word(p, 40) / 1000.0;
        m["pitch"] = qint32(word(p, 44)) / 100.0;
        m["bpm"] = word(p, 56) / 10.0;
        return e;
    } else if (port == 50002 && type == 0x29 && p.size() >= 56) {
        m["mixer"] = e.number == 33 || e.model.startsWith("DJM");
        m["sync"] = bool(byte(p, 39) & 16);
        m["handoff"] = byte(p, 54);
        m["master"] = bool(byte(p, 39) & 32);
        m["barBeat"] = byte(p, 55);
    } else {
        return { };
    }
    if (port != 50000) {
        const int offset = port == 50001 ? 84 : type == 10 ? 140 : 40;
        // Allow a real -100% stop in Wide mode. Only assume nominal
        // speed for incomplete player status with no secondary state.
        const auto raw = word(p, offset);
        const double ratio = !raw && type == 10 && !byte(p, 139) ? 1. : raw / 1048576.0;
        const auto bpm = qFromBigEndian<quint16>(p.data() + offset + 6);
        if (type == 10 || type == 0x29)
            m["sourceBpm"] = bpm == 65535 ? 0. : bpm / 100.;
        if (bpm != 65535 && ratio <= 4) {
            m["pitch"] = (ratio - 1) * 100;
            m["bpm"] = bpm * ratio / 100;
        }
    }
    return e;
}

int discoveryAdapter(const QList<Adapter>& adapters, quint32 incomingIndex, const QHostAddress& sender,
    quint16 port, QByteArrayView data)
{
    if ((port != 50000 && port != 50002) || sender.isLoopback() || sender.isMulticast() || sender.isNull())
        return -1;
    const auto event = decode(port, data);
    if (!event || event->model.isEmpty()
        || !isLinkPlayer(event->number, event->fields.value("deviceType").toInt(), event->fields.contains("track")))
        return -1;

    int match = -1;
    for (int i = 0; i < adapters.size(); ++i) {
        const auto& adapter = adapters.at(i);
        const auto& local = adapter.address;
        if (sender == local.ip())
            return -1;
        if ((incomingIndex && incomingIndex != quint32(adapter.index)) || sender == local.broadcast()
            || !sender.isInSubnet(local.ip(), local.prefixLength()))
            continue;
        // Some platforms omit the incoming interface. Never guess between overlapping networks.
        if (match >= 0)
            return -1;
        match = i;
    }
    return match;
}

QByteArray announcement(int number, const QHostAddress& ip, const QByteArray& mac, int peers)
{
    QByteArray p(54, 0);
    p.replace(0, 10, magic);
    p[10] = 6;
    p.replace(12, 7, "BrockDJ");
    p[32] = 1;
    p[33] = number > 16 ? 3 : 2;
    p[35] = 54;
    p[36] = char(number);
    p[37] = 1;
    p.replace(38, 6, mac.leftJustified(6, 0, true));
    p.replace(44, 4, be(ip.toIPv4Address()));
    p[48] = char(std::clamp(peers, 1, 255));
    p[49] = number > 16;
    p[52] = number > 16 ? 4 : 1;
    p[53] = number > 16 ? 8 : 32;
    return p;
}

QByteArray laptopPacket(int type, int size)
{
    QByteArray packet(size, 0);
    packet.replace(0, 10, djlink::magic);
    packet[10] = char(type);
    packet.replace(11, 7, "BrockDJ");
    packet[31] = packet[32] = 1;
    packet[33] = 17;
    if (type != 0x16)
        qToBigEndian<quint16>(size - 36, packet.data() + 34);
    return packet;
}

QByteArray displaySettings(const QVariantMap& options)
{
    // Network DEVSETTING body starts at 40. Display preferences do not
    // change the PWV data or the local monitor's waveform geometry.
    auto packet = laptopPacket(0x47, 72);
    packet[36] = 17;
    packet[37] = 4;
    packet.replace(40, 4, be(0x12345678));
    packet.replace(44, 4, be(1));
    packet[48] = 1;
    packet[49] = options.value("overview").toInt() == 1 ? 2 : 1;
    const int color = options.value("color").toInt();
    packet[50] = color == 1 ? 4 : color == 2 ? 1 : 3; // 3-band, blue, RGB
    packet[51] = 1;
    packet[52] = options.value("key").toInt() == 1 ? 2 : 1;
    packet[53] = options.value("playhead").toInt() == 1 ? 2 : 1;
    packet[56] = 2; // Captured constant, purpose unknown
    return packet;
}

QByteArray laptopPresence(const QHostAddress& ip, const QByteArray& mac, quint8 counter)
{
    auto packet = announcement(17, ip, mac, 1).left(36);
    packet[10] = 2;
    packet[35] = 50;
    return packet + be(ip.toIPv4Address()) + mac.leftJustified(6, 0, true) + char(17 + counter)
        + QByteArray::fromHex("060401");
}

QByteArray loadTrackCommand(int player, quint32 track)
{
    if (player < 1 || player > 6 || !track)
        return {};
    QByteArray packet(88, 0);
    packet.replace(0, 10, magic);
    packet[10] = 0x19;
    packet.replace(11, 7, "BrockDJ");
    packet[31] = packet[32] = 1;
    packet[33] = packet[36] = packet[40] = 17;
    packet[35] = 52;
    packet[41] = 4;
    packet[42] = 1;
    packet.replace(44, 4, be(track));
    packet[51] = packet[75] = 50;
    packet[64] = char(player - 1);
    return packet;
}

void PlayerClock::observe(qint64 now, const QVariantMap& fields, QByteArrayView grid)
{
    if (fields.contains("position")) {
        precise(now, fields.value("position").toDouble());
    } else if (fields.contains("track")) {
        loop = fields.value("looping").toBool() ? displayLoop(fields, grid) : LoopRange{};
        const int state = fields.value("playState").toInt();
        const bool moving = fields.value("playing").toBool() && !fields.value("held").toBool()
            && (state == 0 || state == 3 || state == 4 || state == 7);
        double rate = moving ? 1 + fields.value("pitch").toDouble() / 100 : 0;
        if (fields.value("reverse").toBool())
            rate = -rate;
        // Retain the expected speed even while precise positions drive the display.
        transportRate = rate;
        if (trackingJog && hasPositionSince(now - 100)) {
            if (cruising && !rate) {
                anchor = lastReported;
                at = now;
                cruising = false;
                speed = correction = 0;
            }
            return;
        }
        status(now, fields.value("beat").toUInt(), rate, fields.value("bpm").toDouble(), grid);
    }
}

double PlayerClock::position(qint64 now) const
{
    // Do not run indefinitely when the player drops off the network.
    // Normal 30 Hz reports are farther apart than the short scratch horizon.
    const qint64 horizon = trackingJog ? (cruising ? 100 : 25) : 750;
    const double elapsed = std::clamp<qint64>(now - at, 0, horizon) / 1000.;
    const double limit = std::abs(speed) * elapsed * 0.08;
    const double next = anchor + speed * elapsed + std::clamp(correction, -limit, limit);
    // Only wrap estimates. A real jog/seek sample is always authoritative.
    if (!trackingJog && estimated(now) && loop.end > loop.start && anchor >= loop.start && anchor < loop.end
        && (next >= loop.end || next < loop.start)) {
        const double length = loop.end - loop.start;
        const double offset = std::fmod(next - loop.start, length);
        return loop.start + (offset < 0 ? length + offset : offset);
    }
    return qMax(0., next);
}

void PlayerClock::precise(qint64 now, double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0 || seconds > 65535)
        return;
    // Measure signed source motion, including jog movement while paused.
    // Equal timestamps are a hold. Never extrapolate a cue jump or UDP burst.
    const double predicted = position(now);
    const auto dt = now - lastExact;
    // Never carry a scratch velocity across a gap in the stream.
    if (trackingJog && dt > 100)
        speed = 0;
    trackingJog = lastExact >= 0 && (dt <= 100 || seconds == lastReported);
    const double delta = seconds - lastReported;
    // Filter network arrival jitter only when source motion agrees with
    // transport. Holds, jog reversals, seeks and loop wraps take effect now.
    cruising = trackingJog && dt > 0 && delta * transportRate > 0
        && std::abs(delta - transportRate * dt / 1000.) < 0.014
        && std::abs(seconds - predicted) < 0.020;
    correction = 0;
    anchor = seconds;
    if (cruising) {
        anchor = predicted;
        speed = transportRate;
        correction = seconds - predicted;
    } else if (trackingJog) {
        const double slope = dt > 0 ? delta * 1000. / dt : 0.;
        speed = std::abs(slope) <= 4. ? slope : 0.;
    }
    lastReported = seconds;
    at = lastExact = now;
}

void PlayerClock::status(qint64 now, quint32 beat, double rate, double bpm, QByteArrayView grid)
{
    anchor = position(now);
    at = now;
    trackingJog = cruising = false;
    transportRate = speed = qBound(-4., rate, 4.);
    if (!speed || !estimated(now))
        correction = 0;
    const bool changed = beat != lastBeat;
    if (changed)
        beatAt = now;
    const bool valid = beat && grid.size() >= 20 && beat <= quint32((grid.size() - 20) / 16);
    if (estimated(now) && valid && (changed || !hadGrid)) {
        // Crossing a beat backwards enters the interval at its upper edge.
        const auto index = speed < 0 && beat < quint32((grid.size() - 20) / 16) ? beat : beat - 1;
        const double marker = qFromLittleEndian<quint32>(grid.data() + 24 + 16 * index) / 1000.;
        // Late grid delivery must not restart the currently playing beat.
        const double target = marker + speed * std::clamp<qint64>(now - beatAt, 0, 1500) / 1000.;
        const bool adjacent = speed > 0 ? beat == lastBeat + 1 : beat + 1 == lastBeat;
        if (hadGrid && adjacent && speed && std::abs(target - anchor) < 0.12) {
            correction = target - anchor;
        } else {
            anchor = target;
            correction = 0;
        }
    } else if (lastExact < 0 && !valid && beat && changed && bpm > 0 && speed > 0
               && (!lastBeat || beat < lastBeat || beat - lastBeat > 1)) {
        anchor = (beat - 1) * 60. * speed / bpm;
    }
    lastBeat = beat;
    hadGrid = valid;
}

QByteArray Message::encode() const
{
    QByteArray p = QByteArray(1, 17) + be(0x872349ae) + char(17) + be(id) + char(16) + be(type).right(2)
        + char(15) + char(args.size()) + char(20) + be(12);
    QByteArray tags(12, 0), body;
    if (args.size() > 12)
        return { };
    for (int i = 0; i < args.size(); ++i) {
        const auto& v = args[i];
        if (v.typeId() == QMetaType::QString) {
            const auto text = v.toString() + QChar::Null;
            QByteArray s(text.size() * 2, Qt::Uninitialized);
            qToBigEndian<quint16>(text.utf16(), text.size(), s.data());
            tags[i] = 2;
            body += char(38) + be(text.size()) + s;
        } else if (v.typeId() == QMetaType::QByteArray) {
            tags[i] = 3;
            const auto data = v.toByteArray();
            if (!data.isEmpty())
                body += char(20) + be(data.size()) + data;
        } else {
            tags[i] = 6;
            body += char(17) + be(v.toUInt());
        }
    }
    return p + tags + body;
}

int Message::parse(QByteArrayView p)
{
    // CDJ-3000 returns compact argument type tables. Others pad them to 12.
    if (p.size() < 20)
        return 0;
    if (p[0] != 17 || word(p, 1) != 0x872349ae || p[5] != 17 || p[10] != 16 || p[13] != 15 || byte(p, 14) > 32
        || p[15] != 20 || word(p, 16) < byte(p,14) || word(p,16)>32)
        return -1;
    id = word(p, 6);
    type = qFromBigEndian<quint16>(p.data() + 11);
    args.clear();
    int pos = 20 + int(word(p,16));
    if (p.size() < pos)
        return 0;
    for (int i = 0; i < byte(p, 14); ++i) {
        const int tag = byte(p, 20 + i);
        if (tag == 3 && i && args.last().toUInt() == 0) {
            args.append(QByteArray { });
            continue;
        }
        if (pos >= p.size())
            return 0;
        const int code = byte(p, pos++);
        if (code >= 15 && code <= 17) {
            if (tag != code - 11)
                return -1;
            const int size = 1 << (code - 15);
            if (pos + size > p.size())
                return 0;
            quint32 value = 0;
            for (int j = 0; j < size; ++j)
                value = (value << 8) | byte(p, pos++);
            args.append(value);
        } else if ((code == 20 && tag == 3) || (code == 38 && tag == 2)) {
            if (pos + 4 > p.size())
                return 0;
            const auto count = word(p, pos);
            if (count > (code == 20 ? 1048576u : 4096u))
                return -1;
            const int size = int(count) * (code == 20 ? 1 : 2);
            pos += 4;
            if (pos + size > p.size())
                return 0;
            const auto data = p.sliced(pos, size);
            args.append(code == 20 ? QVariant(data.toByteArray()) : QVariant(utf16(data)));
            pos += size;
        } else {
            return -1;
        }
    }
    return pos;
}

// Canonical in-memory representation is a big-endian PWV5 column at 150 Hz.
// Bound both frame count and section length before allocating or slicing.
QByteArray detailColumns(QByteArrayView blob, bool rgb, int duration)
{
    constexpr int limit = 512 * 1024;
    auto valid = [duration](qsizetype n) {
        return n > 0 && n <= limit && (duration <= 0 || qAbs(n - qint64(duration) * 150) <= 300);
    };
    if (rgb) {
        if (blob.size() >= 28 && blob.sliced(4, 4) == "PWV5")
            blob = blob.sliced(4);
        if (blob.size() < 24 || !blob.startsWith("PWV5") || word(blob, 4) != 24 || word(blob, 12) != 2)
            return {};
        const auto count = word(blob, 16);
        if (!valid(count) || word(blob, 8) != 24 + count * 2 || blob.size() < 24 + count * 2)
            return {};
        return blob.sliced(24, count * 2).toByteArray();
    }
    if (blob.size() >= 20 && qFromLittleEndian<quint32>(blob.data()) == blob.size() - 20
        && qFromLittleEndian<quint32>(blob.data() + 12) == 150)
        blob = blob.sliced(20);
    if (!valid(blob.size()))
        return {};
    QByteArray result(blob.size() * 2, Qt::Uninitialized);
    for (qsizetype i = 0; i < blob.size(); ++i) {
        const auto sample = quint8(blob[i]);
        const int light = sample >> 5;
        const quint16 packed = (light << 13) | ((3 + light / 2) << 10) | (7 << 7) | ((sample & 31) << 2);
        qToBigEndian(packed, result.data() + 2 * i);
    }
    return result;
}

QString previewImage(const QByteArray& blob)
{
    const int stride = blob.size() == 400 ? 1 : 2;
    if (blob.size() == 400 || blob.size() == 800 || blob.size() == 900 || blob.size() == 904) {
        QImage image(400, 64, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        for (int x = 0; x < 400; ++x) {
            const int h = byte(blob, x * stride) & 31;
            const int light = stride == 1 ? byte(blob, x) >> 5 : byte(blob, x * stride + 1) & 7;
            for (int y = 32 - h; y < 32 + h; ++y)
                image.setPixel(x, y, qRgb(65 + light * 21, 142 + light * 14, 245));
        }
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (image.save(&buffer, "PNG"))
            return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    }
    return { };
}

// A CDJ may append a four-byte trailer. Older senders leave the header
// counts blank, so validate the record boundaries and timestamps as well.
QByteArray normalizedGrid(QByteArrayView payload)
{
    if (payload.size() < 36)
        return {};
    const auto count = (payload.size() - 20) / 16;
    const auto bytes = count * 16;
    const auto trailer = payload.size() - 20 - bytes;
    const auto declared = qFromLittleEndian<quint32>(payload.data() + 4);
    const auto length = qFromLittleEndian<quint32>(payload.data() + 8);
    if (count > 65535 || (trailer != 0 && trailer != 4)
        || (declared && declared != count) || (length && length != bytes))
        return {};
    quint32 previous = 0;
    for (int i = 0; i < count; ++i) {
        const auto ms = qFromLittleEndian<quint32>(payload.data() + 24 + i * 16);
        if ((i && ms <= previous) || ms > 65535000)
            return {};
        previous = ms;
    }
    return payload.first(20 + bytes).toByteArray();
}

// Called exclusively on a worker. Bound the total time, data and menu size
// independently of how slowly a disconnected or busy player replies.
QVariantMap fetch(const QHostAddress& host, int localNumber, int slot, quint32 track, bool gridOnly, int trackType)
{
    QVariantMap result;
    QDeadlineTimer deadline(12000);
    QTcpSocket query, db;
    auto read = [&](QTcpSocket& socket) {
        return !deadline.hasExpired()
            && (socket.bytesAvailable()
                || socket.waitForReadyRead(int(std::min<qint64>(3500, deadline.remainingTime()))));
    };
    query.connectToHost(host, 12523);
    if (!query.waitForConnected(900))
        return result;
    query.write(be(15) + QByteArray("RemoteDBServer\0", 15));
    QByteArray portBytes;
    while (portBytes.size() < 2 && read(query))
        portBytes += query.read(2 - portBytes.size());
    if (portBytes.size() != 2)
        return result;
    const auto port = qFromBigEndian<quint16>(portBytes.data());
    if (port < 1024 || port == 65535)
        return result;
    db.setReadBufferSize(1100000);
    db.connectToHost(host, port);
    if (!db.waitForConnected(900))
        return result;
    const auto greeting = QByteArray(1, 17) + be(1);
    db.write(greeting);
    QByteArray input;
    while (input.size() < 5 && read(db))
        input += db.read(5 - input.size());
    if (input != greeting)
        return result;
    input.clear();
    auto receive = [&](quint32 id) -> Message {
        Message m;
        while (!deadline.hasExpired()) {
            const int used = m.parse(input);
            if (used > 0) {
                input.remove(0, used);
                return m.id == id ? m : Message { };
            }
            if (used < 0 || input.size() > 1100000 || !read(db))
                break;
            input += db.read(65536);
        }
        return { };
    };
    auto ask = [&](Message m) {
        db.write(m.encode());
        return receive(m.id);
    };
    if (ask({ 0xfffffffe, 0, { localNumber } }).type != 0x4000)
        return result;
    const auto main = (localNumber << 24) | (1 << 16) | (slot << 8) | trackType;
    const auto data = main + (7 << 16);
    // Grid data is useful on its own even if artwork, previews or metadata
    // are unavailable. A retry can request just this small response.
    const auto grid = ask({ 1, 0x2204, { data, track } });
    if (grid.type == 0x4602 && grid.args.value(1).toUInt() == 0) {
        const auto records = normalizedGrid(grid.args.value(3).toByteArray());
        if (!records.isEmpty())
            result["grid"] = records;
    }
    if (gridOnly) {
        db.write(Message { 0xfffffffe, 0x100, { } }.encode());
        db.disconnectFromHost();
        return result;
    }
    const auto preview = ask({ 2, 0x2004, { data, 1, track, 0 } });
    if (!preview.type)
        return result;
    if (preview.type == 0x4402) {
        const auto blob = preview.args.value(3).toByteArray();
        const auto image = previewImage(blob);
        if (!image.isEmpty())
            result["wave"] = image;
    }
    const auto menu = ask({ 3, 0x2002, { main, track } });
    if (!menu.type)
        return result;
    const auto count = menu.args.value(1).toUInt();
    if (menu.type == 0x4000 && count && count <= 64
        && ask({ 4, 0x3000, { main, 0, count, 0, count, 0 } }).type == 0x4001) {
        for (quint32 i = 0; i < count; ++i) {
            auto row = receive(4);
            if (row.type != 0x4101 || row.args.size() < 7)
                return result;
            const auto label = row.args[3].toString().left(256);
            switch (row.args[6].toUInt() & 0xffff) {
            case 4:
                result["title"] = label;
                break;
            case 7:
                result["artist"] = label;
                break;
            case 6:
                result["genre"] = label;
                break;
            case 2:
                result["album"] = label;
                break;
            case 11:
                result["duration"] = row.args[1].toUInt();
                break;
            case 15:
                result["key"] = label;
                break;
            }
        }
        if (receive(4).type != 0x4201)
            return result;
    }
    if (!deadline.hasExpired()) {
        const auto duration = result.value("duration").toInt();
        const auto color = ask({ 5, 0x2c04, { main, track, 0x35565750, 0x00545845 } });
        QByteArray columns;
        if (color.type == 0x4f02 && color.args.value(1).toUInt() == 0)
            columns = detailColumns(color.args.value(3).toByteArray(), true, duration);
        if (columns.isEmpty() && color.type && !deadline.hasExpired()) {
            const auto blue = ask({ 6, 0x2904, { main, track, 0 } });
            if (blue.type == 0x4a02 && blue.args.value(1).toUInt() == 0)
                columns = detailColumns(blue.args.value(3).toByteArray(), false, duration);
        }
        if (!columns.isEmpty())
            result["columns"] = columns;
    }
    if (trackType == 1 && !deadline.hasExpired()) {
        auto cues = ask({7, 0x2b04, {data, track, 0}});
        if (cues.type && (cues.type != 0x4e02 || cues.args.value(1).toUInt() == 50) && !deadline.hasExpired())
            cues = ask({8, 0x2104, {data, track}});
        if (cues.type == 0x4e02 || cues.type == 0x4702)
            result["cues"] = decodeCues(cues);
    }
    db.write(Message { 0xfffffffe, 0x100, { } }.encode());
    db.disconnectFromHost();
    return result;
}
}
