#include "controllers/midi/MidiControllerManager.h"

#include "controllers/flx10/Flx10Protocol.h"
#include "controllers/midi/MidiParameterDispatch.h"
#include "deck/DjEngine.h"
#include "fx/FxManager.h"

#include <QDateTime>
#include <QSaveFile>

#include <cmath>

void MidiControllerManager::setFlx10HidKeepAlive(bool active)
{
    m_flx10HidKeepAlive = active;
    m_beatFxDisplay.setExternalSession(active);
}

void MidiControllerManager::serviceFlx10BeatFx(double monotonicSeconds)
{
    if (!m_beatFxDisplay.running())
        return;

    if (m_beatFxDisplayDirty) {
        m_beatFxDisplayDirty = false;
        m_beatFxDisplay.update(flx10BeatFxState());
    }

    m_beatFxDisplay.tick(static_cast<qint64>(monotonicSeconds * 1000),
        [this](const QByteArray& packet, const QString& kind) {
            const bool sent = sendMidiMessageWithDebug(
                juce::MidiMessage(packet.constData(), static_cast<int>(packet.size())), kind);
            traceFlx10BeatFx(sent ? QStringLiteral("OUT") : QStringLiteral("OUT ERROR"), packet);
            return sent;
        });
}

void MidiControllerManager::setFlx10BeatFxSpacing(int ms)
{
    m_beatFxDisplay.setSpacing(ms);
}

void MidiControllerManager::setFlx10BeatFxTrace(bool enabled)
{
    m_flx10BeatFxTrace = enabled;
}

void MidiControllerManager::resyncFlx10BeatFx()
{
    m_beatFxDisplay.resync();
    m_beatFxDisplayDirty = true;
}

void MidiControllerManager::traceFlx10BeatFx(const QString& direction, const QByteArray& packet)
{
    if (!m_flx10BeatFxTrace)
        return;

    constexpr qsizetype maxEntries = 250;
    if (m_flx10BeatFxLog.size() >= maxEntries)
        m_flx10BeatFxLog.removeFirst();
    m_flx10BeatFxLog.append(QStringLiteral("%1 %2 %3")
        .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), direction,
             QString::fromLatin1(packet.toHex(' ')).toUpper()));
}

void MidiControllerManager::traceFlx10BeatFxInput(int msgId, float value, bool noteOff)
{
    if (!m_flx10BeatFxTrace)
        return;
    if (msgId >= 22000 + 0x1b && msgId <= 22000 + 0x20) {
        const char bytes[] {
            char(noteOff ? 0x86 : 0x96), char(msgId - 22000),
            char(midi::clampMidi7bit(static_cast<int>(std::lround(value * 127.0f))))};
        traceFlx10BeatFx(QStringLiteral("FX PART IN"), QByteArray(bytes, 3));
        return;
    }
    if (msgId < 18000 || msgId >= 20000)
        return;

    const int sub = msgId - 18000; // Zero-based MIDI channel 4.
    const bool fxNote = (sub >= 0x10 && sub <= 0x16) || (sub >= 0x20 && sub <= 0x2d)
        || sub == 0x46 || sub == 0x47 || sub == 0x4a || sub == 0x4b || sub == 0x66 || sub == 0x6b;
    const bool depth = sub == 1002 || sub == 1034;
    if (!fxNote && !depth)
        return;
    QByteArray packet;
    packet.append(char(depth ? 0xb4 : noteOff ? 0x84 : 0x94));
    packet.append(char(depth ? sub - 1000 : sub));
    packet.append(char(midi::clampMidi7bit(static_cast<int>(std::lround(value * 127.0f)))));
    traceFlx10BeatFx(QStringLiteral("IN"), packet);
}

bool MidiControllerManager::exportFlx10BeatFxLog(const QUrl& file) const
{
    if (!file.isLocalFile())
        return false;
    QSaveFile output(file.toLocalFile());
    const auto bytes = m_flx10BeatFxLog.join(QLatin1Char('\n')).toUtf8();
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit();
}

QString MidiControllerManager::flx10BeatFxDecode(const QString& hex) const
{
    QByteArray digits;
    for (QChar ch : hex) {
        if (ch.isSpace())
            continue;
        const auto digit = ch.toLower().toLatin1();
        if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f')))
            return tr("Enter hexadecimal bytes.");
        digits.append(digit);
        if (digits.size() > 128)
            return tr("Message is too long.");
    }
    if (digits.size() % 2 != 0)
        return tr("Enter complete hexadecimal bytes.");
    const auto decoded = flx10::beatfx::describe(QByteArray::fromHex(digits));
    return decoded.isEmpty() ? tr("Unrecognized Beat FX SysEx.") : decoded;
}

QString MidiControllerManager::flx10BeatFxTest(int kind, const QString& value, int channel,
                                                bool transmit, bool allowExperimental)
{
    using namespace flx10::beatfx;
    if (kind < 0 || kind > 4)
        return tr("Unknown test command.");
    if (transmit && kind >= 2 && !allowExperimental)
        return tr("Enable experimental commands to send this test.");

    bool bpmValid = false;
    const double bpm = value.trimmed().toDouble(&bpmValid);
    const QByteArray ascii = value.toLatin1();
    const bool asciiValid = QString::fromLatin1(ascii) == value;
    QByteArray packet;
    switch (kind) {
    case 0: if (bpmValid) packet = mixerBpm(bpm); break;
    case 1: if (asciiValid) packet = parameter(ascii); break;
    case 2: if (bpmValid) packet = channelBpm(channel, bpm); break;
    case 3: if (asciiValid) packet = effectName(ascii); break;
    case 4: if (bpmValid) packet = mixerBpm(bpm, 0, 1); break;
    }
    if (packet.isEmpty())
        return tr("Invalid value for this command.");
    const auto hex = QString::fromLatin1(packet.toHex(' ')).toUpper();
    if (!transmit)
        return hex;
    if (!m_beatFxDisplay.running())
        return tr("No FLX10 MIDI output.");
    return m_beatFxDisplay.enqueueManual(packet)
        ? tr("Queued %1").arg(hex) : tr("A test message is already queued.");
}
