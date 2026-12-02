#include "Flx10BeatFxDisplay.h"
#include "Flx10Protocol.h"

#include <QString>

#include <algorithm>
#include <cmath>

namespace flx10 {
namespace {

const QByteArray kPrefix = QByteArray::fromHex("F00040050000040100");
const QByteArray kGate = QByteArray::fromHex(QByteArray(flx10_protocol::kEnterHid));
const QByteArray kPoll = QByteArray::fromHex(QByteArray(flx10_protocol::kKeepAlive));

QByteArray message(QByteArrayView payload)
{
    QByteArray packet = kPrefix;
    packet.append(payload);
    packet.append(char(0xf7));
    return packet;
}

QByteArray textPayload(QByteArrayView text, qsizetype size, qsizetype leadingZeros = 0)
{
    if (text.size() > size || std::any_of(text.begin(), text.end(),
        [](unsigned char ch) { return ch < 0x20 || ch > 0x7e; }))
        return {};
    QByteArray padded(leadingZeros + size, '\0');
    std::copy(text.begin(), text.end(), padded.begin() + leadingZeros);
    return beatfx::pack7Bit(padded);
}

QByteArray bpmPayload(double bpm)
{
    if (!std::isfinite(bpm) || bpm < 0 || bpm >= 655.355)
        return {};
    const auto value = static_cast<unsigned>(std::lround(bpm * 100.0));
    if (value > 0xffff)
        return {};
    QByteArray result(6, '\0');
    for (int nibble = 0; nibble < 4; ++nibble)
        result[2 + nibble] = static_cast<char>((value >> (12 - 4 * nibble)) & 0x0f);
    return result;
}

} // namespace

QByteArray beatfx::pack7Bit(QByteArrayView bytes)
{
    QByteArray result;
    result.reserve((bytes.size() * 8 + 6) / 7);
    unsigned bits = 0;
    int count = 0;
    for (const unsigned char byte : bytes) {
        bits |= static_cast<unsigned>(byte) << count;
        count += 8;
        while (count >= 7) {
            result.append(static_cast<char>(bits & 0x7f));
            bits >>= 7;
            count -= 7;
        }
    }
    if (count > 0)
        result.append(static_cast<char>(bits));
    return result;
}

std::optional<QByteArray> beatfx::unpack7Bit(QByteArrayView packed, qsizetype size)
{
    if (size < 0 || packed.size() != size + size / 7 + (size % 7 != 0))
        return std::nullopt;
    QByteArray result;
    result.reserve(size);
    unsigned bits = 0;
    int count = 0;
    for (const unsigned char byte : packed) {
        if (byte > 0x7f)
            return std::nullopt;
        bits |= static_cast<unsigned>(byte) << count;
        count += 7;
        if (count >= 8 && result.size() < size) {
            result.append(static_cast<char>(bits & 0xff));
            bits >>= 8;
            count -= 8;
        }
    }
    if (result.size() != size || bits != 0)
        return std::nullopt;
    return result;
}

QByteArray beatfx::parameter(QByteArrayView text)
{
    const auto packed = textPayload(text, 5);
    return packed.isEmpty() ? QByteArray{} : message(QByteArray::fromHex("000B") + packed);
}

QByteArray beatfx::mixerBpm(double bpm, int flag1, int flag2)
{
    const auto payload = bpmPayload(bpm);
    if (payload.isEmpty() || flag1 < 0 || flag1 > 127 || flag2 < 0 || flag2 > 127)
        return {};
    return message(QByteArray::fromHex("000C") + payload + char(flag1) + char(flag2));
}

QByteArray beatfx::channelBpm(int channel, double bpm)
{
    const auto payload = bpmPayload(bpm);
    if (channel < 1 || channel > 4 || payload.isEmpty())
        return {};
    return message(QByteArray(1, char(0x10 + channel)) + payload);
}

QByteArray beatfx::effectName(QByteArrayView name)
{
    const auto packed = textPayload(name, 32, 1);
    return packed.isEmpty() ? QByteArray{} : message(QByteArray::fromHex("000A00280026") + packed);
}

QByteArray beatfx::selector(int note, bool on)
{
    if (note < 0 || note > 127)
        return {};
    return QByteArray(1, char(0x94)) + char(note) + char(on ? 0x7f : 0);
}

std::optional<int> beatfx::decodeSelector(QByteArrayView packet, int first, int count)
{
    if (packet.size() != 3 || static_cast<unsigned char>(packet[0]) != 0x94 || packet[2] != 0x7f)
        return std::nullopt;
    const int position = static_cast<unsigned char>(packet[1]) - first;
    return position >= 0 && position < count ? std::optional<int>{position} : std::nullopt;
}

std::optional<double> beatfx::readBpm(QByteArrayView nibbles)
{
    if (nibbles.size() != 4)
        return std::nullopt;
    unsigned value = 0;
    for (const unsigned char nibble : nibbles) {
        if (nibble > 0x0f)
            return std::nullopt;
        value = (value << 4) | nibble;
    }
    return value / 100.0;
}

QString beatfx::describe(QByteArrayView packet)
{
    if (packet.size() <= kPrefix.size() || !packet.startsWith(kPrefix) ||
        static_cast<unsigned char>(packet.back()) != 0xf7)
        return {};
    const auto body = packet.sliced(kPrefix.size(), packet.size() - kPrefix.size() - 1);
    if (body.size() == 8 && body.startsWith(QByteArrayView("\0\x0b", 2))) {
        if (auto text = unpack7Bit(body.sliced(2), 5))
            return QStringLiteral("Parameter: %1").arg(QString::fromLatin1(text->constData()));
    }
    if (body.size() == 10 && body.startsWith(QByteArrayView("\0\x0c\0\0", 4))) {
        if (const auto bpm = readBpm(body.sliced(4, 4)))
            return QStringLiteral("Mixer: %1 BPM, flags %2 %3")
                .arg(*bpm, 0, 'f', 2)
                .arg(static_cast<unsigned char>(body[8]), 2, 16, QLatin1Char('0'))
                .arg(static_cast<unsigned char>(body[9]), 2, 16, QLatin1Char('0'));
    }
    if (body.size() == 7 && body[0] >= 0x11 && body[0] <= 0x14 && body[1] == 0 && body[2] == 0) {
        if (const auto bpm = readBpm(body.sliced(3)))
            return QStringLiteral("Experimental CH %1: %2 BPM").arg(body[0] - 0x10).arg(*bpm, 0, 'f', 2);
    }
    if (body.size() == 44 && body.startsWith(QByteArrayView("\0\x0a\0\x28\0\x26", 6))) {
        if (auto name = unpack7Bit(body.sliced(6), 33); name && name->front() == '\0')
            return QStringLiteral("Experimental name: %1").arg(QString::fromLatin1(name->constData() + 1));
    }
    return {};
}

void Flx10BeatFxDisplay::start()
{
    stop();
    m_running = true;
}

void Flx10BeatFxDisplay::stop()
{
    m_running = false;
    m_initialised = false;
    m_keepAliveSent = false;
    m_nextSend = 0;
    m_nextKeepAlive = 0;
    m_lastBpm.clear();
    resync();
}

void Flx10BeatFxDisplay::resync()
{
    m_sentEffect = m_sentChannel = m_sentActive = -1;
    m_sentParameter.clear();
    m_sentBpm.clear();
    m_manual.clear();
}

void Flx10BeatFxDisplay::setExternalSession(bool external)
{
    if (m_externalSession == external)
        return;
    m_externalSession = external;
    if (m_running)
        start();
}

void Flx10BeatFxDisplay::update(const State& state)
{
    m_state = state;
    m_parameter = beatfx::parameter(state.parameter);
    m_bpm = beatfx::mixerBpm(state.bpm);
}

void Flx10BeatFxDisplay::setSpacing(int milliseconds)
{
    m_spacing = std::clamp(milliseconds, 4, 100);
}

QString Flx10BeatFxDisplay::transmittedBpm() const
{
    if (m_lastBpm.isEmpty())
        return {};
    const auto bpm = beatfx::readBpm(QByteArrayView(m_lastBpm).sliced(13, 4));
    return bpm ? QString::number(*bpm, 'f', 2) : QString{};
}

bool Flx10BeatFxDisplay::enqueueManual(QByteArray packet)
{
    if (!m_running || packet.isEmpty() || !m_manual.isEmpty())
        return false;
    m_manual = std::move(packet);
    return true;
}

void Flx10BeatFxDisplay::tick(qint64 timeMs, const Send& send)
{
    if (!m_running || timeMs < m_nextSend)
        return;

    const auto transmit = [&](const QByteArray& packet, const QString& kind) {
        m_nextSend = timeMs + m_spacing;
        return send(packet, kind);
    };
    if (!m_externalSession && !m_initialised) {
        m_initialised = transmit(kGate, QStringLiteral("flx10-session"));
        m_nextSend = timeMs + (m_initialised ? std::max(16, m_spacing) : 250);
        return;
    }
    if (!m_externalSession && timeMs >= m_nextKeepAlive) {
        m_keepAliveSent = transmit(kPoll, QStringLiteral("flx10-keepalive"));
        m_nextKeepAlive = timeMs + flx10_protocol::kKeepAliveIntervalMs;
        return;
    }
    if (!m_manual.isEmpty()) {
        if (transmit(m_manual, QStringLiteral("flx10-test"))
            && m_manual.size() == 20 && m_manual[9] == 0 && m_manual[10] == 0x0c)
            m_lastBpm = m_manual;
        m_manual.clear();
        return;
    }

    const auto changeSelector = [&](int& previous, int desired, int base) {
        if (previous == desired)
            return false;
        const bool deselect = previous >= 0;
        if (transmit(beatfx::selector(base + (deselect ? previous : desired), !deselect),
                     QStringLiteral("flx10-beat-fx"))) {
            previous = deselect ? -1 : desired;
            m_sentBpm.clear();
            m_sentParameter.clear();
        }
        return true;
    };
    if (changeSelector(m_sentEffect, m_state.effect, 0x20)
        || changeSelector(m_sentChannel, m_state.channel, 0x10))
        return;
    if (!m_parameter.isEmpty() && m_sentParameter != m_parameter) {
        if (transmit(m_parameter, QStringLiteral("flx10-beat-fx")))
            m_sentParameter = m_parameter;
        return;
    }
    if (!m_bpm.isEmpty() && m_sentBpm != m_bpm) {
        if (transmit(m_bpm, QStringLiteral("flx10-beat-fx"))) {
            m_sentBpm = m_bpm;
            m_lastBpm = m_bpm;
        }
        return;
    }
    if (m_sentActive != m_state.active
        && transmit(beatfx::selector(0x46, m_state.active), QStringLiteral("flx10-beat-fx")))
        m_sentActive = m_state.active;
}

} // namespace flx10
