#include "controllers/midi/MidiControllerManager.h"
#include "audio/SamplerController.h"
#include "controllers/midi/MidiParameterDispatch.h"
#include "controllers/flx10/Flx10ControllerIdentity.h"
#include "audio/AudioEngine.h"
#include "audio/DeckAudioPipeline.h"
#include "audio/RenderModeRouter.h"
#include "fx/FxManager.h"
#include "fx/FxTypes.h"

using namespace midi;

#include "deck/DjEngine.h"
#include "controllers/midi/ParameterStore.h"
#include "app/SettingsManager.h"
#include "controllers/flx10/Flx10JogRouter.h"
#include "controllers/flx10/Flx10TransportControls.h"
#include "stems/StemTrackData.h"

#include <QDebug>
#include <QMetaObject>
#include <QScopedValueRollback>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <exception>
#include <array>
#include <ranges>
#include <utility>

namespace {

// Hardware-panel tables and the parameter-id shapes this controller emits.
// Only this bridge speaks them, so they stay private to it.

struct SoundColorModeMapping {
    const char* paramId;
    const char* mode;
};
constexpr std::array<SoundColorModeMapping, 6> kSoundColorModes {{
    { "sound_color_fx_space", "Space" },
    { "sound_color_fx_dub_echo", "D.Echo" },
    { "sound_color_fx_crush", "Crush" },
    { "sound_color_fx_pitch", "Pitch" },
    { "sound_color_fx_noise", "Noise" },
    { "sound_color_fx_filter", "Filter" }
}};

struct BeatFxChannelMapping {
    const char* paramId;
    MidiBeatFxTarget target;
};
constexpr std::array<BeatFxChannelMapping, 7> kBeatFxChannels {{
    { "beat_fx_channel_deck_a", MidiBeatFxTarget::DeckA },
    { "beat_fx_channel_deck_b", MidiBeatFxTarget::DeckB },
    { "beat_fx_channel_deck_c", MidiBeatFxTarget::DeckC },
    { "beat_fx_channel_deck_d", MidiBeatFxTarget::DeckD },
    { "beat_fx_channel_master", MidiBeatFxTarget::Master },
    { "beat_fx_channel_mic", MidiBeatFxTarget::Mic },
    { "beat_fx_channel_sampler", MidiBeatFxTarget::Sampler }
}};

struct ActivePart {
    const char* control;
    int note;
    unsigned mask;
};
constexpr unsigned stemBit(brockdj::stems::Stem stem)
{
    return 1u << static_cast<int>(stem);
}
constexpr std::array<ActivePart, 3> kActiveParts {{
    {"active_part_drums", 0x0d, stemBit(brockdj::stems::Stem::Drums)},
    {"active_part_vocal", 0x0e, stemBit(brockdj::stems::Stem::Vocals)},
    {"active_part_inst", 0x0f, stemBit(brockdj::stems::Stem::Melody) | stemBit(brockdj::stems::Stem::Bass)}
}};

constexpr std::array<ActivePart, 3> kFxParts {{
    {"fx_part_vocal", 0x1b, stemBit(brockdj::stems::Stem::Vocals)},
    {"fx_part_drums", 0x1c, stemBit(brockdj::stems::Stem::Drums)},
    {"fx_part_inst", 0x1d, stemBit(brockdj::stems::Stem::Melody) | stemBit(brockdj::stems::Stem::Bass)}
}};

constexpr int beatFxDeckNumber(MidiBeatFxTarget target) noexcept
{
    switch (target) {
    case MidiBeatFxTarget::DeckA: return 1;
    case MidiBeatFxTarget::DeckB: return 2;
    case MidiBeatFxTarget::DeckC: return 3;
    case MidiBeatFxTarget::DeckD: return 4;
    default: return 0;
    }
}

// Order of the BEAT FX selector on the hardware panel, top to bottom. The two
// tables are indexed together, and the names must match exactly what
// FxManager::effectTypeFromString() understands.
constexpr std::array<EffectType, 14> kBeatFxTypes {{
    EffectType::LowCutEcho, EffectType::Echo,      EffectType::MtDelay,
    EffectType::Spiral,     EffectType::Reverb,    EffectType::Trans,
    EffectType::EnigmaJet,  EffectType::Flanger,   EffectType::Phaser,
    EffectType::Stretch,    EffectType::SlipRoll,  EffectType::Roll,
    EffectType::MobiusSaw,  EffectType::MobiusTri
}};

const std::array<QString, 14>& beatFxNames()
{
    static const std::array<QString, 14> names = {
        QStringLiteral("Low Cut Echo"), QStringLiteral("Echo"),
        QStringLiteral("MT Delay"),     QStringLiteral("Spiral"),
        QStringLiteral("Reverb"),       QStringLiteral("Trans"),
        QStringLiteral("Enigma Jet"),   QStringLiteral("Flanger"),
        QStringLiteral("Phaser"),       QStringLiteral("Stretch"),
        QStringLiteral("Slip Roll"),    QStringLiteral("Roll"),
        QStringLiteral("Mobius Saw"),   QStringLiteral("Mobius Tri")
    };
    return names;
}

constexpr size_t beatFxIndex(int position) noexcept
{
    return static_cast<size_t>(std::clamp(position, 1, 14) - 1);
}

constexpr EffectType beatFxTypeForPosition(int position) noexcept
{
    return kBeatFxTypes[beatFxIndex(position)];
}

QString beatFxNameForPosition(int position)
{
    return beatFxNames()[beatFxIndex(position)];
}

int beatFxPositionForName(const QString& name)
{
    if (name == QLatin1String("Multi-Tap Delay")) return 3;
    if (name == QLatin1String("Tremolo")) return 6;
    const auto& names = beatFxNames();
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : static_cast<int>(std::distance(names.begin(), it)) + 1;
}

QString hexByte(int value)
{
    return QStringLiteral("%1").arg(value & 0xff, 2, 16, QLatin1Char('0')).toUpper();
}

// Splits "deck<A|B|C|D><stem><n>" style parameter ids. Returns false unless the
// deck prefix matches and the trailing number is a valid 1-based pad index.
bool splitDeckIndexParam(const QString& paramId, const QString& stem,
                         QChar& deck, QString& suffix)
{
    for (const QChar candidate : { QLatin1Char('A'), QLatin1Char('B'),
                                   QLatin1Char('C'), QLatin1Char('D') }) {
        const QString prefix = QStringLiteral("deck%1_").arg(candidate) + stem;
        if (paramId.startsWith(prefix)) {
            deck = candidate;
            suffix = paramId.mid(prefix.size());
            return true;
        }
    }
    return false;
}

bool parsePadIndexParam(const QString& paramId, const QString& stem,
                        QChar& deck, int& index, bool* clear)
{
    QString suffix;
    if (!splitDeckIndexParam(paramId, stem, deck, suffix))
        return false;

    if (clear) {
        *clear = suffix.endsWith(QStringLiteral("_clear"));
        if (*clear)
            suffix.chop(QStringLiteral("_clear").size());
    }

    bool ok = false;
    index = suffix.toInt(&ok) - 1;
    return ok && index >= 0 && index < 8;
}

bool parsePerformancePadParam(const QString& paramId, QChar& deck, int& index, bool& clear)
{
    return parsePadIndexParam(paramId, QStringLiteral("pad"), deck, index, &clear);
}

bool parseHotCueParam(const QString& paramId, QChar& deck, int& index, bool& clear)
{
    return parsePadIndexParam(paramId, QStringLiteral("hotcue"), deck, index, &clear);
}

bool parseDirectPadParam(const QString& paramId, const QString& stem, QChar& deck, int& index)
{
    return parsePadIndexParam(paramId, stem, deck, index, nullptr);
}

bool parseKeyShiftPadParam(const QString& paramId, QChar& deck, int& index, bool& shifted)
{
    QString suffix;
    if (!splitDeckIndexParam(paramId, QStringLiteral("keyshift_pad"), deck, suffix))
        return false;

    shifted = suffix.endsWith(QStringLiteral("_shift"));
    if (shifted)
        suffix.chop(QStringLiteral("_shift").size());
    if (suffix.endsWith(QStringLiteral("_page2")))
        suffix.chop(QStringLiteral("_page2").size());

    bool ok = false;
    index = suffix.toInt(&ok) - 1;
    return ok && index >= 0 && index < 8;
}

// Key Shift's three range pages, one fixed absolute semitone offset per pad.
// A pad press sets an absolute offset (never adds to the current one); the
// pad reading 0 is the "root" pad for that range and moves with it.
static constexpr int kFlx10KeyShiftTable[3][8] = {
    { -3, -2, -1,  0, -7, -6, -5, -4 }, // Down
    {  0,  1,  2,  3, -4, -3, -2, -1 }, // Middle
    {  4,  5,  6,  7,  0,  1,  2,  3 }, // Up
};

// CDJ-3000 BEAT LOOP / SLIP LOOP pad lengths, in beats.
static constexpr double kBeatLoopPadBeats[8] = { 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
static constexpr double kSlipLoopPadBeats[8] = { 1.0 / 32.0, 1.0 / 16.0, 0.125, 0.25,
                                                 0.5, 1.0, 2.0, 4.0 };
static constexpr int kBeatJumpPads[8] = { -16, -8, -4, -2, 2, 4, 8, 16 };
static constexpr int kPadFxColors[8] = { 0x11, 0x11, 0x15, 0x15, 0x25, 0x25, 0x29, 0x29 };
static constexpr int kBeatJumpColors[8] = { 0x01, 0x01, 0x11, 0x11, 0x15, 0x15, 0x1D, 0x1D };

bool parsePadModeParam(const QString& paramId, QChar& deck, MidiPadMode& mode)
{
    QString suffix;
    if (!splitDeckIndexParam(paramId, QStringLiteral("pad_mode_"), deck, suffix))
        return false;

    if (suffix == QStringLiteral("hotcue"))   { mode = MidiPadMode::HotCue;   return true; }
    if (suffix == QStringLiteral("padfx"))    { mode = MidiPadMode::PadFx;    return true; }
    if (suffix == QStringLiteral("beatjump")) { mode = MidiPadMode::BeatJump; return true; }
    if (suffix == QStringLiteral("sampler"))  { mode = MidiPadMode::Sampler;  return true; }
    if (suffix == QStringLiteral("keyshift")) { mode = MidiPadMode::KeyShift; return true; }
    return false;
}

bool parseDeckButtonParam(const QString& paramId, const QString& suffix, QChar& deck)
{
    for (const QChar candidate : { QLatin1Char('A'), QLatin1Char('B'),
                                   QLatin1Char('C'), QLatin1Char('D') }) {
        if (paramId == QStringLiteral("deck%1_").arg(candidate) + suffix) {
            deck = candidate;
            return true;
        }
    }
    return false;
}

bool parseDeckFxSlotParam(const QString& paramId, QChar& deck, int& slot)
{
    QString suffix;
    if (!splitDeckIndexParam(paramId, QStringLiteral("fx_slot"), deck, suffix))
        return false;

    bool ok = false;
    slot = suffix.toInt(&ok);
    return ok && slot >= 1 && slot <= 3;
}

bool parseBeatFxSelectParam(const QString& paramId, int& position)
{
    static const QString prefix = QStringLiteral("beat_fx_select_");
    if (!paramId.startsWith(prefix))
        return false;

    bool ok = false;
    position = paramId.mid(prefix.size()).toInt(&ok);
    return ok && position >= 1 && position <= 14;
}


const char* jogEventName(flx10::JogEventType type) noexcept
{
    switch (type) {
    case flx10::JogEventType::TouchDown: return "touch-down";
    case flx10::JogEventType::TouchUp: return "touch-up";
    case flx10::JogEventType::Platter: return "platter-0x22";
    case flx10::JogEventType::Rim: return "rim-0x21";
    case flx10::JogEventType::Generic: return "generic";
    }
    return "unknown";
}

const char* jogPhaseName(flx10::JogPhase phase) noexcept
{
    switch (phase) {
    case flx10::JogPhase::Idle: return "idle";
    case flx10::JogPhase::TouchTracking: return "touch-tracking";
    case flx10::JogPhase::ReleaseOwned: return "release-owned";
    case flx10::JogPhase::TailSuppression: return "tail-suppression";
    }
    return "unknown";
}

const char* jogActionName(flx10::JogRouteAction action) noexcept
{
    switch (action) {
    case flx10::JogRouteAction::Ignore: return "ignore";
    case flx10::JogRouteAction::BeginScratch: return "begin-scratch";
    case flx10::JogRouteAction::RequestRelease: return "request-release";
    case flx10::JogRouteAction::ScratchDelta: return "scratch-delta";
    case flx10::JogRouteAction::ReleaseDelta: return "release-delta";
    case flx10::JogRouteAction::Nudge: return "nudge";
    }
    return "unknown";
}

struct CuePadInfo {
    bool set = false;
    double positionSeconds = 0.0;
    QString color;
};

CuePadInfo cuePadInfo(DjEngine* engine, int padIndex)
{
    CuePadInfo info;
    if (!engine || padIndex < 0 || padIndex >= 8)
        return info;

    const QVariantList savedLoops = engine->savedLoops();
    if (padIndex < savedLoops.size()) {
        const QVariantMap loop = savedLoops.at(padIndex).toMap();
        if (loop.value(QStringLiteral("set")).toBool()) {
            info.set = true;
            info.positionSeconds = loop.value(QStringLiteral("inSec")).toDouble();
            info.color = loop.value(QStringLiteral("color")).toString();
            return info;
        }
    }

    const QVariantList hotCues = engine->hotCues();
    if (padIndex < hotCues.size()) {
        const QVariantMap cue = hotCues.at(padIndex).toMap();
        if (cue.value(QStringLiteral("set")).toBool()) {
            info.set = true;
            info.positionSeconds = cue.value(QStringLiteral("positionSec")).toDouble();
            info.color = cue.value(QStringLiteral("color")).toString();
        }
    }
    return info;
}

bool parsePerformanceDeckId(const QString& deckId, QChar& deck)
{
    if (deckId.compare(QStringLiteral("deckA"), Qt::CaseInsensitive) == 0
        || deckId.compare(QStringLiteral("A"), Qt::CaseInsensitive) == 0) {
        deck = QLatin1Char('A');
        return true;
    }
    if (deckId.compare(QStringLiteral("deckB"), Qt::CaseInsensitive) == 0
        || deckId.compare(QStringLiteral("B"), Qt::CaseInsensitive) == 0) {
        deck = QLatin1Char('B');
        return true;
    }
    return false;
}

QString performanceDeckId(QChar deck)
{
    return deck == QLatin1Char('B') ? QStringLiteral("deckB") : QStringLiteral("deckA");
}

void cycleFlx10TempoRange(DjEngine* engine)
{
    if (!engine)
        return;

    constexpr std::array<double, 4> ranges { 6.0, 10.0, 16.0, 20.0 };
    const double current = engine->tempoRangePercent();
    const auto nearest = std::min_element(ranges.begin(), ranges.end(), [current](double lhs, double rhs)
    {
        return std::abs(lhs - current) < std::abs(rhs - current);
    });
    const auto next = std::next(nearest) == ranges.end() ? ranges.begin() : std::next(nearest);
    engine->setTempoRangePercent(*next);
}

} // namespace

void MidiControllerManager::sendFlx10HotcuePaletteTest()
{
    bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen)
        outputOpen = autoOpenFlx10MidiOutputIfNeeded();

    if (!outputOpen)
        return;

    m_midiFeedback.sendPaletteTest();
}

void MidiControllerManager::testFlx10LedOutput()
{
    bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen)
        outputOpen = autoOpenFlx10MidiOutputIfNeeded();

    if (!outputOpen) {
        m_beatFxDisplay.stop();
        qWarning() << "[MIDI OUT] FLX10 raw LED test requested but no MIDI output is open";
        return;
    }

    m_midiFeedback.testRawLedOutput();
}
bool MidiControllerManager::shouldUseFlx10Feedback() const
{
    if (m_hardwareAccess == HardwareAccess::Disabled)
        return false;

    if (isSelectedFlx10Controller()
        || flx10::isBuiltInMapping(getSelectedMapping())) {
        return true;
    }

    const QString selectedOutput = SettingsManager::getInstance().getMidiOutputIdentifier();
    const juce::String selectedId = juce::String::fromUTF8(selectedOutput.toUtf8().constData());
    const int index = indexOfIdentifier(m_availableOutputDeviceIdentifiers, selectedId);
    if (index >= 0 && index < m_availableOutputDeviceNames.size())
        return flx10::looksLikeControllerName(m_availableOutputDeviceNames.at(index));

    return flx10::looksLikeControllerName(selectedOutput);
}

void MidiControllerManager::startFlx10OutputSession()
{
    const bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen) {
        m_midiFeedback.setEnabled(false);
        return;
    }

    if (!shouldUseFlx10Feedback()) {
        m_beatFxDisplay.stop();
        if (m_midiFeedback.isEnabled())
            m_midiFeedback.clearAll();
        m_midiFeedback.setEnabled(false);
        return;
    }

    m_midiFeedback.setEnabled(true);
    if (flx10::looksLikeControllerName(m_selectedMidiOutputName) && !m_beatFxDisplay.running()) {
        m_beatFxDisplay.start();
        m_beatFxDisplayDirty = true;
    }
    refreshFxLeds();
    if (!m_flx10RawLedTestRun && qEnvironmentVariableIntValue("BROCKDJ_FLX10_LED_TEST") != 0) {
        m_flx10RawLedTestRun = true;
        m_midiFeedback.testRawLedOutput();
    }
}

void MidiControllerManager::stopFlx10OutputSession()
{
    m_beatFxDisplay.stop();
    m_outputEchoGuard.clear();
    const bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (outputOpen && m_midiFeedback.isEnabled())
        m_midiFeedback.clearAll();
    m_midiFeedback.setEnabled(false);
}
void MidiControllerManager::onParameterChanged(const QString& id, float value)
{
    if (m_shutdownComplete.load(std::memory_order_acquire))
        return;

    const bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen)
        return;

    // Jog and button actions are input-only here. Echoing them as
    // LED feedback can come back through ALSA/PipeWire as a fresh input event
    // and toggle Play/Cue twice.
    const MidiInteractionType interactionType = midi::defaultInteractionTypeForParam(id);
    if (midi::isRelativeInteraction(interactionType)
        || midi::isButtonInteraction(interactionType)
        || interactionType == MidiInteractionType::Fader
        || (shouldUseFlx10Feedback()
            && interactionType == MidiInteractionType::EncoderAbsolute))
        return;

    const auto it = m_paramToMidi.find(id);
    if (it == m_paramToMidi.end())
        return;

    const int msgId = it->second;
    juce::MidiMessage msg;

    // Decode channel and sub-id from channel-aware format (≥10000) or legacy format
    int channel = 1; // 1-based for JUCE
    int subId   = msgId;
    if (msgId >= 10000) {
        const int remainder = msgId - 10000;
        channel = (remainder / 2000) + 1; // convert 0-based channel to 1-based
        subId   = remainder % 2000;
    }

    if (subId == 1500) {
        const int pitch = std::max(0, std::min(16383, static_cast<int>(value * 16383.0f)));
        msg = juce::MidiMessage::pitchWheel(channel, pitch);
    } else if (subId >= 1000 && subId < 1500) {
        msg = juce::MidiMessage::controllerEvent(channel, subId - 1000,
                                                  midi::clampMidi7bit(static_cast<int>(value * 127.0f)));
    } else {
        if (value > 0.0f)
            msg = juce::MidiMessage::noteOn(channel, midi::clampMidi7bit(subId), value);
        else
            msg = juce::MidiMessage::noteOff(channel, midi::clampMidi7bit(subId), 0.0f);
    }

    sendMidiMessageWithDebug(msg, QStringLiteral("mapped-feedback"));
}

int MidiControllerManager::hotCueStatusForDeck(int deck) const
{
    switch (std::clamp(deck, 1, 4)) {
    case 1: return 0x97;
    case 2: return 0x99;
    case 3: return 0x9B;
    case 4: return 0x9D;
    default: return 0x97;
    }
}

int MidiControllerManager::hotCueStatusForDeck(QChar deck) const
{
    return hotCueStatusForDeck(std::clamp(deck.toUpper().toLatin1() - 'A' + 1, 1, 4));
}

bool MidiControllerManager::sendMidiShort(int statusNo, int controlNo, int value, const QString& messageType)
{
    const int status = statusNo & 0xff;
    const int control = midi::clampMidi7bit(controlNo);
    const int dataValue = midi::clampMidi7bit(value);
    const bool cacheable = messageType != QStringLiteral("raw-test")
        && messageType != QStringLiteral("pad-palette-test");
    const int cacheKey = (status << 8) | control;
    if (cacheable) {
        const auto it = m_lastMidiShortValues.find(cacheKey);
        if (it != m_lastMidiShortValues.end() && it->second == dataValue)
            return true;
    }

    const unsigned char bytes[3] = {
        static_cast<unsigned char>(status),
        static_cast<unsigned char>(control),
        static_cast<unsigned char>(dataValue)
    };
    const juce::MidiMessage msg(bytes, 3);
    const bool success = sendMidiMessageWithDebug(msg, messageType);
    if (success && cacheable)
        m_lastMidiShortValues[cacheKey] = dataValue;
    return success;
}

bool MidiControllerManager::hasFlx10SessionMidiOutput() const
{
    const auto key = flx10::matchKey(m_selectedMidiOutputName);
    return m_midiOutput && flx10::looksLikeControllerName(m_selectedMidiOutputName)
        && !key.contains(QStringLiteral("midi2")) && !key.contains(QStringLiteral("port2"));
}

bool MidiControllerManager::sendFlx10SessionMidi(const QByteArray& bytes)
{
    return hasFlx10SessionMidiOutput() && !bytes.isEmpty()
        && sendMidiMessageWithDebug(juce::MidiMessage(bytes.constData(), static_cast<int>(bytes.size())),
                                    QStringLiteral("flx10-display"));
}

bool MidiControllerManager::sendMidiMessageWithDebug(const juce::MidiMessage& message, const QString& messageType)
{
    const bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen)
        return false;

    const auto* raw = message.getRawData();
    const int size = message.getRawDataSize();
    const int status = size > 0 ? static_cast<unsigned char>(raw[0]) : 0;
    const int data1 = size > 1 ? static_cast<unsigned char>(raw[1]) : 0;
    const int data2 = size > 2 ? static_cast<unsigned char>(raw[2]) : 0;
    const int channel = (status & 0x0f) + 1;

    // Latched FX OFF values are actionable just like ON values.
    const auto recordNoteFeedback = [&] {
        if (size == 3 && (status & 0xf0) == 0x90)
            m_outputEchoGuard.noteSent(10000 + (status & 0x0f) * 2000 + data1, data2,
                                       juce::Time::getMillisecondCounterHiRes() * 0.001,
                                       (status == 0x94 && data1 == 0x46 && m_beatFxDisplay.running())
                                           || (status == 0x96 && data1 >= 0x1b && data1 <= 0x1d));
        if (m_flx10BeatFxTrace && status == 0x96 && data1 >= 0x1b && data1 <= 0x1d)
            traceFlx10BeatFx(QStringLiteral("FX PART OUT"), QByteArray(reinterpret_cast<const char*>(raw), size));
    };

    QString type = messageType;
    if (type.isEmpty()) {
        const int high = status & 0xf0;
        if (high == 0x80 || high == 0x90)
            type = QStringLiteral("note");
        else if (high == 0xB0)
            type = QStringLiteral("cc");
        else if (high == 0xE0)
            type = QStringLiteral("pitch");
        else if (status == 0xF0)
            type = QStringLiteral("sysex");
        else
            type = QStringLiteral("raw");
    }

    const QString rawBytes = size == 3
        ? QStringLiteral("%1 %2 %3").arg(hexByte(status), hexByte(data1), hexByte(data2))
        : QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(raw), size).toHex(' ')).toUpper();
    // Controller feedback can produce thousands of successful packets per
    // second. Keep failures visible and make success traces explicitly opt-in.
    const bool logSuccess = m_midiTraceEnabled
        || qEnvironmentVariableIntValue("BROCKDJ_MIDI_OUT_LOG") > 0;

    try {
#if defined(Q_OS_LINUX)
        if (m_alsaMidiOutput && m_alsaMidiOutput->isOpen()) {
            QString errorMessage;
            const bool success = size == 3
                ? m_alsaMidiOutput->sendShort(static_cast<uint8_t>(status), static_cast<uint8_t>(data1),
                                              static_cast<uint8_t>(data2), &errorMessage)
                : m_alsaMidiOutput->sendMessage(QByteArray(reinterpret_cast<const char*>(raw), size),
                                                &errorMessage);

            const QString logLine = QString("[MIDI OUT] port=\"%1\" index=%2 type=%3 channel=%4 SEND RAW: %5 result=%6%7")
                .arg(m_selectedMidiOutputName.isEmpty() ? QStringLiteral("<unknown>") : m_selectedMidiOutputName)
                .arg(m_selectedMidiOutputIndex)
                .arg(type)
                .arg(channel)
                .arg(rawBytes)
                .arg(success ? QStringLiteral("success") : QStringLiteral("error"))
                .arg(success ? QString() : QStringLiteral(" error=\"%1\"").arg(errorMessage));
            if (success) {
                recordNoteFeedback();
                if (logSuccess)
                    qInfo().noquote() << logLine;
            } else {
                qWarning().noquote() << logLine;
            }
            return success;
        }
#endif

        m_midiOutput->sendMessageNow(message);
        recordNoteFeedback();
        if (logSuccess) {
            qInfo().noquote()
                << QString("[MIDI OUT] port=\"%1\" index=%2 type=%3 channel=%4 SEND RAW: %5 result=success")
                       .arg(m_selectedMidiOutputName.isEmpty() ? QStringLiteral("<unknown>") : m_selectedMidiOutputName)
                       .arg(m_selectedMidiOutputIndex)
                       .arg(type)
                       .arg(channel)
                       .arg(rawBytes);
        }
        return true;
    } catch (const std::exception& e) {
        qWarning().noquote()
            << QString("[MIDI OUT] port=\"%1\" index=%2 type=%3 channel=%4 SEND RAW: %5 result=error error=\"%6\"")
                   .arg(m_selectedMidiOutputName.isEmpty() ? QStringLiteral("<unknown>") : m_selectedMidiOutputName)
                   .arg(m_selectedMidiOutputIndex)
                   .arg(type)
                   .arg(channel)
                   .arg(rawBytes)
                   .arg(QString::fromUtf8(e.what()));
    } catch (...) {
        qWarning().noquote()
            << QString("[MIDI OUT] port=\"%1\" index=%2 type=%3 channel=%4 SEND RAW: %5 result=error error=\"unknown\"")
                   .arg(m_selectedMidiOutputName.isEmpty() ? QStringLiteral("<unknown>") : m_selectedMidiOutputName)
                   .arg(m_selectedMidiOutputIndex)
                   .arg(type)
                   .arg(channel)
                   .arg(rawBytes);
    }

    return false;
}

void MidiControllerManager::sendMidiNoteLed(int statusNo, int noteNo, int value)
{
    sendMidiShort(statusNo, noteNo, value, QStringLiteral("note-led"));
}

void MidiControllerManager::sendMappedNoteLed(const QString& paramId, bool on, int onValue)
{
    const bool outputOpen =
        (m_midiOutput != nullptr)
#if defined(Q_OS_LINUX)
        || (m_alsaMidiOutput && m_alsaMidiOutput->isOpen())
#endif
        ;

    if (!outputOpen)
        return;

    const auto it = m_paramToMidi.find(paramId);
    if (it == m_paramToMidi.end())
        return;

    int channel = 1;
    int subId = it->second;
    if (subId >= 10000) {
        const int remainder = subId - 10000;
        channel = (remainder / 2000) + 1;
        subId = remainder % 2000;
    }

    if (subId >= 1000)
        return;

    sendMidiShort(0x90 + (channel - 1), subId, on ? onValue : 0);
}

int MidiControllerManager::hotCueLedValueForColor(const QString& color) const
{
    struct NamedPaletteValue { const char* name; int value; double hue; };
    static constexpr NamedPaletteValue kFlx10PadPalette[] = {
        { "red", 0x29, 0.0 },
        { "orange", 0x25, 30.0 },
        { "yellow", 0x1D, 55.0 },
        { "green", 0x15, 120.0 },
        { "cyan", 0x11, 180.0 },
        { "blue", 0x01, 235.0 },
        { "purple", 0x3D, 280.0 },
        { "pink", 0x35, 325.0 },
    };

    QString hex = color.trimmed();
    if (hex.startsWith(QLatin1Char('#')))
        hex.remove(0, 1);

    if (hex.size() == 3) {
        QString expanded;
        expanded.reserve(6);
        for (const QChar c : hex) {
            expanded.append(c);
            expanded.append(c);
        }
        hex = expanded;
    }

    bool ok = false;
    const int rgb = hex.toInt(&ok, 16);
    if (!ok || hex.size() != 6)
        return kFlx10PadPalette[0].value;

    const double r = static_cast<double>((rgb >> 16) & 0xff) / 255.0;
    const double g = static_cast<double>((rgb >> 8) & 0xff) / 255.0;
    const double b = static_cast<double>(rgb & 0xff) / 255.0;
    const double maxC = std::max({ r, g, b });
    const double minC = std::min({ r, g, b });
    const double delta = maxC - minC;
    if (maxC <= 0.0 || delta <= 0.0001)
        return 0x7F;

    const double saturation = delta / maxC;
    if (saturation < 0.18)
        return 0x7F;

    double hue = 0.0;
    if (maxC == r)
        hue = 60.0 * std::fmod(((g - b) / delta), 6.0);
    else if (maxC == g)
        hue = 60.0 * (((b - r) / delta) + 2.0);
    else
        hue = 60.0 * (((r - g) / delta) + 4.0);
    if (hue < 0.0)
        hue += 360.0;

    int bestValue = kFlx10PadPalette[0].value;
    double bestDistance = 361.0;
    for (const auto& entry : kFlx10PadPalette) {
        double distance = std::abs(hue - entry.hue);
        distance = std::min(distance, 360.0 - distance);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestValue = entry.value;
        }
    }
    return bestValue;
}

void MidiControllerManager::refreshTransportAndLoopLeds(QChar deck, DjEngine* engine)
{
    if (!engine)
        return;

    if (shouldUseFlx10Feedback()) {
        const int deckNumber = std::clamp(deck.toLatin1() - 'A' + 1, 1, 4);
        m_midiFeedback.refreshDeckLeds(deckNumber);
        return;
    }

    const QString prefix = QStringLiteral("deck%1_").arg(deck.toUpper());

    sendMappedNoteLed(prefix + QStringLiteral("play"), engine->isPlaying());
    sendMappedNoteLed(prefix + QStringLiteral("cue"),
                      engine->mainCueSec() >= -DjEngine::PRE_ROLL_SECONDS);
    sendMappedNoteLed(prefix + QStringLiteral("headphone_cue"), engine->cueEnabled());
    const bool loopOutSet = engine->loopOutPosition() > engine->loopInPosition() + 0.001;
    sendMappedNoteLed(prefix + QStringLiteral("loop_in"), engine->loopInSet());
    sendMappedNoteLed(prefix + QStringLiteral("loop_out"), loopOutSet);
    sendMappedNoteLed(prefix + QStringLiteral("loop_4beat"), engine->loopActive());
    sendMappedNoteLed(prefix + QStringLiteral("loop_reloop"), engine->loopActive());
    sendMappedNoteLed(prefix + QStringLiteral("beat_sync"),
                      engine->syncEnabled() || engine->isSyncMaster());
    sendMappedNoteLed(prefix + QStringLiteral("key_sync"), engine->keylock());
    sendMappedNoteLed(prefix + QStringLiteral("keylock"), engine->keylock());
    sendMappedNoteLed(prefix + QStringLiteral("quantize"), engine->quantizeEnabled());
    sendMappedNoteLed(prefix + QStringLiteral("slip"), engine->slipActive());
    sendMappedNoteLed(prefix + QStringLiteral("slip_reverse"),
                      engine->slipReverseActive() || engine->isReverse());
    sendMappedNoteLed(prefix + QStringLiteral("tempo_reset"),
                      flx10::tempoNearZero(engine->getTempoPercent()));
}

void MidiControllerManager::refreshPadModeLeds(QChar deck)
{
    const QString prefix = QStringLiteral("deck%1_pad_mode_").arg(deck.toUpper());
    const MidiPadMode mode = padModeForDeck(deck);
    sendMappedNoteLed(prefix + QStringLiteral("hotcue"), mode == MidiPadMode::HotCue);
    sendMappedNoteLed(prefix + QStringLiteral("padfx"), mode == MidiPadMode::PadFx);
    sendMappedNoteLed(prefix + QStringLiteral("beatjump"), mode == MidiPadMode::BeatJump);
    // 0x22 and 0x6f are independent FLX10 mode commands even though they share
    // one physical button. Sending 0x22 here would put the controller back into
    // its normal Sampler bank, so only the dedicated 0x6f Key Shift command may
    // be active in the shifted mode.
    sendMappedNoteLed(prefix + QStringLiteral("sampler"), mode == MidiPadMode::Sampler);
    sendMappedNoteLed(prefix + QStringLiteral("keyshift"),
                      mode == MidiPadMode::KeyShift && m_keyShiftModeBlinkOn);
}

void MidiControllerManager::updateKeyShiftModeBlink(double monotonicSeconds)
{
    const bool anyKeyShift = padModeForDeck(QLatin1Char('A')) == MidiPadMode::KeyShift
        || padModeForDeck(QLatin1Char('B')) == MidiPadMode::KeyShift
        || padModeForDeck(QLatin1Char('C')) == MidiPadMode::KeyShift
        || padModeForDeck(QLatin1Char('D')) == MidiPadMode::KeyShift;
    if (!anyKeyShift) {
        m_keyShiftModeBlinkOn = true;
        m_nextKeyShiftModeBlinkSeconds = 0.0;
        return;
    }

    if (m_nextKeyShiftModeBlinkSeconds <= 0.0) {
        m_nextKeyShiftModeBlinkSeconds = monotonicSeconds + 0.4;
        return;
    }
    if (monotonicSeconds < m_nextKeyShiftModeBlinkSeconds)
        return;

    m_keyShiftModeBlinkOn = !m_keyShiftModeBlinkOn;
    m_nextKeyShiftModeBlinkSeconds = monotonicSeconds + 0.4;
    for (const QChar deck : { QLatin1Char('A'), QLatin1Char('B'),
                              QLatin1Char('C'), QLatin1Char('D') }) {
        if (padModeForDeck(deck) == MidiPadMode::KeyShift)
            refreshPadModeLeds(deck);
    }
}

void MidiControllerManager::refreshHotCueLeds(QChar deck, DjEngine* engine)
{
    if (!engine)
        return;

    if (shouldUseFlx10Feedback()) {
        m_midiFeedback.refreshHotcuePads(
            std::clamp(deck.toUpper().toLatin1() - 'A' + 1, 1, 4));
        return;
    }

    const QVariantList hotCues = engine->hotCues();
    const QVariantList savedLoops = engine->savedLoops();
    const int status = hotCueStatusForDeck(deck);
    for (int i = 0; i < 8; ++i) {
        bool isSet = false;
        QString color;
        if (i < savedLoops.size()) {
            const QVariantMap loopCue = savedLoops.at(i).toMap();
            if (loopCue.value(QStringLiteral("set")).toBool()) {
                isSet = true;
                color = loopCue.value(QStringLiteral("color")).toString();
            }
        }
        if (!isSet && i < hotCues.size()) {
            const QVariantMap cue = hotCues.at(i).toMap();
            isSet = cue.value(QStringLiteral("set")).toBool();
            color = cue.value(QStringLiteral("color")).toString();
        }
        sendMidiNoteLed(status, i, isSet ? hotCueLedValueForColor(color) : 0);
    }
}

void MidiControllerManager::refreshPerformancePadLeds(QChar deck, DjEngine* engine)
{
    const int status = hotCueStatusForDeck(deck);
    if (padModeForDeck(deck) == MidiPadMode::Stems) {
        const auto gains = engine ? engine->stemGains() : QVariantList {};
        const auto effects = engine ? engine->stemEffects() : QVariantList {};
        for (int i = 0; i < 8; ++i) {
            const int value = i < 4
                ? (i < gains.size() && gains[i].toDouble() > 0.5 ? 0x01 : 0)
                : (effects.value(i - 4).toBool() ? 0x27 : 0x25);
            for (const int bank : { 0x00, 0x10, 0x20, 0x30, 0x70, 0x78 }) {
                sendMidiNoteLed(status, bank + i, value);
                sendMidiNoteLed(status + 1, bank + i, value);
            }
        }
        return;
    }

    refreshHotCueLeds(deck, engine);

    for (int i = 0; i < 8; ++i) {
        sendMidiNoteLed(status, 0x10 + i, kPadFxColors[i]);
        sendMidiNoteLed(status, 0x20 + i, kBeatJumpColors[i]);

        // Key Shift has dedicated PAGE1/PAGE2 pad-note banks (0x70..0x7F),
        // separate from Sampler's 0x30 bank. Keep both hardware pages in sync
        // and highlight the pad matching the engine's currently selected
        // absolute offset. The root pad is not special once another pitch has
        // been selected.
        const bool keyShift = padModeForDeck(deck) == MidiPadMode::KeyShift;
        const int range = static_cast<int>(keyShiftRangeForDeck(deck));
        const bool selected = keyShift && engine
            && std::abs(engine->keySemitoneOffset()
                        - static_cast<double>(kFlx10KeyShiftTable[range][i])) < 0.01;
        const int keyShiftLed = selected ? 0x7F : 0;
        sendMidiNoteLed(status, 0x70 + i, keyShiftLed);
        sendMidiNoteLed(status, 0x78 + i, keyShiftLed);

        const auto entries = m_sampler ? m_sampler->slotList() : QVariantList{};
        const auto sample = i < entries.size() ? entries[i].toMap() : QVariantMap{};
        const QString state = sample.value("state").toString();
        sendMidiNoteLed(status, 0x30 + i, state == "PLAYING" ? 0x7F
            : state == "QUEUED" ? 0x11 : sample.value("loaded").toBool()
                ? hotCueLedValueForColor(sample.value("color").toString()) : 0);
    }
}

void MidiControllerManager::refreshDeckLeds(QChar deck, DjEngine* engine)
{
    if (engine)
        sendMappedNoteLed(QStringLiteral("deck%1_vinyl").arg(deck), engine->vinylJogEnabled());
    if (shouldUseFlx10Feedback()) {
        m_midiFeedback.refreshDeckLeds(
            std::clamp(deck.toUpper().toLatin1() - 'A' + 1, 1, 4));
        refreshPadModeLeds(deck);
        refreshPerformancePadLeds(deck, engine);
        return;
    }

    refreshTransportAndLoopLeds(deck, engine);
    refreshPadModeLeds(deck);
    refreshPerformancePadLeds(deck, engine);
}

void MidiControllerManager::refreshMixerLeds()
{
    // MASTER CUE is owned by the engine, not by the button. It can already be
    // engaged from the UI before the controller is connected, so the LED is
    // always driven from the engine's state rather than from a local latch.
    if (!m_deckA)
        return;
    sendMappedNoteLed(QStringLiteral("master_cue"), m_deckA->masterCueEnabled());
}

void MidiControllerManager::refreshAllDeckLeds()
{
    // Route every deck through the same wrapper so FLX10-specific pad-mode
    // and Key Shift banks are refreshed alongside the generic deck/hotcue
    // feedback. Calling MidiFeedbackController::refreshAll() alone would omit
    // those semantic mode LEDs.
    refreshDeckLeds(QLatin1Char('A'), m_deckA);
    refreshDeckLeds(QLatin1Char('B'), m_deckB);
    refreshDeckLeds(QLatin1Char('C'), m_deckC);
    refreshDeckLeds(QLatin1Char('D'), m_deckD);
    for (const char deck : {'A', 'B', 'C', 'D'})
        refreshFlx10StemLeds(QLatin1Char(deck), engineForDeck(QLatin1Char(deck)));
    refreshFxLeds();
    refreshMixerLeds();
}

void MidiControllerManager::refreshFlx10StemLeds(QChar deck, DjEngine* engine)
{
    if (!m_beatFxDisplay.running())
        return;
    const auto gains = engine && engine->hasTrack() ? engine->stemGains() : QVariantList {};
    for (const auto& part : kActiveParts) {
        bool audible = false;
        for (qsizetype stem = 0; stem < gains.size(); ++stem)
            audible |= (part.mask & (1u << stem)) && gains[stem].toDouble() > 0.5;
        sendMidiNoteLed(0x90 + deck.toLatin1() - 'A', part.note, audible ? 0x7f : 0);
    }
}

MidiPadMode MidiControllerManager::padModeForDeck(QChar deck) const
{
    switch (deck.toUpper().toLatin1()) {
    case 'A': return m_deckAPadMode;
    case 'B': return m_deckBPadMode;
    case 'C': return m_deckCPadMode;
    case 'D': return m_deckDPadMode;
    default: return MidiPadMode::HotCue;
    }
}

flx10_protocol::JogCues MidiControllerManager::flx10JogCues(int deck) const
{
    using namespace flx10_protocol;
    JogCues result;
    const auto* engine = deck >= 1 && deck <= 4 ? engineForDeck(QChar('A' + deck - 1)) : nullptr;
    if (!engine || !engine->hasTrack())
        return result;
    result.loaded = true;
    result.duration = engine->getDuration();
    const auto cues = engine->hotCues();
    for (int i = 0; i < static_cast<int>(result.cues.size()); ++i) {
        const auto cue = cues.value(i).toMap();
        if (cue.value(QStringLiteral("set")).toBool()) {
            const auto color = cueColorsForLed(hotCueLedValueForColor(cue.value(QStringLiteral("color")).toString()));
            result.cues[i] = {cue.value(QStringLiteral("positionSec")).toDouble(), color.cue, true};
        }
    }
    return result;
}

flx10_protocol::Xx39Overview MidiControllerManager::flx10PadOverview(int deck) const
{
    using namespace flx10_protocol;
    Xx39Overview result;
    if (deck < 1 || deck > 4)
        return result;
    const QChar letter('A' + deck - 1);
    const auto mode = padModeForDeck(letter);
    static constexpr std::array titles {
        "HOT CUE", "PAD FX", "BEAT JUMP", "SAMPLER", "KEY SHIFT", "BEAT LOOP", "SLIP LOOP", "STEMS"
    };
    result[0].text = QString::fromLatin1(titles[static_cast<std::size_t>(mode)]);
    const auto keyRange = static_cast<std::size_t>(keyShiftRangeForDeck(letter));
    if (mode == MidiPadMode::KeyShift)
        result[0].text += QStringLiteral(" %1").arg(keyRange + 1);
    if (mode == MidiPadMode::Sampler && m_sampler)
        result[0].text += QStringLiteral(" %1").arg(QChar('A' + m_sampler->bank()));
    const auto* engine = engineForDeck(letter);
    const auto cues = mode == MidiPadMode::HotCue && engine && engine->hasTrack()
        ? engine->hotCues() : QVariantList{};
    const auto samples = mode == MidiPadMode::Sampler && m_sampler
        ? m_sampler->slotList() : QVariantList{};
    static constexpr std::array padFxLabels {"ECHO", "FLANGE", "REVERB", "REPEAT",
        "ECHO OUT", "BACKSPIN", "BRAKE", "ROLLOUT"};
    static constexpr std::array stemLabels {"VOCALS", "MELODY", "BASS", "DRUMS",
        "VOCAL ECHO", "INST ECHO", "INST BRAKER", "DRUMS ECHO"};
    const auto beatsText = [](double beats) {
        return beats < 1.0 ? QStringLiteral("1/%1").arg(qRound(1.0 / beats))
                           : QString::number(static_cast<int>(beats));
    };
    for (int i = 0; i < 8; ++i) {
        auto& pad = result[i + 1];
        switch (mode) {
        case MidiPadMode::HotCue: {
            pad = {0x3f, {}, 0x02};
            const auto cue = cues.value(i).toMap();
            if (!cue.value(QStringLiteral("set")).toBool())
                break;
            pad.style = cueColorsForLed(hotCueLedValueForColor(cue.value(QStringLiteral("color")).toString())).pad;
            pad.text = cue.value(QStringLiteral("label")).toString();
            if (pad.text.isEmpty()) {
                const int sec = static_cast<int>(cue.value(QStringLiteral("positionSec")).toDouble());
                pad.text = QStringLiteral("%1:%2").arg(sec / 60, 2, 10, QLatin1Char('0'))
                                                  .arg(sec % 60, 2, 10, QLatin1Char('0'));
            }
            break;
        }
        case MidiPadMode::PadFx:
            pad = {cueColorsForLed(kPadFxColors[i]).pad, QString::fromLatin1(padFxLabels[i]), 0};
            break;
        case MidiPadMode::BeatJump:
            pad = {cueColorsForLed(kBeatJumpColors[i]).pad,
                   QStringLiteral("%1%2").arg(kBeatJumpPads[i] > 0 ? QStringLiteral("+") : QString())
                                          .arg(kBeatJumpPads[i]), 0};
            break;
        case MidiPadMode::Sampler: {
            const auto sample = samples.value(i).toMap();
            pad = sample.value(QStringLiteral("loaded")).toBool()
                ? Xx39Record{cueColorsForLed(hotCueLedValueForColor(sample.value(QStringLiteral("color")).toString())).pad,
                             sample.value(QStringLiteral("name")).toString(), 0}
                : Xx39Record{0x3f, {}, 0};
            break;
        }
        case MidiPadMode::KeyShift: {
            const int key = kFlx10KeyShiftTable[keyRange][i];
            pad = {0x01, key > 0 ? QStringLiteral("+%1").arg(key) : QString::number(key), 0};
            break;
        }
        case MidiPadMode::BeatLoop:
            pad = {0x0e, beatsText(kBeatLoopPadBeats[i]), 0};
            break;
        case MidiPadMode::SlipLoop:
            pad = {0x3a, beatsText(kSlipLoopPadBeats[i]), 0};
            break;
        case MidiPadMode::Stems:
            pad = {static_cast<uint8_t>(i < 4 ? 0x01 : 0x25), QString::fromLatin1(stemLabels[i]), 0};
            break;
        }
    }
    return result;
}

DjEngine* MidiControllerManager::engineForDeck(QChar deck) const noexcept
{
    switch (deck.toUpper().toLatin1()) {
    case 'A': return m_deckA;
    case 'B': return m_deckB;
    case 'C': return m_deckC;
    case 'D': return m_deckD;
    default: return nullptr;
    }
}

void MidiControllerManager::setPadModeForDeck(QChar deck, MidiPadMode mode)
{
    MidiPadMode* current = nullptr;
    switch (deck.toUpper().toLatin1()) {
    case 'A': current = &m_deckAPadMode; break;
    case 'B': current = &m_deckBPadMode; break;
    case 'C': current = &m_deckCPadMode; break;
    case 'D': current = &m_deckDPadMode; break;
    default: return;
    }
    const bool changed = *current != mode;
    // A held roll must never outlive its pad page, whichever path switched it.
    if (changed && *current == MidiPadMode::SlipLoop) {
        if (DjEngine* engine = engineForDeck(deck))
            engine->endSlipLoop();
        if (deck.toUpper() == QLatin1Char('A'))
            m_deckASlipLoopPad = -1;
        else if (deck.toUpper() == QLatin1Char('B'))
            m_deckBSlipLoopPad = -1;
    }
    *current = mode;
    m_midiFeedback.setHotcueFeedbackEnabled(
        std::clamp(deck.toUpper().toLatin1() - 'A' + 1, 1, 4), mode != MidiPadMode::Stems);
    if (changed && mode == MidiPadMode::KeyShift) {
        // Start each selection visibly lit; the control-clock callback takes
        // over the alternating phase after the first 400 ms.
        m_keyShiftModeBlinkOn = true;
        m_nextKeyShiftModeBlinkSeconds = 0.0;
    }
    if (changed && deck == QLatin1Char('A'))
        emit deckAPadModeChanged();
    else if (changed && deck == QLatin1Char('B'))
        emit deckBPadModeChanged();

    refreshPadModeLeds(deck);
    refreshPerformancePadLeds(deck, engineForDeck(deck));
}

Flx10KeyShiftRange MidiControllerManager::keyShiftRangeForDeck(QChar deck) const
{
    switch (deck.toUpper().toLatin1()) {
    case 'A': return m_deckAKeyShiftRange;
    case 'B': return m_deckBKeyShiftRange;
    case 'C': return m_deckCKeyShiftRange;
    case 'D': return m_deckDKeyShiftRange;
    default: return Flx10KeyShiftRange::Middle;
    }
}

void MidiControllerManager::setKeyShiftRangeForDeck(QChar deck, Flx10KeyShiftRange range)
{
    Flx10KeyShiftRange* current = nullptr;
    switch (deck.toUpper().toLatin1()) {
    case 'A': current = &m_deckAKeyShiftRange; break;
    case 'B': current = &m_deckBKeyShiftRange; break;
    case 'C': current = &m_deckCKeyShiftRange; break;
    case 'D': current = &m_deckDKeyShiftRange; break;
    default: return;
    }
    if (*current == range)
        return;
    *current = range;
    if (deck == QLatin1Char('A'))
        emit deckAKeyShiftRangeChanged();
    else if (deck == QLatin1Char('B'))
        emit deckBKeyShiftRangeChanged();
    refreshPerformancePadLeds(deck, engineForDeck(deck));
}

void MidiControllerManager::stepKeyShiftRange(QChar deck, int direction)
{
    const auto current = static_cast<int>(keyShiftRangeForDeck(deck));
    const auto next = static_cast<Flx10KeyShiftRange>(std::clamp(current + direction, 0, 2));
    if (next != keyShiftRangeForDeck(deck))
        setKeyShiftRangeForDeck(deck, next);
}

void MidiControllerManager::selectPerformancePadMode(const QString& deckId, int mode)
{
    if (mode < static_cast<int>(MidiPadMode::HotCue)
        || mode > static_cast<int>(MidiPadMode::Stems)) {
        return;
    }

    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck))
        return;

    DjEngine* const engine = deck == QLatin1Char('A') ? m_deckA : m_deckB;
    const MidiPadMode nextMode = static_cast<MidiPadMode>(mode);
    const MidiPadMode currentMode = padModeForDeck(deck);
    if (currentMode == nextMode)
        return;

    if (currentMode == MidiPadMode::PadFx)
        clearPadFxState(deck, engine);
    if (currentMode == MidiPadMode::HotCue || currentMode == MidiPadMode::Sampler)
        releaseHeldHotCue(deck, engine);

    setPadModeForDeck(deck, nextMode);
    emit performancePadStateChanged(performanceDeckId(deck));
}

void MidiControllerManager::stepPerformanceKeyShiftPage(const QString& deckId, int direction)
{
    QChar deck;
    if (parsePerformanceDeckId(deckId, deck) && padModeForDeck(deck) == MidiPadMode::KeyShift
        && (direction == -1 || direction == 1))
        stepKeyShiftRange(deck, direction);
}

void MidiControllerManager::setPerformancePadPressed(const QString& deckId,
                                                     int padIndex,
                                                     bool pressed)
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck) || padIndex < 0 || padIndex >= 8)
        return;

    DjEngine* const engine = deck == QLatin1Char('A') ? m_deckA : m_deckB;
    handlePerformancePad(deck, engine, padModeForDeck(deck), padIndex, pressed, false);
}

void MidiControllerManager::clearPerformancePad(const QString& deckId, int padIndex)
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck) || padIndex < 0 || padIndex >= 8)
        return;

    DjEngine* const engine = deck == QLatin1Char('A') ? m_deckA : m_deckB;
    handlePerformancePad(deck, engine, MidiPadMode::HotCue, padIndex, true, true);
}

bool MidiControllerManager::consumePerformancePadPlayLatch(const QString& deckId)
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck))
        return false;

    HotCueHoldState& hold = deck == QLatin1Char('A')
        ? m_deckAHotCueHold
        : m_deckBHotCueHold;
    if (hold.padIndex < 0 || !hold.returnOnRelease)
        return false;
    hold.returnOnRelease = false;
    return true;
}

int MidiControllerManager::performancePadFxMomentary(const QString& deckId) const
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck))
        return -1;
    return deck == QLatin1Char('A') ? m_deckAPadFxMomentary : m_deckBPadFxMomentary;
}

int MidiControllerManager::performanceSlipLoopPad(const QString& deckId) const
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck))
        return -1;
    return deck == QLatin1Char('A') ? m_deckASlipLoopPad : m_deckBSlipLoopPad;
}

int MidiControllerManager::performancePadFxToggle(const QString& deckId) const
{
    QChar deck;
    if (!parsePerformanceDeckId(deckId, deck))
        return -1;
    return deck == QLatin1Char('A') ? m_deckAPadFxToggle : m_deckBPadFxToggle;
}

void MidiControllerManager::connectFxManager(FxManager* fxManager)
{
    if (m_fxManager)
        QObject::disconnect(m_fxManager.data(), nullptr, this, nullptr);

    m_fxManager = fxManager;
    if (!m_fxManager)
        return;

    auto syncBeatFxState = [this]
    {
        if (!m_fxManager || m_applyingBeatFxState)
            return;
        const float currentWet = std::clamp(m_fxManager->wetDry1(), 0.0f, 1.0f);
        m_beatFxLevelDepth = currentWet;
        // The unit's own engage flag, never the mix amount. Inferring the
        // on-state from a non-zero amount meant that any path which legitimately
        // wrote zero — the knob at rest, a sweep through the bottom of the mix
        // range — switched the effect off behind the user's back.
        const bool active = m_fxManager->enabled1();
        if (m_beatFxActive != active) {
            m_beatFxActive = active;
            emit beatFxActiveChanged();
        }
        pushBeatFxTiming();
        refreshFxLeds();
    };

    QObject::connect(m_fxManager, &FxManager::wetDry1Changed, this, syncBeatFxState);
    QObject::connect(m_fxManager, &FxManager::enabled1Changed, this, syncBeatFxState);
    QObject::connect(m_fxManager, &FxManager::effectType1Changed, this, [this]
    {
        if (!m_fxManager)
            return;
        const int position = beatFxPositionForName(m_fxManager->effectType1());
        if (position > 0)
            m_beatFxPosition = position;
        if (!m_applyingBeatFxState) {
            pushBeatFxTiming();
            refreshFxLeds();
        }
    });
    auto syncBeatFxDeck = [this]
    {
        if (!m_fxManager || m_applyingBeatFxRouting)
            return;
        const std::array<bool, 4> assigned {
            m_fxManager->deck1A(), m_fxManager->deck1B(),
            m_fxManager->deck1C(), m_fxManager->deck1D()
        };
        const int assignedCount = static_cast<int>(std::count(assigned.begin(), assigned.end(), true));
        // Several per-deck instances are not a master-bus effect: adding a
        // master instance here would process the same audio a second time.
        if (m_fxManager->masterFxUnit() == 1) {
            m_beatFxTarget = MidiBeatFxTarget::Master;
        } else if (assignedCount > 0) {
            const auto selected = std::find(assigned.begin(), assigned.end(), true);
            m_beatFxTarget = static_cast<MidiBeatFxTarget>(
                std::distance(assigned.begin(), selected));
        } else if (m_beatFxTarget != MidiBeatFxTarget::Mic && m_beatFxTarget != MidiBeatFxTarget::Sampler) {
            m_beatFxTarget = MidiBeatFxTarget::Unassigned;
        }
        pushBeatFxTiming();
        refreshFxLeds();
    };
    QObject::connect(m_fxManager, &FxManager::masterFxUnitChanged, this, syncBeatFxDeck);
    QObject::connect(m_fxManager, &FxManager::deck1AChanged, this, syncBeatFxDeck);
    QObject::connect(m_fxManager, &FxManager::deck1BChanged, this, syncBeatFxDeck);
    QObject::connect(m_fxManager, &FxManager::deck1CChanged, this, syncBeatFxDeck);
    QObject::connect(m_fxManager, &FxManager::deck1DChanged, this, syncBeatFxDeck);
    QObject::connect(m_fxManager, &FxManager::soundColorModeChanged,
                     this, &MidiControllerManager::refreshFxLeds);
    QObject::connect(m_fxManager, &FxManager::soundColorStemMaskChanged,
                     this, &MidiControllerManager::refreshFxLeds);
    QObject::connect(m_fxManager, &FxManager::beatDiv1Changed,
                     this, &MidiControllerManager::pushBeatFxTiming);
    QObject::connect(m_fxManager, &FxManager::displayBpm1Changed,
                     this, &MidiControllerManager::pushBeatFxTiming);
    QObject::connect(m_fxManager, &FxManager::primaryParam1Changed,
                     this, &MidiControllerManager::pushBeatFxTiming);
    QObject::connect(m_fxManager, &FxManager::syncEnabled1Changed, this, [this] {
        m_beatFxDisplayDirty = true;
    });
    syncBeatFxState();
    syncBeatFxDeck();
    pushBeatFxTiming();
}

void MidiControllerManager::connectSampler(SamplerController* sampler)
{
    if (m_sampler) disconnect(m_sampler, nullptr, this, nullptr);
    m_sampler = sampler;
    if (m_sampler) m_sampler->resetMidiPickup();
    if (sampler) connect(sampler, &SamplerController::changed, this,
        [this, previous = std::array<int, 8>{-1,-1,-1,-1,-1,-1,-1,-1}]() mutable {
        if (!m_sampler) return;
        sendMidiNoteLed(0x96, 0x69, m_sampler->cue() ? 0x7F : 0);
        const auto entries = m_sampler->slotList();
        for (int i = 0; i < 8; ++i) {
            const auto entry = entries[i].toMap();
            const auto state = entry.value("state").toString();
            const int value = state == "PLAYING" ? 0x7F : state == "QUEUED" ? 0x11
                : entry.value("loaded").toBool() ? hotCueLedValueForColor(entry.value("color").toString()) : 0;
            if (value == previous[i]) continue;
            previous[i] = value;
            for (const QChar deck : {QLatin1Char('A'), QLatin1Char('B'), QLatin1Char('C'), QLatin1Char('D')})
                if (padModeForDeck(deck) != MidiPadMode::Stems)
                    sendMidiNoteLed(hotCueStatusForDeck(deck), 0x30 + i, value);
        }
    });
}

void MidiControllerManager::applyBeatFxState(BeatFxEngage engage)
{
    QScopedValueRollback<bool> applyingState(m_applyingBeatFxState, true);
    // Picking an effect, a routing channel or a beat division says nothing about
    // whether FX should be on. The FX selector and the channel selector are
    // physical switches, so the controller reports their resting position on its
    // own — and every one of those reports used to push this object's idea of the
    // engage state onto the unit. Switch FX on anywhere, and the next such report
    // switched it straight back off, which is why it only ever happened with the
    // controller plugged in. Adopt the unit's state here instead of asserting it;
    // only the BEAT FX ON button gets to write it.
    if (m_fxManager && engage == BeatFxEngage::Follow) {
        const bool unitActive = m_fxManager->enabled1();
        if (m_beatFxActive != unitActive) {
            m_beatFxActive = unitActive;
            emit beatFxActiveChanged();
        }
    }

    const EffectType type = beatFxTypeForPosition(m_beatFxPosition);
    // Wet/routing setters synchronously notify observers before enabled is
    // written. Keep this command independent of that intermediate state.
    const bool requestedActive = m_beatFxActive;
    const float wet = requestedActive ? m_beatFxLevelDepth : 0.0f;

    if (m_fxManager) {
        const MidiBeatFxTarget target = m_beatFxTarget;
        const int targetDeck = beatFxDeckNumber(target);
        m_fxManager->setEffectType1(beatFxNameForPosition(m_beatFxPosition));
        m_applyingBeatFxRouting = true;
        for (int deck = 1; deck <= 4; ++deck) {
            m_fxManager->setDeckAssignment(1, deck,
                targetDeck == deck);
        }
        m_fxManager->setMasterAssignment(1, target == MidiBeatFxTarget::Master);
        m_applyingBeatFxRouting = false;
        // Engage state and mix amount are pushed separately. Only a knob that
        // has actually reported a position gets to dictate the amount; before
        // that the manager's own amount stands, including zero.
        if (m_beatFxDepthFromKnob)
            m_fxManager->setWetDry1(m_beatFxLevelDepth);
        if (engage == BeatFxEngage::Write)
            m_fxManager->setUnitEnabled(1, requestedActive);
        const bool appliedActive = m_fxManager->enabled1();
        if (m_beatFxActive != appliedActive) {
            m_beatFxActive = appliedActive;
            emit beatFxActiveChanged();
        }
        if (m_beatFxActive)
            m_beatFxLevelDepth = std::clamp(m_fxManager->wetDry1(), 0.0f, 1.0f);
        // The hardware FX unit is beat-locked: BEAT ◄ / ► picks a division and
        // the echo/delay length follows the assigned channel's tempo.
        m_fxManager->setSyncEnabled(1, type != EffectType::Reverb);
    } else {
        AudioEngine::setMasterFx(m_beatFxTarget == MidiBeatFxTarget::Master
                                     ? type : EffectType::None,
                                 m_beatFxTarget == MidiBeatFxTarget::Master ? wet : 0.0f);
        if (m_deckA) {
            m_deckA->setFxSlotEffectType(1, type);
            m_deckA->setFxSlotWetDry(1,
                m_beatFxTarget == MidiBeatFxTarget::DeckA ? wet : 0.0f);
        }
        if (m_deckB) {
            m_deckB->setFxSlotEffectType(1, type);
            m_deckB->setFxSlotWetDry(1,
                m_beatFxTarget == MidiBeatFxTarget::DeckB ? wet : 0.0f);
        }
    }

    pushBeatFxTiming();
    refreshFxLeds();
}

void MidiControllerManager::pushBeatFxTiming()
{
    m_beatFxDisplayDirty = true;
}

flx10::Flx10BeatFxDisplay::State MidiControllerManager::flx10BeatFxState() const
{
    flx10::Flx10BeatFxDisplay::State result;
    const int position = m_fxManager
        ? beatFxPositionForName(m_fxManager->effectType1()) : m_beatFxPosition;
    result.effect = position > 0 ? position - 1 : -1;
    result.channel = m_beatFxTarget == MidiBeatFxTarget::Unassigned
        ? -1 : static_cast<int>(m_beatFxTarget);
    result.active = m_beatFxActive && result.effect >= 0
        && result.channel >= 0 && result.channel <= static_cast<int>(MidiBeatFxTarget::Master);

    const int deck = beatFxDeckNumber(m_beatFxTarget);
    if (m_fxManager && m_fxManager->manualBpm1()) {
        result.bpm = m_fxManager->displayBpm1();
    } else if (deck > 0) {
        const auto* engine = engineForDeck(QLatin1Char(static_cast<char>('A' + deck - 1)));
        result.bpm = engine && engine->hasTrack() ? engine->getCurrentBpm() : 0.0;
    } else if (m_fxManager && result.channel >= 0) {
        result.bpm = m_fxManager->masterTempoBpm();
    }
    if (!std::isfinite(result.bpm) || result.bpm < 0.01 || result.bpm > 655.35)
        result.bpm = 0.0;

    if (position <= 0)
        return result;
    const EffectType type = beatFxTypeForPosition(position);
    if (type == EffectType::Reverb && m_fxManager) {
        result.parameter = QByteArray::number(qRound(m_fxManager->primaryParam1() * 100)) + '%';
    } else if (type != EffectType::Stretch && (!m_fxManager || m_fxManager->syncEnabled1())) {
        result.parameter = m_fxManager ? m_fxManager->beatDivisionLabel(1) : QByteArrayLiteral("1/4");
    }
    return result;
}

QVariantMap MidiControllerManager::flx10BeatFxDiagnostics() const
{
    const auto state = flx10BeatFxState();
    static const QStringList channels {tr("CH 1"), tr("CH 2"), tr("CH 3"), tr("CH 4"),
                                       tr("Master"), tr("Microphone"), tr("Sampler")};
    const int colorMask = m_fxManager ? m_fxManager->soundColorStemMask() : 0x0f;
    QVariantList colorRouting, colorLeds, requestedLeds, colorKnobs, rendering;
    for (const char deck : {'A', 'B', 'C', 'D'}) {
        const auto* engine = engineForDeck(QLatin1Char(deck));
        colorKnobs.append(m_fxManager ? m_fxManager->soundColorValue(deck - 'A') : 0.0f);
        const auto mode = engine ? engine->audioEndpoint().renderModeRouter().activeRenderMode()
                                 : engine::audio::RenderMode::Direct;
        const auto path = !engine ? tr("Unavailable") : engine->jogFrameCueActive() ? tr("Frame cue")
            : mode == engine::audio::RenderMode::Scratch ? tr("Scratch")
            : !engine->isPlaying() ? tr("Paused")
            : mode == engine::audio::RenderMode::Keylock ? tr("Keylock") : tr("Direct");
        rendering.append(engine ? path + (engine->vinylJogEnabled() ? tr(" / Vinyl") : tr(" / CDJ")) : path);
        colorRouting.append(colorMask == 0x0f ? tr("Full mix") : colorMask == 0 ? tr("Dry")
            : engine && engine->hasTrack() && engine->stemsPlayheadReady() && !engine->isScratchVisualActive()
                ? tr("Stem FX available") : tr("Dry / waiting"));
    }
    for (const auto& part : kFxParts) {
        const auto led = m_lastMidiShortValues.find(0x9600 | part.note);
        colorLeds.append(led != m_lastMidiShortValues.end() ? led->second : -1);
        requestedLeds.append((colorMask & part.mask) == part.mask ? 127 : 0);
    }
    return {
        {"connected", m_beatFxDisplay.running()},
        {"output", m_selectedMidiOutputName},
        {"inputs", m_availableInputDeviceNames.filter(QStringLiteral("FLX10"), Qt::CaseInsensitive)},
        {"keepAlive", m_flx10HidKeepAlive ? tr("Jog display session") :
            m_beatFxDisplay.keepAliveSent() ? tr("MIDI keepalive sent") : tr("Inactive")},
        {"effect", state.effect >= 0 ? beatFxNameForPosition(state.effect + 1)
                                     : m_fxManager ? m_fxManager->effectType1() : QString{}},
        {"channel", channels.value(state.channel, tr("Unassigned"))},
        {"bpm", state.bpm > 0 ? QString::number(state.bpm, 'f', 2) : QStringLiteral("—")},
        {"transmittedBpm", m_beatFxDisplay.transmittedBpm()},
        {"active", state.active},
        {"routeSupported", state.channel >= 0 && state.channel <= static_cast<int>(MidiBeatFxTarget::Master)},
        {"beatDivision", m_fxManager ? m_fxManager->beatDiv1() : 0.25f},
        {"parameter", QString::fromLatin1(state.parameter)},
        {"manualBpm", m_fxManager && m_fxManager->manualBpm1()},
        {"spacing", m_beatFxDisplay.spacing()},
        {"colorMask", colorMask},
        {"colorRouting", colorRouting},
        {"colorLeds", colorLeds},
        {"colorLedsRequested", requestedLeds},
        {"colorPreviousMask", m_fxPartPreviousMask},
        {"colorEffect", m_fxManager ? m_fxManager->soundColorMode() : QString{}},
        {"colorKnobs", colorKnobs},
        {"renderPaths", rendering},
        {"log", m_flx10BeatFxLog}
    };
}

void MidiControllerManager::setFlx10ColorMask(int mask)
{
    if (m_fxManager && mask >= 0 && mask <= 0x0f) {
        const int previous = m_fxManager->soundColorStemMask();
        if (previous != mask) {
            m_fxPartPreviousMask = previous;
            m_fxManager->setSoundColorStemMask(mask);
        }
    }
}

void MidiControllerManager::stepBeatFxDivision(int direction)
{
    if (!m_fxManager)
        return;
    if (m_fxManager->effectType1() == QStringLiteral("Reverb"))
        m_fxManager->stepReverbSize(1, direction);
    else
        m_fxManager->stepBeatDivision(1, direction);
}

void MidiControllerManager::updateBeatFxBlink()
{
    if (!m_beatFxDisplay.running())
        sendMappedNoteLed(QStringLiteral("beat_fx_on"), m_beatFxActive);
}

void MidiControllerManager::refreshFxLeds()
{
    updateBeatFxBlink();

    const QString soundColorMode = m_fxManager
        ? m_fxManager->soundColorMode()
        : QStringLiteral("None");
    for (const auto& [paramId, mode] : kSoundColorModes) {
        sendMappedNoteLed(QString::fromLatin1(paramId),
                          soundColorMode == QLatin1String(mode));
    }
    if (m_fxManager)
        for (const auto& part : kFxParts)
            sendMappedNoteLed(QString::fromLatin1(part.control),
                              (m_fxManager->soundColorStemMask() & part.mask) == part.mask);
}

void MidiControllerManager::stopPadFxToggle(DjEngine* engine, int padIndex)
{
    if (!engine)
        return;

    switch (padIndex) {
    case 4: engine->stopEchoOut(); break;
    case 5: engine->stopBackspin(); break;
    case 6: engine->stopVinylBrake(); break;
    case 7: engine->stopRollOut(); break;
    default: break;
    }
}

void MidiControllerManager::clearPadFxState(QChar deck, DjEngine* engine)
{
    // Pad FX state is currently exposed by the A/B touch surface. C/D Key
    // Shift routing is independent and must never alias those A/B latches.
    if (!engine || (deck != QLatin1Char('A') && deck != QLatin1Char('B')))
        return;

    int& momentary = deck == QLatin1Char('A') ? m_deckAPadFxMomentary : m_deckBPadFxMomentary;
    int& toggle = deck == QLatin1Char('A') ? m_deckAPadFxToggle : m_deckBPadFxToggle;

    if (momentary >= 0) {
        engine->clearPadFx();
        momentary = -1;
    }

    if (toggle >= 0) {
        stopPadFxToggle(engine, toggle);
        toggle = -1;
    }
}

void MidiControllerManager::releaseHeldHotCue(QChar deck, DjEngine* engine)
{
    if (deck != QLatin1Char('A') && deck != QLatin1Char('B'))
        return;

    HotCueHoldState& hold = deck == QLatin1Char('A')
        ? m_deckAHotCueHold
        : m_deckBHotCueHold;
    if (engine && hold.padIndex >= 0) engine->endSlipHotCue(hold.padIndex);
    const bool returnOnRelease = hold.returnOnRelease;
    const double returnPositionSeconds = hold.returnPositionSeconds;
    hold = {};

    if (!engine || !returnOnRelease)
        return;

    engine->pause();
    const double durationSeconds = engine->getDuration();
    if (durationSeconds > 0.0) {
        const double normalized = std::clamp(returnPositionSeconds / durationSeconds, 0.0, 1.0);
        engine->setPosition(static_cast<float>(normalized));
    }
}

void MidiControllerManager::handleCuePadHold(QChar deck,
                                              DjEngine* engine,
                                              int padIndex,
                                              bool pressed,
                                              bool storeIfEmpty)
{
    if (!engine || padIndex < 0 || padIndex >= 8)
        return;

    HotCueHoldState& hold = deck == QLatin1Char('A')
        ? m_deckAHotCueHold
        : m_deckBHotCueHold;

    if (!pressed) {
        if (hold.padIndex == padIndex)
            releaseHeldHotCue(deck, engine);
        return;
    }

    if (hold.padIndex == padIndex)
        return;
    if (hold.padIndex >= 0)
        releaseHeldHotCue(deck, engine);

    const CuePadInfo cue = cuePadInfo(engine, padIndex);
    if (!cue.set) {
        if (storeIfEmpty)
            engine->storeCuePad(padIndex);
        return;
    }

    hold.padIndex = padIndex;
    hold.returnPositionSeconds = cue.positionSeconds;
    engine->pressHotCuePad(padIndex);
}

void MidiControllerManager::handlePerformancePad(QChar deck,
                                                 DjEngine* engine,
                                                 MidiPadMode mode,
                                                 int padIndex,
                                                 bool pressed,
                                                 bool clearRequest)
{
    if (mode == MidiPadMode::Sampler) {
        if (m_sampler && pressed && padIndex >= 0 && padIndex < 8) {
            if (clearRequest) m_sampler->clear(padIndex); else m_sampler->trigger(padIndex);
        }
        return;
    }
    if (!engine || padIndex < 0 || padIndex >= 8)
        return;

    if (mode == MidiPadMode::KeyShift) {
        // Touch input shares the same semantic route as an unshifted physical
        // Key Shift pad; secondary actions remain exclusive to shift-pad MIDI
        // channels and cannot be synthesized accidentally by the UI.
        handleKeyShiftPad(deck, engine, padIndex, pressed, false);
        return;
    }

    if (mode == MidiPadMode::HotCue) {
        if (clearRequest && pressed) {
            if ((deck == QLatin1Char('A') ? m_deckAHotCueHold : m_deckBHotCueHold).padIndex == padIndex)
                releaseHeldHotCue(deck, engine);
            engine->clearCuePad(padIndex);
            refreshPerformancePadLeds(deck, engine);
        } else if (!clearRequest) {
            handleCuePadHold(deck, engine, padIndex, pressed, true);
            if (pressed)
                refreshPerformancePadLeds(deck, engine);
        }
        return;
    }


    if (clearRequest)
        return;

    if (mode == MidiPadMode::BeatJump) {
        if (!pressed)
            return;
        engine->beatJump(kBeatJumpPads[padIndex]);
        return;
    }

    if (mode == MidiPadMode::Stems) {
        if (!pressed)
            return;
        if (padIndex < 4)
            engine->toggleStemMute(padIndex);
        else
            engine->toggleStemEffect(padIndex - 4);
        return;
    }

    if (mode == MidiPadMode::BeatLoop) {
        if (pressed)
            engine->setBeatLoop(kBeatLoopPadBeats[padIndex]);
        return;
    }

    if (mode == MidiPadMode::SlipLoop) {
        int& held = deck == QLatin1Char('A') ? m_deckASlipLoopPad : m_deckBSlipLoopPad;
        if (pressed) {
            held = padIndex;
            engine->beginSlipLoop(kSlipLoopPadBeats[padIndex]);
        } else if (held == padIndex) {
            held = -1;
            engine->endSlipLoop();
        }
        emit performancePadStateChanged(performanceDeckId(deck));
        return;
    }

    int& momentary = deck == QLatin1Char('A') ? m_deckAPadFxMomentary : m_deckBPadFxMomentary;
    int& toggle = deck == QLatin1Char('A') ? m_deckAPadFxToggle : m_deckBPadFxToggle;

    if (padIndex < 4) {
        static const QString kMomentaryFx[4] = {
            QStringLiteral("Echo"),
            QStringLiteral("Flanger"),
            QStringLiteral("Reverb"),
            QStringLiteral("Roll")
        };

        if (pressed) {
            momentary = padIndex;
            engine->setPadFx(kMomentaryFx[padIndex], 1.0f);
        } else if (momentary == padIndex) {
            engine->clearPadFx();
            momentary = -1;
        }
        emit performancePadStateChanged(performanceDeckId(deck));
        return;
    }

    if (!pressed)
        return;

    if (toggle == padIndex) {
        stopPadFxToggle(engine, padIndex);
        toggle = -1;
        emit performancePadStateChanged(performanceDeckId(deck));
        return;
    }

    if (toggle >= 0)
        stopPadFxToggle(engine, toggle);

    switch (padIndex) {
    case 4: engine->startEchoOut(); break;
    case 5: engine->startBackspin(); break;
    case 6: engine->startVinylBrake(); break;
    case 7: engine->startRollOut(); break;
    default: break;
    }
    toggle = padIndex;
    emit performancePadStateChanged(performanceDeckId(deck));
}

void MidiControllerManager::handleKeyShiftPad(QChar deck, DjEngine* engine, int padIndex,
                                              bool pressed, bool shifted)
{
    if (!engine || padIndex < 0 || padIndex >= 8 || !pressed)
        return;

    // Shifted performance pads arrive on their own MIDI channel (8/10 for
    // normal pads, 9/11 for shifted pads). Use that normalized fact instead
    // of racing the independent deck SHIFT note against the pad event.
    if (shifted) {
        switch (padIndex) {
        case 0: { // Key Sync: harmonic match to the other deck's audible key.
            DjEngine* other = nullptr;
            switch (deck.toUpper().toLatin1()) {
            case 'A': other = m_deckB; break;
            case 'B': other = m_deckA; break;
            case 'C': other = m_deckD; break;
            case 'D': other = m_deckC; break;
            default: break;
            }
            // Without analysed keys on both decks, fall back to mirroring
            // the other deck's offset, which is what this pad did before.
            if (other && !engine->syncKeyTo(other))
                engine->setKeySemitoneOffset(other->keySemitoneOffset());
            break;
        }
        case 1: // Key Reset
            engine->setKeySemitoneOffset(0.0);
            break;
        case 6: // Range down, clamped at Down.
            stepKeyShiftRange(deck, -1);
            break;
        case 7: // Range up, clamped at Up.
            stepKeyShiftRange(deck, 1);
            break;
        default:
            break;
        }
        return;
    }

    const int range = static_cast<int>(keyShiftRangeForDeck(deck));
    engine->setKeySemitoneOffset(static_cast<double>(kFlx10KeyShiftTable[range][padIndex]));
}

bool MidiControllerManager::dispatchFlx10JogAction(const QString& paramId,
                                                   float value,
                                                   double eventTimestampSeconds)
{
    if (!paramId.startsWith(QLatin1String("deck")) || paramId.size() < 7)
        return false;
    if (m_parameterRouter && !m_applyingRouted) {
        const auto routed = m_parameterRouter(paramId, value, 1, true);
        if (!routed)
            return true; // forwarded to the instance that owns this player
        if (*routed != paramId) {
            m_applyingRouted = true;
            const bool handled = dispatchFlx10JogAction(*routed, value, eventTimestampSeconds);
            m_applyingRouted = false;
            return handled;
        }
    }
    const auto index = paramId.at(4).toLatin1() - 'A';
    if (index < 0 || index >= 4)
        return false;
    const auto deckIndex = static_cast<std::size_t>(index);
    const bool deckA = deckIndex == 0;
    const bool hasFastSearch = deckIndex < 2;
    const bool cdjStream = paramId.endsWith(QLatin1String("_jog_cdj"));

    flx10::JogEventType eventType;
    if (paramId.endsWith(QStringLiteral("_jog_touch"))) {
        eventType = value >= 0.5f ? flx10::JogEventType::TouchDown
                                  : flx10::JogEventType::TouchUp;
    } else if (paramId.endsWith(QStringLiteral("_jog_scratch"))) {
        eventType = flx10::JogEventType::Platter;
    } else if (paramId.endsWith(QStringLiteral("_jog_nudge"))) {
        eventType = flx10::JogEventType::Rim;
    } else if (cdjStream || paramId.endsWith(QStringLiteral("_jog_move"))) {
        eventType = flx10::JogEventType::Generic;
    } else if (paramId.endsWith(QStringLiteral("_jog_fast_search"))) {
        eventType = flx10::JogEventType::Generic;
    } else {
        return false;
    }

    DjEngine* const engine = engineForDeck(QChar('A' + index));
    auto& router = m_jogRouters[deckIndex];
    bool& touched = m_jogTouched[deckIndex];
    auto& beatJumpHold = deckA ? m_deckABeatJumpHold : m_deckBBeatJumpHold;
    const bool dedicatedFastSearch = hasFastSearch
        && paramId.endsWith(QStringLiteral("_jog_fast_search"));

    // CC 0x29 already proves that the hardware has combined the top platter
    // with a held 4 BEAT JUMP arrow. Recover safely even if another MIDI port's
    // button packet reaches the owner thread a frame later - but not if this
    // deck's search session only just ended, since that means the tick is a
    // straggler from a session we already committed, not a new one starting.
    if (dedicatedFastSearch && !beatJumpHold.held && !beatJumpHold.searchUsed) {
        const double now = std::isfinite(eventTimestampSeconds) && eventTimestampSeconds > 0.0
            ? eventTimestampSeconds
            : engine::scratch::RealtimeScratchInput::clockSeconds();
        const double lastEnd = m_beatJumpSearchEndedAtSeconds[deckIndex];
        constexpr double kStaleSearchTickGuardSeconds = 0.25;
        if (lastEnd >= 0.0 && (now - lastEnd) < kStaleSearchTickGuardSeconds) {
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                << " CC0x29 recovery DROPPED as stale (age="
                << (now - lastEnd) * 1000.0 << "ms)";
            return true;
        }
        qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
            << " CC0x29 recovery ARMED session (no prior press seen)";
        // No button press was ever observed for this tick, so there is no
        // owning paramId and nothing will ever report the arrow as "released".
        // Arming as held=true would mask that: every termination path here
        // (TouchUp catch-all, grace timeout, a later button press/release)
        // requires either !held or a paramId match, so a held=true phantom
        // session can never be closed and permanently wedges the deck in
        // fast-search. Arm it as already-coasting instead (searchUsed=true,
        // held=false) so the existing TouchUp/grace-timeout machinery for
        // "arrow already let go, waiting for the platter to stop" takes over
        // immediately.
        beatJumpHold.held = false;
        beatJumpHold.searchUsed = true;
        beatJumpHold.direction = 0;
        beatJumpHold.paramId.clear();
        m_beatJumpModifierHeld[deckIndex].store(true, std::memory_order_release);
    }

    if (hasFastSearch && (beatJumpHold.held || beatJumpHold.searchUsed)) {
        // Touch and both platter streams belong exclusively to transport
        // search while a session is held or coasting in its post-release
        // grace period. Resetting the normal router prevents the eventual
        // touch-up/tail frames from starting or releasing scratch.
        router.reset();
        touched = false;
        m_scratchAbsoluteLastByMsgId.clear();

        if (eventType == flx10::JogEventType::TouchDown) {
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex << " platter TouchDown";
            beatJumpHold.jogTouched = true;
            return true;
        }
        if (eventType == flx10::JogEventType::TouchUp) {
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                << " platter TouchUp (held=" << beatJumpHold.held
                << " searchUsed=" << beatJumpHold.searchUsed << ")";
            beatJumpHold.jogTouched = false;
            if (beatJumpHold.searchUsed && !beatJumpHold.held) {
                // The BEAT JUMP button already let go; the platter release is
                // what actually ends the search - "ausspinnen", then resume.
                (deckA ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer).stop();
                endBeatJumpGraceSearch(deckIndex);
            }
            return true;
        }
        if (std::abs(value) > 0.0f) {
            beatJumpHold.searchUsed = true;
            if (engine) {
                engine->beginFastSearch();
                engine->fastSearchBySeconds(
                    flx10::fastSearchDeltaSeconds(static_cast<double>(value)));
            }
            // Some FLX10 firmware never sends a matching platter touch-up
            // while this combo is active; treat "no new delta for a while"
            // as the platter having spun out once the arrow already let go.
            if (!beatJumpHold.held)
                armBeatJumpGraceTimeout(deckIndex);
        }
        return true;
    }
    if (engine && !engine->vinylJogEnabled()) {
        if (eventType != flx10::JogEventType::TouchDown && eventType != flx10::JogEventType::TouchUp) {
            if (engine->isPlaying())
                engine->applyJogNudge(value, eventTimestampSeconds);
            else
                engine->jogFrameBySeconds(flx10::scratchDeltaSeconds(value));
        }
        return true;
    }
    if (cdjStream)
        return true;

    const double timestamp = std::isfinite(eventTimestampSeconds)
            && eventTimestampSeconds > 0.0
        ? eventTimestampSeconds
        : juce::Time::getMillisecondCounterHiRes() * 0.001;
    const flx10::JogInput input {
        eventType,
        eventType == flx10::JogEventType::TouchDown
                || eventType == flx10::JogEventType::TouchUp
            ? 0.0
            : static_cast<double>(value),
        timestamp,
        engine != nullptr && engine->isScratchReleaseActive()
    };
    const auto route = router.route(input);

    if (m_midiTraceEnabled) {
        qDebug().nospace()
            << "[FLX10 JOG] deck=" << char('A' + index)
            << " stream=" << jogEventName(eventType)
            << " ticks=" << route.ticks
            << " dtMs=" << route.eventIntervalSeconds * 1000.0
            << " rate=" << route.estimatedRate
            << " phase=" << jogPhaseName(route.phase)
            << " action=" << jogActionName(route.action);
    }

    if (!engine)
        return true;

    switch (route.action) {
    case flx10::JogRouteAction::BeginScratch:
        touched = true;
        m_scratchAbsoluteLastByMsgId.clear();
        engine->pauseForScrub();
        break;
    case flx10::JogRouteAction::RequestRelease:
        touched = false;
        m_scratchAbsoluteLastByMsgId.clear();
        engine->requestScratchRelease(route.estimatedRate, true);
        break;
    case flx10::JogRouteAction::ScratchDelta:
    {
        double trackingInterval = route.eventIntervalSeconds;
        if (!(trackingInterval > 0.0)
            && std::isfinite(route.estimatedRate)
            && std::abs(route.estimatedRate) > 1.0e-9) {
            // The first wheel tick has no previous wheel event, but its rate is
            // measured from touch-down. Recover that interval instead of making
            // a fast first tick look like the 16 ms compatibility fallback.
            trackingInterval = std::abs(route.deltaSeconds / route.estimatedRate);
        }
        // The router measured the platter speed over a constant number of
        // ticks, which resolves a slow crawl far better than this single
        // delta divided by this single interval ever could.
        engine->scratchBySecondsTimed(route.deltaSeconds, trackingInterval,
                                      route.estimatedRate);
        break;
    }
    case flx10::JogRouteAction::ReleaseDelta:
        engine->submitScratchReleaseSpeed(route.estimatedRate);
        break;
    case flx10::JogRouteAction::Nudge:
        engine->applyJogNudge(route.ticks, timestamp);
        break;
    case flx10::JogRouteAction::Ignore:
        break;
    }

    return true;
}

bool MidiControllerManager::handleBeatJumpButton(const QString& paramId, float value)
{
    const bool deckA = paramId.startsWith(QStringLiteral("deckA_beatjump_"));
    const bool deckB = paramId.startsWith(QStringLiteral("deckB_beatjump_"));
    if (!deckA && !deckB)
        return false;

    DjEngine* const engine = deckA ? m_deckA : m_deckB;
    auto& state = deckA ? m_deckABeatJumpHold : m_deckBBeatJumpHold;
    auto& router = deckA ? m_jogRouters[0] : m_jogRouters[1];
    bool& touched = deckA ? m_jogTouched[0] : m_jogTouched[1];
    const std::size_t deckIndex = deckA ? 0U : 1U;
    const bool pressed = value >= 0.5f;
    const bool rangeDown = paramId.endsWith(QStringLiteral("_range_down"));
    const bool rangeUp = paramId.endsWith(QStringLiteral("_range_up"));
    const bool searchCommand = paramId.contains(QStringLiteral("_search_"));
    const bool backward = paramId.endsWith(QStringLiteral("_backward"));
    const bool forward = paramId.endsWith(QStringLiteral("_forward"));

    if (rangeDown || rangeUp) {
        if (pressed && engine) {
            const double factor = rangeUp ? 2.0 : 0.5;
            engine->setBeatJumpBeats(engine->beatJumpBeats() * factor);
        }
        return true;
    }
    if (!backward && !forward)
        return false;

    if (searchCommand && pressed && state.held) {
        // The long-press note supplements the original arrow press. It must
        // suppress the click but must not replace the original release owner.
        state.searchUsed = true;
        m_beatJumpModifierHeld[deckIndex].store(true, std::memory_order_release);
        return true;
    }

    if (pressed) {
        qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex << " press param=" << paramId
            << " state.held=" << state.held << " state.searchUsed=" << state.searchUsed
            << " state.paramId=" << state.paramId;
        // A different arrow interrupts whatever session is active, whether
        // the previous one is still physically held or just coasting through
        // its post-release grace period.
        if ((state.held || state.searchUsed) && !state.paramId.isEmpty()
            && state.paramId != paramId) {
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                << " different arrow interrupts prior session";
            (deckA ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer).stop();
            if (engine)
                engine->endFastSearch();
            m_beatJumpModifierHeld[deckIndex].store(false, std::memory_order_release);
            m_beatJumpSearchEndedAtSeconds[deckIndex] =
                ::engine::scratch::RealtimeScratchInput::clockSeconds();
            state = {};
        }
        if (!state.held && state.searchUsed && state.paramId == paramId) {
            // Re-grabbing the same arrow while its search is still coasting
            // through the grace period: resume ownership without resetting
            // the session that's already in flight.
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                << " re-grabbed same arrow during grace period";
            (deckA ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer).stop();
            state.held = true;
            m_beatJumpModifierHeld[deckIndex].store(true, std::memory_order_release);
            return true;
        }
        if (!state.held) {
            if (state.searchUsed) {
                // A leftover coasting session with no owning paramId (e.g. a
                // phantom CC0x29 recovery arm) reaches here instead of the
                // "different arrow interrupts" branch above, since that one
                // requires a non-empty paramId to compare against. Close it
                // out defensively so its endFastSearch() always runs instead
                // of relying solely on the grace timer's timing.
                qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                    << " fresh press closes out stale searchUsed session first";
                (deckA ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer).stop();
                if (engine)
                    engine->endFastSearch();
                m_beatJumpSearchEndedAtSeconds[deckIndex] =
                    ::engine::scratch::RealtimeScratchInput::clockSeconds();
            }
            qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
                << " fresh press, starting new session";
            state.paramId = paramId;
            state.held = true;
            state.direction = forward ? 1 : -1;
            state.searchUsed = searchCommand;
            m_beatJumpModifierHeld[deckIndex].store(true, std::memory_order_release);
            m_realtimeScratchIngress[deckIndex].reset(
                ::engine::scratch::RealtimeScratchInput::clockSeconds());
            router.reset();
            touched = false;
            m_scratchAbsoluteLastByMsgId.clear();
            if (engine)
                engine->finishScrubWithoutInertia();
        }
        return true;
    }

    // A forced/duplicate release for another note must not terminate the
    // currently held modifier.
    qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex << " release param=" << paramId
        << " state.held=" << state.held << " state.searchUsed=" << state.searchUsed
        << " state.jogTouched=" << state.jogTouched << " state.paramId=" << state.paramId;
    if (!state.held)
        return true;
    if (searchCommand && state.paramId != paramId)
        return true;
    if (!state.paramId.isEmpty() && state.paramId != paramId)
        return true;

    state.held = false;

    if (state.searchUsed && state.jogTouched) {
        // The arrow let go but the platter is still being turned: keep
        // searching until the platter itself is released - "ausspinnen" -
        // then playback resumes directly from wherever it stops. The grace
        // timer is the fallback in case no touch-up note ever arrives.
        qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
            << " arrow released while platter still touched -> entering grace period";
        armBeatJumpGraceTimeout(deckIndex);
        return true;
    }

    qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
        << " arrow released, ending immediately (searchUsed=" << state.searchUsed
        << " jogTouched=" << state.jogTouched << ")";
    (deckA ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer).stop();
    m_beatJumpModifierHeld[deckIndex].store(false, std::memory_order_release);
    m_realtimeScratchIngress[deckIndex].reset(
        ::engine::scratch::RealtimeScratchInput::clockSeconds());
    if (engine) {
        if (state.searchUsed)
            engine->endFastSearch();
        else
            engine->beatJump(static_cast<double>(state.direction) * engine->beatJumpBeats());
    }
    m_beatJumpSearchEndedAtSeconds[deckIndex] =
        ::engine::scratch::RealtimeScratchInput::clockSeconds();
    state = {};
    router.reset();
    touched = false;
    m_scratchAbsoluteLastByMsgId.clear();
    return true;
}

void MidiControllerManager::armBeatJumpGraceTimeout(std::size_t deckIndex)
{
    // No new search delta within this window means the platter has spun out,
    // even if the hardware never delivers a matching touch-up note.
    constexpr int kBeatJumpGraceTimeoutMs = 200;
    auto& timer = deckIndex == 0U ? m_deckABeatJumpGraceTimer : m_deckBBeatJumpGraceTimer;
    timer.start(kBeatJumpGraceTimeoutMs);
    qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
        << " grace timer (re)armed, isActive=" << timer.isActive();
}

void MidiControllerManager::endBeatJumpGraceSearch(std::size_t deckIndex)
{
    auto& state = deckIndex == 0U ? m_deckABeatJumpHold : m_deckBBeatJumpHold;
    if (!state.searchUsed || state.held) {
        qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex
            << " endBeatJumpGraceSearch NO-OP (searchUsed=" << state.searchUsed
            << " held=" << state.held << ")";
        return; // Already resolved elsewhere, or the arrow re-grabbed the session.
    }
    qDebug().nospace() << "[BEATJUMP] deck=" << deckIndex << " endBeatJumpGraceSearch firing";

    DjEngine* const engine = deckIndex == 0U ? m_deckA : m_deckB;
    auto& router = deckIndex == 0U ? m_jogRouters[0] : m_jogRouters[1];
    bool& touched = deckIndex == 0U ? m_jogTouched[0] : m_jogTouched[1];

    if (engine)
        engine->endFastSearch();
    m_beatJumpModifierHeld[deckIndex].store(false, std::memory_order_release);
    m_beatJumpSearchEndedAtSeconds[deckIndex] =
        ::engine::scratch::RealtimeScratchInput::clockSeconds();
    state = {};
    router.reset();
    touched = false;
    m_scratchAbsoluteLastByMsgId.clear();
}

void MidiControllerManager::cancelBeatJumpSearch()
{
    m_deckABeatJumpGraceTimer.stop();
    m_deckBBeatJumpGraceTimer.stop();
    if (m_deckA)
        m_deckA->endFastSearch();
    if (m_deckB && m_deckB != m_deckA)
        m_deckB->endFastSearch();
    m_deckABeatJumpHold = {};
    m_deckBBeatJumpHold = {};
    const double now = engine::scratch::RealtimeScratchInput::clockSeconds();
    for (std::size_t index = 0; index < m_beatJumpModifierHeld.size(); ++index) {
        m_beatJumpModifierHeld[index].store(false, std::memory_order_release);
        m_realtimeScratchIngress[index].reset(now);
    }
    for (auto& router : m_jogRouters)
        router.reset();
    m_jogTouched.fill(false);
    m_scratchAbsoluteLastByMsgId.clear();
}

void MidiControllerManager::releaseMomentaryControllerActions()
{
    for (auto* deck : {m_deckA, m_deckB, m_deckC, m_deckD})
        if (deck) {
            deck->releaseGateCuePad(-1);
            deck->setSlipReverseHeld(false);
            deck->stopFrameCue();
        }
    cancelBeatJumpSearch();
    for (const QChar deck : {QLatin1Char('A'), QLatin1Char('B')}) {
        const bool left = deck == QLatin1Char('A');
        auto* engine = engineForDeck(deck);
        auto& cueHeld = left ? m_cueAHeld : m_cueBHeld;
        auto& loopPad = left ? m_deckASlipLoopPad : m_deckBSlipLoopPad;
        auto& fxPad = left ? m_deckAPadFxMomentary : m_deckBPadFxMomentary;
        if (engine) {
            if (cueHeld) engine->cueButtonRelease();
            if (loopPad >= 0) engine->endSlipLoop();
            if (fxPad >= 0) engine->clearPadFx();
        }
        cueHeld = false;
        loopPad = -1;
        fxPad = -1;
        releaseHeldHotCue(deck, engine);
        emit performancePadStateChanged(performanceDeckId(deck));
    }
    m_deckAShiftHeld = false;
    m_deckBShiftHeld = false;
}

void MidiControllerManager::connectDecks(DjEngine* deckA, DjEngine* deckB,
                                         DjEngine* deckC, DjEngine* deckD)
{
    releaseMomentaryControllerActions();
    if (m_deckA)
        QObject::disconnect(m_deckA, nullptr, this, nullptr);
    if (m_deckB && m_deckB != m_deckA)
        QObject::disconnect(m_deckB, nullptr, this, nullptr);
    if (m_deckC && m_deckC != m_deckA && m_deckC != m_deckB)
        QObject::disconnect(m_deckC, nullptr, this, nullptr);
    if (m_deckD && m_deckD != m_deckA && m_deckD != m_deckB && m_deckD != m_deckC)
        QObject::disconnect(m_deckD, nullptr, this, nullptr);

    m_deckA = deckA;
    m_deckB = deckB;
    m_deckC = deckC;
    m_deckD = deckD;
    const std::array decks {m_deckA, m_deckB, m_deckC, m_deckD};
    for (std::size_t deck = 0; deck < decks.size(); ++deck) {
        if (decks[deck])
            decks[deck]->setRealtimeScratchInput(m_realtimeScratchIngress[deck].stream());
    }
    m_cueAHeld = false;
    m_cueBHeld = false;
    m_jogTouched.fill(false);
    for (auto& router : m_jogRouters)
        router.reset();
    m_deckAShiftHeld = false;
    m_deckBShiftHeld = false;
    m_tempoRawInputSeen = { false, false };
    m_tempoInputSeen = { false, false };
    const bool deckAPadModeWasChanged = m_deckAPadMode != MidiPadMode::HotCue;
    const bool deckBPadModeWasChanged = m_deckBPadMode != MidiPadMode::HotCue;
    const bool deckAKeyShiftRangeWasChanged =
        m_deckAKeyShiftRange != Flx10KeyShiftRange::Middle;
    const bool deckBKeyShiftRangeWasChanged =
        m_deckBKeyShiftRange != Flx10KeyShiftRange::Middle;
    m_deckAPadMode = MidiPadMode::HotCue;
    m_deckBPadMode = MidiPadMode::HotCue;
    m_deckCPadMode = MidiPadMode::HotCue;
    m_deckDPadMode = MidiPadMode::HotCue;
    m_deckAKeyShiftRange = Flx10KeyShiftRange::Middle;
    m_deckBKeyShiftRange = Flx10KeyShiftRange::Middle;
    m_deckCKeyShiftRange = Flx10KeyShiftRange::Middle;
    m_deckDKeyShiftRange = Flx10KeyShiftRange::Middle;
    m_deckAPadFxMomentary = -1;
    m_deckBPadFxMomentary = -1;
    m_deckAPadFxToggle = -1;
    m_deckBPadFxToggle = -1;
    m_deckAHotCueHold = {};
    m_deckBHotCueHold = {};
    m_deckAFxSlotsEnabled = { false, false, false };
    m_deckBFxSlotsEnabled = { false, false, false };
    m_beatFxActive = false;
    m_beatFxPosition = 1;
    m_beatFxTarget = MidiBeatFxTarget::DeckA;
    m_midiFeedback.setDecks(m_deckA, m_deckB, m_deckC, m_deckD);
    for (int deck = 1; deck <= 4; ++deck)
        m_midiFeedback.setHotcueFeedbackEnabled(deck, true);
    if (deckAPadModeWasChanged)
        emit deckAPadModeChanged();
    if (deckBPadModeWasChanged)
        emit deckBPadModeChanged();
    if (deckAKeyShiftRangeWasChanged)
        emit deckAKeyShiftRangeChanged();
    if (deckBKeyShiftRangeWasChanged)
        emit deckBKeyShiftRangeChanged();

    auto wireDeckLeds = [this](QChar deck, DjEngine* engine)
    {
        if (!engine)
            return;

        const auto index = static_cast<std::size_t>(deck.toLatin1() - 'A');
        m_vinylJogEnabled[index].store(engine->vinylJogEnabled(), std::memory_order_release);
        QObject::connect(engine, &DjEngine::vinylJogEnabledChanged, this, [this, engine, deck, index] {
            m_vinylJogEnabled[index].store(engine->vinylJogEnabled(), std::memory_order_release);
            m_jogRouters[index].reset();
            m_jogTouched[index] = false;
            m_realtimeScratchIngress[index].reset(engine::scratch::RealtimeScratchInput::clockSeconds());
            refreshDeckLeds(deck, engine);
        });

        QObject::connect(engine, &DjEngine::trackLoaded,
                         this, [this, deck] {
                             m_beatFxDisplayDirty = true;
                             // A freshly loaded track starts at its own root
                             // key: Key Shift's range page resets to Middle,
                             // even though switching pad modes and back does
                             // not. The offset itself is reset by DjEngine.
                             setKeyShiftRangeForDeck(deck, Flx10KeyShiftRange::Middle);
                             refreshAllDeckLeds();
                         });
        QObject::connect(engine, &DjEngine::trackMetadataChanged,
                         this, [this] {
                             m_beatFxDisplayDirty = true;
                             refreshAllDeckLeds();
                         });
        QObject::connect(engine, &DjEngine::playingChanged,
                         this, [this, deck, engine] {
                             m_beatFxDisplayDirty = true;
                             refreshTransportAndLoopLeds(deck, engine);
                         });
        QObject::connect(engine, &DjEngine::currentBpmChanged, this, [this] { m_beatFxDisplayDirty = true; });
        QObject::connect(engine, &DjEngine::loopChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::cueEnabledChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::mainCueChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::tempoChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::syncChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::syncMasterChanged,
                         this, [this, deck, engine] {
                             m_beatFxDisplayDirty = true;
                             refreshTransportAndLoopLeds(deck, engine);
                         });
        QObject::connect(engine, &DjEngine::keylockChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::keySemitoneOffsetChanged,
                         this, [this, deck, engine] { refreshPerformancePadLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::quantizeEnabledChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::slipChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::reverseChanged,
                         this, [this, deck, engine] { refreshTransportAndLoopLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::hotCuesChanged,
                         this, [this, deck, engine] { refreshPerformancePadLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::savedLoopsChanged,
                         this, [this, deck, engine] { refreshPerformancePadLeds(deck, engine); });
        QObject::connect(engine, &DjEngine::stemGainsChanged,
                         this, [this, deck, engine] {
                             refreshFlx10StemLeds(deck, engine);
                             if (padModeForDeck(deck) == MidiPadMode::Stems)
                                 refreshPerformancePadLeds(deck, engine);
                         });
    };
    wireDeckLeds(QLatin1Char('A'), m_deckA);
    wireDeckLeds(QLatin1Char('B'), m_deckB);
    wireDeckLeds(QLatin1Char('C'), m_deckC);
    wireDeckLeds(QLatin1Char('D'), m_deckD);
    // MASTER CUE lives on deck A's engine and can be switched from the UI too.
    if (m_deckA)
        QObject::connect(m_deckA, &DjEngine::masterCueEnabledChanged,
                         this, [this] { refreshMixerLeds(); });
    refreshAllDeckLeds();

    if (!m_parameterStore)
        return;

    if (m_deckActionsConnection)
        QObject::disconnect(m_deckActionsConnection);

    // Route ParameterStore events to deck actions.
    // Volume/crossfader/mixer EQ: MixerControl (C++) owns these.
    // Button convention: 127/1.0 = press/on, 0 = release/off.
    m_deckActionsConnection = QObject::connect(m_parameterStore, &ParameterStore::parameterChanged,
        this, [this](const QString& id, float value)
    {
        DjEngine* const a = m_deckA;
        DjEngine* const b = m_deckB;
        DjEngine* const c = m_deckC;
        DjEngine* const d = m_deckD;

        auto engineForDeck = [a, b, c, d](QChar deck) -> DjEngine*
        {
            switch (deck.toUpper().toLatin1()) {
            case 'A': return a;
            case 'B': return b;
            case 'C': return c;
            case 'D': return d;
            default: return nullptr;
            }
        };

        QChar armedDeck;
        int armedLoopIndex = -1;
        if (parseDirectPadParam(id, QStringLiteral("active_loop_arm"), armedDeck, armedLoopIndex)) {
            if (value >= 0.5f) {
                if (auto* engine = engineForDeck(armedDeck)) {
                    const auto loops = engine->savedLoops();
                    if (armedLoopIndex >= 0 && armedLoopIndex < loops.size())
                        engine->setSavedLoopArmed(armedLoopIndex, !loops[armedLoopIndex].toMap().value("armed").toBool());
                }
            }
            return;
        }
        for (QChar name : {QChar('A'), QChar('B'), QChar('C'), QChar('D')}) {
            const QString prefix = QStringLiteral("deck%1_memory_").arg(name);
            if (!id.startsWith(prefix)) continue;
            if (value < 0.5f) return;
            if (auto* engine = engineForDeck(name)) {
                const auto action = id.mid(prefix.size());
                if (action == "store") engine->storeMemoryCue();
                else if (action == "previous") engine->jumpMemoryCue(-1);
                else if (action == "next") engine->jumpMemoryCue(1);
            }
            return;
        }

        if (id == QStringLiteral("library_view_toggle")) {
            if (value >= 0.5f)
                emit libraryViewToggleRequested();
            return;
        }

        for (const auto& part : kFxParts) {
            if (id != QLatin1String(part.control))
                continue;
            if (m_fxManager) {
                const int mask = m_fxManager->soundColorStemMask();
                setFlx10ColorMask(value >= 0.5f ? mask | part.mask : mask & ~part.mask);
            }
            return;
        }

        QChar colorDeck;
        if (parseDeckButtonParam(id, QStringLiteral("sound_color"), colorDeck)) {
            if (m_fxManager) {
                const float bipolar = std::clamp(value * 2.0f - 1.0f, -1.0f, 1.0f);
                m_fxManager->setSoundColorChannel(
                    QStringLiteral("deck%1").arg(colorDeck),
                    std::abs(bipolar) < 0.01f ? 0.0f : bipolar);
            }
            return;
        }

        for (const auto& [paramId, mode] : kSoundColorModes) {
            if (id == QLatin1String(paramId)) {
                if (m_fxManager) {
                    if (value >= 0.5f)
                        m_fxManager->setSoundColorMode(QString::fromLatin1(mode));
                    else if (m_fxManager->soundColorMode() == QLatin1String(mode))
                        m_fxManager->setSoundColorMode(QStringLiteral("None"));
                }
                return;
            }
        }

        auto toggleFxSlot = [this, &engineForDeck](QChar deck, int slot)
        {
            DjEngine* const engine = engineForDeck(deck);
            if (!engine || slot < 1 || slot > 3)
                return;

            std::array<bool, 3>& fxSlotStates = deck == QLatin1Char('A')
                ? m_deckAFxSlotsEnabled
                : m_deckBFxSlotsEnabled;
            const int index = slot - 1;
            fxSlotStates[static_cast<size_t>(index)] = !fxSlotStates[static_cast<size_t>(index)];

            static constexpr EffectType kSlotTypes[3] = {
                EffectType::Echo,
                EffectType::Flanger,
                EffectType::Reverb
            };
            const bool enabled = fxSlotStates[static_cast<size_t>(index)];
            engine->setFxSlotEffectType(slot, enabled ? kSlotTypes[index] : EffectType::None);
            engine->setFxSlotWetDry(slot, enabled ? 1.0f : 0.0f);

        };

        auto handleFourBeatExit = [](DjEngine* engine, bool shiftHeld)
        {
            if (!engine)
                return;
            if (shiftHeld) {
                engine->reactivateLoop();
            } else if (engine->loopActive()) {
                engine->deactivateLoop();
            } else {
                engine->setLoop4Beats();
            }
        };

        if (id == "deckA_play") {
            if (value >= 0.5f && a)
                a->togglePlay();
        }
        else if (id == "deckB_play") {
            if (value >= 0.5f && b)
                b->togglePlay();
        }
        else if (id == "deckA_cue") {
            const bool currentHeld = value >= 0.5f;
            const bool previousHeld = m_cueAHeld;
            if (currentHeld) {
                if (!previousHeld && a) {
                    m_cueAHeld = true;
                    a->cueButtonPress();
                }
            } else {
                m_cueAHeld = false;
                if (a)
                    a->cueButtonRelease();
            }
        }
        else if (id == "deckB_cue") {
            const bool currentHeld = value >= 0.5f;
            const bool previousHeld = m_cueBHeld;
            if (currentHeld) {
                if (!previousHeld && b) {
                    m_cueBHeld = true;
                    b->cueButtonPress();
                }
            } else {
                m_cueBHeld = false;
                if (b)
                    b->cueButtonRelease();
            }
        }
        else if (midi::isGateCueParam(id)) {
            QChar deck;
            int index = -1;
            if (parseDirectPadParam(id, QStringLiteral("gatecue"), deck, index)) {
                if (auto* engine = engineForDeck(deck)) {
                    if (value >= 0.5f) engine->pressGateCuePad(index);
                    else engine->releaseGateCuePad(index);
                }
            }
        }
        else if (midi::isHotCueParam(id)) {

            QChar deck;
            int hotCueIndex = -1;
            bool clear = false;
            if (!parseHotCueParam(id, deck, hotCueIndex, clear))
                return;

            DjEngine* const deckEngine = engineForDeck(deck);
            if (!deckEngine)
                return;

            if (clear) {
                if (value >= 0.5f) deckEngine->clearCuePad(hotCueIndex);
            } else if (value >= 0.5f) {
                deckEngine->pressHotCuePad(hotCueIndex);
            } else {
                deckEngine->releaseHotCuePad(hotCueIndex);
            }
        }
        else {
            QChar deck;
            MidiPadMode mode = MidiPadMode::HotCue;
            int padIndex = -1;
            bool clearPad = false;
            const auto routeStemsPad = [this, value](QChar padDeck, int pad) {
                if (padModeForDeck(padDeck) != MidiPadMode::Stems)
                    return false;
                handlePerformancePad(padDeck, this->engineForDeck(padDeck), MidiPadMode::Stems,
                                     pad, value >= 0.5f, false);
                return true;
            };

            if (parsePadModeParam(id, deck, mode)) {
                if (value < 0.5f)
                    return;

                DjEngine* const deckEngine = engineForDeck(deck);
                if (padModeForDeck(deck) == MidiPadMode::PadFx && mode != MidiPadMode::PadFx)
                    clearPadFxState(deck, deckEngine);
                if ((padModeForDeck(deck) == MidiPadMode::HotCue
                     || padModeForDeck(deck) == MidiPadMode::Sampler)
                    && padModeForDeck(deck) != mode) {
                    releaseHeldHotCue(deck, deckEngine);
                }
                setPadModeForDeck(deck, mode);
                return;
            }

            if (parseDeckButtonParam(id, QStringLiteral("keyshift_range_down"), deck)
                || parseDeckButtonParam(id, QStringLiteral("keyshift_range_up"), deck)) {
                if (value >= 0.5f && padModeForDeck(deck) == MidiPadMode::KeyShift)
                    stepKeyShiftRange(deck, id.endsWith(QStringLiteral("_up")) ? 1 : -1);
                return;
            }

            bool shiftedKeyPad = false;
            if (parseKeyShiftPadParam(id, deck, padIndex, shiftedKeyPad)) {
                if (routeStemsPad(deck, padIndex))
                    return;
                DjEngine* const deckEngine = engineForDeck(deck);
                if (value >= 0.5f && padModeForDeck(deck) != MidiPadMode::KeyShift) {
                    if (padModeForDeck(deck) == MidiPadMode::PadFx)
                        clearPadFxState(deck, deckEngine);
                    releaseHeldHotCue(deck, deckEngine);
                    setPadModeForDeck(deck, MidiPadMode::KeyShift);
                }
                handleKeyShiftPad(deck, deckEngine, padIndex, value >= 0.5f,
                                  shiftedKeyPad);
                return;
            }

            if (parsePerformancePadParam(id, deck, padIndex, clearPad)) {
                if (routeStemsPad(deck, padIndex))
                    return;
                DjEngine* const deckEngine = engineForDeck(deck);
                // Some FLX10 firmware/host combinations keep reporting the
                // physical pad through the Hot Cue bank briefly after 0x6f.
                // The explicit mode-select command remains authoritative. This
                // also stops that first stale pad packet from switching the app
                // straight back to Hot Cue. The shifted pad channel is already
                // normalized as clearPad by this legacy mapping.
                if (padModeForDeck(deck) == MidiPadMode::KeyShift) {
                    handleKeyShiftPad(deck, deckEngine, padIndex,
                                      value >= 0.5f, clearPad);
                    return;
                }
                if (value >= 0.5f && padModeForDeck(deck) != MidiPadMode::HotCue) {
                    if (padModeForDeck(deck) == MidiPadMode::PadFx)
                        clearPadFxState(deck, deckEngine);
                    releaseHeldHotCue(deck, deckEngine);
                    setPadModeForDeck(deck, MidiPadMode::HotCue);
                }
                handlePerformancePad(deck, deckEngine, MidiPadMode::HotCue,
                                     padIndex, value >= 0.5f, clearPad);
                return;
            }

            if (parseDirectPadParam(id, QStringLiteral("padfx_pad"), deck, padIndex)) {
                if (routeStemsPad(deck, padIndex))
                    return;
                DjEngine* const deckEngine = engineForDeck(deck);
                if (value >= 0.5f && padModeForDeck(deck) != MidiPadMode::PadFx) {
                    releaseHeldHotCue(deck, deckEngine);
                    setPadModeForDeck(deck, MidiPadMode::PadFx);
                }
                handlePerformancePad(deck, deckEngine, MidiPadMode::PadFx,
                                     padIndex, value >= 0.5f, false);
                return;
            }

            if (parseDirectPadParam(id, QStringLiteral("beatjump_pad"), deck, padIndex)) {
                if (routeStemsPad(deck, padIndex))
                    return;
                DjEngine* const deckEngine = engineForDeck(deck);
                if (value >= 0.5f && padModeForDeck(deck) != MidiPadMode::BeatJump) {
                    if (padModeForDeck(deck) == MidiPadMode::PadFx)
                        clearPadFxState(deck, deckEngine);
                    releaseHeldHotCue(deck, deckEngine);
                    setPadModeForDeck(deck, MidiPadMode::BeatJump);
                }
                handlePerformancePad(deck, deckEngine, MidiPadMode::BeatJump,
                                     padIndex, value >= 0.5f, false);
                return;
            }

            if (parseDirectPadParam(id, QStringLiteral("sampler_pad"), deck, padIndex)) {
                if (routeStemsPad(deck, padIndex))
                    return;
                DjEngine* const deckEngine = engineForDeck(deck);
                if (value >= 0.5f && padModeForDeck(deck) != MidiPadMode::Sampler) {
                    if (padModeForDeck(deck) == MidiPadMode::PadFx)
                        clearPadFxState(deck, deckEngine);
                    releaseHeldHotCue(deck, deckEngine);
                    setPadModeForDeck(deck, MidiPadMode::Sampler);
                }
                handlePerformancePad(deck, deckEngine, MidiPadMode::Sampler,
                                     padIndex, value >= 0.5f, false);
                return;
            }

            int fxSlot = -1;
            if (parseDeckFxSlotParam(id, deck, fxSlot)) {
                if (value >= 0.5f)
                    toggleFxSlot(deck, fxSlot);
                return;
            }
        }
        QChar directDeck;
        if (handleBeatJumpButton(id, value))
            return;
        if (id.contains(QLatin1String("_active_part_"))) {
            for (const auto& part : kActiveParts) {
                if (parseDeckButtonParam(id, QLatin1String(part.control), directDeck)) {
                    if (value >= 0.5f)
                        if (auto* engine = engineForDeck(directDeck))
                            engine->toggleStemGroup(part.mask);
                    return;
                }
            }
        }
        int beatFxPosition = -1;
        if (parseBeatFxSelectParam(id, beatFxPosition)) {
            if (value >= 0.5f) {
                m_beatFxPosition = beatFxPosition;
                applyBeatFxState();
            }
            return;
        }
        for (const auto& [paramId, target] : kBeatFxChannels) {
            if (id == QLatin1String(paramId)) {
                if (value >= 0.5f) {
                    m_beatFxTarget = target;
                    applyBeatFxState();
                }
                return;
            }
        }
        if (id == QStringLiteral("beat_fx_level_depth")) {
            m_beatFxLevelDepth = std::clamp(value, 0.0f, 1.0f);
            m_beatFxDepthFromKnob = true;
            if (m_beatFxActive)
                applyBeatFxState();
            return;
        }
        if (id == QStringLiteral("beat_fx_beat_minus")
            || id == QStringLiteral("beat_fx_beat_plus")) {
            if (value >= 0.5f)
                stepBeatFxDivision(id.endsWith(QStringLiteral("plus")) ? 1 : -1);
            return;
        }
        if (id == QStringLiteral("beat_fx_auto") || id == QStringLiteral("beat_fx_tap")) {
            if (m_fxManager && value >= 0.5f) {
                if (id == QStringLiteral("beat_fx_auto"))
                    m_fxManager->useAutoBpm(1);
                else
                    m_fxManager->tapBpm(1);
            }
            return;
        }
        if (id == QStringLiteral("beat_fx_on")) {
            // This button latches in the hardware and reports the resulting
            // state, not the finger: one press sends velocity 127, the next
            // press sends velocity 0. There is no release event at all. Treating
            // it as momentary and flipping our own flag on the press edge
            // therefore ignored every switch-off and inverted the two sides
            // against each other. The reported state is simply adopted.
            const bool active = value >= 0.5f;
            if (m_beatFxActive != active) {
                m_beatFxActive = active;
                emit beatFxActiveChanged();
            }
            applyBeatFxState(BeatFxEngage::Write);
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("beat_sync"), directDeck)) {
            if (value >= 0.5f) {
                if (DjEngine* const engine = engineForDeck(directDeck))
                    engine->setSyncEnabled(!engine->syncEnabled());
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("beatsync"), directDeck)) {
            if (value >= 0.5f) {
                if (DjEngine* const engine = engineForDeck(directDeck)) {
                    if (engine->syncEnabled())
                        engine->reSync();
                    else
                        engine->setSyncEnabled(true);
                }
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("key_sync"), directDeck)
            || parseDeckButtonParam(id, QStringLiteral("keylock"), directDeck)) {
            if (value >= 0.5f) {
                if (DjEngine* const engine = engineForDeck(directDeck))
                    engine->setKeylock(!engine->keylock());
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("vinyl"), directDeck)) {
            if (value >= 0.5f)
                if (auto* engine = engineForDeck(directDeck))
                    engine->setVinylJogEnabled(!engine->vinylJogEnabled());
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("slip"), directDeck)) {
            if (value >= 0.5f) {
                if (DjEngine* const engine = engineForDeck(directDeck))
                    engine->setSlip(!engine->slipActive());
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("quantize"), directDeck)) {
            if (value >= 0.5f) {
                if (DjEngine* const engine = engineForDeck(directDeck))
                    engine->setQuantizeEnabled(!engine->quantizeEnabled());
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("reverse"), directDeck)) {
            if (value >= 0.5f) {
                if (auto* engine = engineForDeck(directDeck)) {
                    engine->setSlip(false);
                    engine->setReverse(!engine->isReverse());
                }
            }
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("slip_reverse"), directDeck)) {
            DjEngine* const engine = engineForDeck(directDeck);
            if (engine)
                engine->setSlipReverseHeld(value >= 0.5f);
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("tempo_range_cycle"), directDeck)) {
            if (value >= 0.5f)
                cycleFlx10TempoRange(engineForDeck(directDeck));
            return;
        }
        if (parseDeckButtonParam(id, QStringLiteral("tempo_reset"), directDeck)
            || parseDeckButtonParam(id, QStringLiteral("rate_reset"), directDeck)) {
            if (value >= 0.5f) {
                DjEngine* const engine = engineForDeck(directDeck);
                const bool shiftHeld = directDeck == QLatin1Char('A')
                    ? m_deckAShiftHeld
                    : m_deckBShiftHeld;
                if (shiftHeld)
                    cycleFlx10TempoRange(engine);
                else if (engine)
                    engine->setTempoPercent(0.0);
            }
            return;
        }
        if (id == "deckA_shift") {
            m_deckAShiftHeld = value >= 0.5f;
        }
        else if (id == "deckB_shift") {
            m_deckBShiftHeld = value >= 0.5f;
        }
        else if (id == "deckA_loop_in") {
            if (value >= 0.5f && a) {
                if (a->loopActive()) a->halveLoopLength();
                else a->setLoopIn();
            }
        }
        else if (id == "deckB_loop_in") {
            if (value >= 0.5f && b) {
                if (b->loopActive()) b->halveLoopLength();
                else b->setLoopIn();
            }
        }
        else if (id == "deckA_loop_out") {
            if (value >= 0.5f && a) {
                if (a->loopActive()) a->doubleLoopLength();
                else a->setLoopOut();
            }
        }
        else if (id == "deckB_loop_out") {
            if (value >= 0.5f && b) {
                if (b->loopActive()) b->doubleLoopLength();
                else b->setLoopOut();
            }
        }
        else if (id == "deckA_loop_in_adjust") {
            if (value >= 0.5f && a)
                a->halveLoopLength();
        }
        else if (id == "deckB_loop_in_adjust") {
            if (value >= 0.5f && b)
                b->halveLoopLength();
        }
        else if (id == "deckA_loop_out_adjust") {
            if (value >= 0.5f && a)
                a->doubleLoopLength();
        }
        else if (id == "deckB_loop_out_adjust") {
            if (value >= 0.5f && b)
                b->doubleLoopLength();
        }
        else if (id == "deckA_loop_reloop") {
            if (value >= 0.5f)
                handleFourBeatExit(a, m_deckAShiftHeld);
        }
        else if (id == "deckB_loop_reloop") {
            if (value >= 0.5f)
                handleFourBeatExit(b, m_deckBShiftHeld);
        }
        else if (id == "deckA_loop_4beat") {
            if (value >= 0.5f)
                handleFourBeatExit(a, m_deckAShiftHeld);
        }
        else if (id == "deckB_loop_4beat") {
            if (value >= 0.5f)
                handleFourBeatExit(b, m_deckBShiftHeld);
        }
        // Trim/EQ/filter: MixerControl applies these for all four decks.
        // Tempo fader: MIDI 0-1 -> current deck tempo range.
        else if (id == "deckA_tempo")  {
            if (a) {
                const double range = std::max(1.0, a->tempoRangePercent());
                const double percent = static_cast<double>(value) * 2.0 * range - range;
                if (!m_tempoInputSeen[0]) {
                    m_tempoInputSeen[0] = true;
                    if (m_midiTraceEnabled)
                        qInfo() << "[MIDI IN] FLX10 tempo fader deck A detected"
                                << "normalized:" << value << "tempo:" << percent;
                }
                a->setTempoPercent(percent);
            }
        }
        else if (id == "deckB_tempo")  {
            if (b) {
                const double range = std::max(1.0, b->tempoRangePercent());
                const double percent = static_cast<double>(value) * 2.0 * range - range;
                if (!m_tempoInputSeen[1]) {
                    m_tempoInputSeen[1] = true;
                    if (m_midiTraceEnabled)
                        qInfo() << "[MIDI IN] FLX10 tempo fader deck B detected"
                                << "normalized:" << value << "tempo:" << percent;
                }
                b->setTempoPercent(percent);
            }
        }
    });
}
