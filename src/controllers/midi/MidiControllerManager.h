#pragma once

#include <QtGlobal>

#if defined(Q_OS_LINUX)
#include "AlsaMidiTransport.h"
#include "AlsaMidiLineParser.h"
#endif

#include "MidiFeedbackController.h"
#include "app/ControlClock.h"
#include "controllers/flx10/Flx10BeatFxDisplay.h"
#include "controllers/flx10/Flx10InputOwnership.h"
#include "controllers/flx10/Flx10Protocol.h"
#include "controllers/flx10/Flx10JogRouter.h"
#include "controllers/flx10/Flx10RealtimeScratchIngress.h"
#include "MidiInputState.h"

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <map>
#include <memory>
#include <mutex>
#include <cstdint>
#include <vector>

#if defined(Q_OS_LINUX)
#include <QProcess>
#endif

class DjEngine;
class FxManager;
class SamplerController;
class ParameterStore;
class QXmlStreamAttributes;

enum class MidiInteractionType {
    Momentary,
    Toggle,
    EncoderRelative,
    EncoderAbsolute,
    Fader
};

enum class MidiPadMode {
    HotCue,
    PadFx,
    BeatJump,
    Sampler,
    KeyShift,
    BeatLoop, // UI tab: 1/4 … 32-beat loops (CDJ-3000 BEAT LOOP)
    SlipLoop, // UI tab: momentary loop roll with slip (CDJ-3000 SLIP LOOP)
    Stems     // UI tab: 1-4 mute VOCALS/MELODY/BASS/DRUMS, 5-8 solo
};

// Key Shift's three fixed, non-overlapping 8-pad ranges. PAGE navigates
// Down <-> Middle <-> Up by clamping, never wrapping.
enum class Flx10KeyShiftRange : std::uint8_t {
    Down,
    Middle,
    Up
};

enum class MidiBeatFxTarget {
    DeckA,
    DeckB,
    DeckC,
    DeckD,
    Master,
    Mic,
    Sampler,
    Unassigned
};

struct MidiMappingEntry {
    QString paramId;
    MidiInteractionType interactionType = MidiInteractionType::EncoderAbsolute;
};

class MidiControllerManager : public QObject, public juce::MidiInputCallback
{
    Q_OBJECT

public:
    bool hasFlx10SessionMidiOutput() const;
    bool sendFlx10SessionMidi(const QByteArray& bytes);
    void connectSampler(SamplerController* sampler);
    enum class HardwareAccess { Enabled, Disabled };
    MidiControllerManager(ParameterStore* store, ControlClock& controlClock,
                          QObject* parent = nullptr,
                          HardwareAccess hardwareAccess = HardwareAccess::Enabled);
    ~MidiControllerManager() override;

    Q_INVOKABLE QStringList getAvailableMidiInputDevices();
    Q_INVOKABLE QStringList getAvailableMidiOutputDevices();
    Q_INVOKABLE QStringList getAvailableMidiDevices();

    Q_INVOKABLE void selectMidiInputDevice(int index);
    Q_INVOKABLE void selectMidiOutputDevice(int index);
    Q_INVOKABLE void selectMidiDevice(int index);

    Q_INVOKABLE int getSelectedMidiInputIndex() const;
    Q_INVOKABLE int getSelectedMidiOutputIndex() const;
    Q_INVOKABLE int getSelectedMidiDeviceIndex() const;
    [[nodiscard]] bool hasActiveMidiInput() const;

    Q_INVOKABLE QString getMappingsDirectoryPath() const;
    Q_INVOKABLE QStringList getAvailableMappingFiles();
    Q_INVOKABLE QString getSettingsDirectoryPath() const;
    Q_INVOKABLE bool openSettingsDirectory() const;
    Q_INVOKABLE bool openMappingsDirectory() const;
    Q_INVOKABLE QStringList getAvailableControllers();
    Q_INVOKABLE void selectController(const QString& controllerName);
    Q_INVOKABLE QString getSelectedController() const;

    Q_INVOKABLE QStringList getAvailableMappingsForSelectedController();
    Q_INVOKABLE void selectMapping(const QString& mappingFileName);
    Q_INVOKABLE QString getSelectedMapping() const;

    Q_INVOKABLE void refreshMidiAndMappings();

    void connectDecks(DjEngine* deckA, DjEngine* deckB,
                      DjEngine* deckC, DjEngine* deckD);
    void connectFxManager(FxManager* fxManager);
    [[nodiscard]] flx10_protocol::JogCues flx10JogCues(int deck) const;
    [[nodiscard]] flx10_protocol::Xx39Overview flx10PadOverview(int deck) const;
    void setFlx10HidKeepAlive(bool active);
    Q_INVOKABLE QVariantMap flx10BeatFxDiagnostics() const;
    Q_INVOKABLE void setFlx10ColorMask(int mask);
    Q_INVOKABLE void setFlx10BeatFxSpacing(int ms);
    Q_INVOKABLE void setFlx10BeatFxTrace(bool enabled);
    Q_INVOKABLE void resyncFlx10BeatFx();
    Q_INVOKABLE QString flx10BeatFxTest(int kind, const QString& value, int channel,
                                       bool transmit, bool allowExperimental);
    Q_INVOKABLE QString flx10BeatFxDecode(const QString& hex) const;
    Q_INVOKABLE bool exportFlx10BeatFxLog(const QUrl& file) const;

    // FLX10 channel input ownership. The USB port this computer uses is not
    // reported by the controller, so it is configured (0 unknown, 1 A, 2 B).
    void setFlx10HostUsbPort(int port);
    [[nodiscard]] int flx10HostUsbPort() const noexcept;
    [[nodiscard]] int flx10InputSelector(int deckIndex) const noexcept;

    // Stop MIDI I/O and disconnect callbacks before QML/engine teardown.
    void shutdown();

    // QML Mapping Functions
    Q_INVOKABLE void startMidiLearn(const QString& parameterId);
    Q_INVOKABLE QString getMappingLabel(const QString& paramId) const;
    Q_INVOKABLE void clearLearnedMapping(const QString& paramId);
    Q_INVOKABLE void saveNativeMapping();
    Q_INVOKABLE void sendFlx10HotcuePaletteTest();
    Q_INVOKABLE void testFlx10LedOutput();
    Q_INVOKABLE void selectPerformancePadMode(const QString& deckId, int mode);
    Q_INVOKABLE void stepPerformanceKeyShiftPage(const QString& deckId, int direction);
    Q_INVOKABLE void setPerformancePadPressed(const QString& deckId, int padIndex, bool pressed);
    Q_INVOKABLE void clearPerformancePad(const QString& deckId, int padIndex);
    Q_INVOKABLE bool consumePerformancePadPlayLatch(const QString& deckId);
    Q_INVOKABLE int performancePadFxMomentary(const QString& deckId) const;
    Q_INVOKABLE int performancePadFxToggle(const QString& deckId) const;
    // Pad currently holding a SLIP LOOP roll, or -1.
    Q_INVOKABLE int performanceSlipLoopPad(const QString& deckId) const;

    Q_INVOKABLE bool isMappingInverted(const QString& paramId) const;
    Q_INVOKABLE void setMappingInverted(const QString& paramId, bool inverted);

    // Live MIDI monitor: last received event as a short human-readable string.
    // High-rate wheel traffic is display-throttled so it cannot starve the UI.
    Q_PROPERTY(QString lastMidiEvent READ lastMidiEvent NOTIFY lastMidiEventChanged)
    Q_PROPERTY(int deckAPadMode READ deckAPadMode NOTIFY deckAPadModeChanged)
    Q_PROPERTY(int deckBPadMode READ deckBPadMode NOTIFY deckBPadModeChanged)
    Q_PROPERTY(int deckAKeyShiftRange READ deckAKeyShiftRange NOTIFY deckAKeyShiftRangeChanged)
    Q_PROPERTY(int deckBKeyShiftRange READ deckBKeyShiftRange NOTIFY deckBKeyShiftRangeChanged)
    Q_PROPERTY(bool beatFxActive READ beatFxActive NOTIFY beatFxActiveChanged)
    QString lastMidiEvent() const { return m_lastMidiEvent; }
    int deckAPadMode() const noexcept { return static_cast<int>(m_deckAPadMode); }
    int deckBPadMode() const noexcept { return static_cast<int>(m_deckBPadMode); }
    int deckAKeyShiftRange() const noexcept { return static_cast<int>(m_deckAKeyShiftRange); }
    int deckBKeyShiftRange() const noexcept { return static_cast<int>(m_deckBKeyShiftRange); }
    bool beatFxActive() const noexcept { return m_beatFxActive; }

signals:
    void mappingUpdated();
    void mappingInversionUpdated();
    void midiDevicesUpdated();
    void controllerListUpdated();
    void mappingListUpdated();
    void learnStarted(const QString& parameterId);
    void lastMidiEventChanged();
    void deckAPadModeChanged();
    void deckBPadModeChanged();
    void deckAKeyShiftRangeChanged();
    void deckBKeyShiftRangeChanged();
    void performancePadStateChanged(const QString& deckId);
    void beatFxActiveChanged();
    void libraryViewToggleRequested();
    void flx10InputOwnershipChanged();

public slots:
    void onParameterChanged(const QString& id, float value);

private:
    QPointer<SamplerController> m_sampler;
    // Sentinel identifier for "listen on every input at once" rather than one
    // named device. Lives here because this class owns the device lists it is
    // stored in, and enumeration, mapping and the FLX10 bridge all compare
    // against it.
    static const juce::String kAllMidiInputsIdentifier;
    [[nodiscard]] static int indexOfIdentifier(const std::vector<juce::String>& identifiers,
                                               const juce::String& needle) noexcept;

    // juce::MidiInputCallback overrides
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;
    enum class ParameterStoreDispatch {
        Standard,
        Midi
    };
    void dispatchToStore(const QString& paramId, float value, ParameterStoreDispatch method);

public:
    // BROCKDJ Link. The router sees every mapped deck parameter before it is
    // applied: it returns the parameter id to use locally (the player slot may
    // map to a different local deck letter), or nullopt when the parameter was
    // forwarded to another instance and must be dropped here.
    // `method`: 0 standard, 1 always-dispatch (buttons, encoders).
    using ParameterRouter = std::function<std::optional<QString>(const QString& paramId, float value,
                                                                  int method, bool jog)>;
    void setParameterRouter(ParameterRouter router) { m_parameterRouter = std::move(router); }
    // Applies a parameter that a controller on another instance produced.
    void injectRemoteParameter(const QString& paramId, float value, int method, bool jog);

private:
    ParameterRouter m_parameterRouter;
    bool m_applyingRouted = false; // a rewritten id must not be routed again

    std::atomic<bool> m_shutdownComplete { false };
    flx10::InputOwnershipTracker m_flx10InputOwnership;
    const HardwareAccess m_hardwareAccess;

    ParameterStore* m_parameterStore = nullptr;
    DjEngine* m_deckA = nullptr;
    DjEngine* m_deckB = nullptr;
    DjEngine* m_deckC = nullptr;
    DjEngine* m_deckD = nullptr;
    QPointer<FxManager> m_fxManager;
    bool m_cueAHeld = false;
    bool m_cueBHeld = false;
    std::array<bool, 4> m_jogTouched {};
    std::array<flx10::Flx10JogRouter, 4> m_jogRouters;
    std::array<std::atomic_bool, 4> m_vinylJogEnabled {true, true, true, true};
    struct BeatJumpHoldState {
        QString paramId;
        bool held = false;
        bool searchUsed = false;
        // Mirrors the platter's touch sensor while a search session (held or
        // in its post-release grace period) owns the jog stream for this deck.
        bool jogTouched = false;
        int direction = 0;
    };
    BeatJumpHoldState m_deckABeatJumpHold;
    BeatJumpHoldState m_deckBBeatJumpHold;
    // Wall-clock time a beat-jump search session last fully ended per deck, so
    // a straggler MIDI packet delivered from another port after the session
    // already closed cannot reopen a ghost session. -1 means "never".
    std::array<double, 2> m_beatJumpSearchEndedAtSeconds { -1.0, -1.0 };
    // The FLX10 does not reliably deliver a platter touch-up while a search
    // session is coasting past the BEAT JUMP arrow's release, so the grace
    // period is also bounded by "no new search delta for a while" - the
    // platter has effectively spun out. Restarted on every delta while
    // coasting; firing ends the session and resumes playback.
    QTimer m_deckABeatJumpGraceTimer;
    QTimer m_deckBBeatJumpGraceTimer;
    // Producer-thread gate for the native lock-free scratch ingress. The owner
    // thread keeps the richer hold state above; this atomic only prevents the
    // same platter frames from reaching the audio scratch path.
    std::array<std::atomic<bool>, 4> m_beatJumpModifierHeld {};
    // Native FLX10 motion is mirrored into these streams on the MIDI/ALSA
    // producer thread. The audio callback reads them without waiting for Qt.
    std::array<flx10::Flx10RealtimeScratchIngress, 4> m_realtimeScratchIngress;
    int m_fxPartPreviousMask = 0x0f;
    std::atomic<bool> m_nativeFlx10ScratchEnabled { false };
    QTimer m_startupRefreshTimer;
    QTimer m_14BitFallbackTimer;
    bool m_deckAShiftHeld = false;
    bool m_deckBShiftHeld = false;
    std::array<bool, 2> m_tempoRawInputSeen { false, false };
    std::array<bool, 2> m_tempoInputSeen { false, false };
    MidiPadMode m_deckAPadMode = MidiPadMode::HotCue;
    MidiPadMode m_deckBPadMode = MidiPadMode::HotCue;
    MidiPadMode m_deckCPadMode = MidiPadMode::HotCue;
    MidiPadMode m_deckDPadMode = MidiPadMode::HotCue;
    // The FLX10 exposes SHIFT + SAMPLER as its own mode/LED command (0x6f).
    // Blink that command while Key Shift is selected, just like Serato does.
    bool m_keyShiftModeBlinkOn = true;
    double m_nextKeyShiftModeBlinkSeconds = 0.0;
    // Persists across pad-mode switches and PAGE navigation; reset to Middle
    // only when a new track loads.
    Flx10KeyShiftRange m_deckAKeyShiftRange = Flx10KeyShiftRange::Middle;
    Flx10KeyShiftRange m_deckBKeyShiftRange = Flx10KeyShiftRange::Middle;
    Flx10KeyShiftRange m_deckCKeyShiftRange = Flx10KeyShiftRange::Middle;
    Flx10KeyShiftRange m_deckDKeyShiftRange = Flx10KeyShiftRange::Middle;
    int m_deckAPadFxMomentary = -1;
    int m_deckBPadFxMomentary = -1;
    int m_deckAPadFxToggle = -1;
    int m_deckBPadFxToggle = -1;
    int m_deckASlipLoopPad = -1;
    int m_deckBSlipLoopPad = -1;
    struct HotCueHoldState {
        int padIndex = -1;
        double returnPositionSeconds = 0.0;
        bool returnOnRelease = false;
    };
    HotCueHoldState m_deckAHotCueHold;
    HotCueHoldState m_deckBHotCueHold;
    std::array<bool, 3> m_deckAFxSlotsEnabled = { false, false, false };
    std::array<bool, 3> m_deckBFxSlotsEnabled = { false, false, false };
    bool m_beatFxActive = false;
    flx10::Flx10BeatFxDisplay m_beatFxDisplay;
    bool m_beatFxDisplayDirty = true;
    bool m_flx10HidKeepAlive = false;
    bool m_flx10BeatFxTrace = false;
    QStringList m_flx10BeatFxLog;
    float m_beatFxLevelDepth = 0.5f;
    int m_beatFxPosition = 1;
    MidiBeatFxTarget m_beatFxTarget = MidiBeatFxTarget::DeckA;
    bool m_applyingBeatFxRouting = false;
    bool m_applyingBeatFxState = false;
    // Until LEVEL/DEPTH reports a position, preserve the manager's mix amount.
    bool m_beatFxDepthFromKnob = false;

    std::vector<std::unique_ptr<juce::MidiInput>> m_midiInputs;
    std::unique_ptr<juce::MidiOutput> m_midiOutput;

    // Mapping: Midi Note/CC Number -> parameter plus interaction semantics.
    std::map<int, MidiMappingEntry> m_midiToParam;
    std::map<int, bool> m_momentaryHeldByMsgId;
    std::map<int, int> m_scratchAbsoluteLastByMsgId;
    
    // Reverse Mapping for Output: Parameter ID -> Midi Note/CC Number
    std::map<QString, int> m_paramToMidi;
    std::map<int, int> m_lastMidiShortValues;
    // Keeps this application's own lamp writes from being read back in as
    // button presses. Shared by every input path, so it also covers the plain
    // JUCE inputs, not just the ALSA monitors.
    midi_internal::MidiOutputEchoGuard m_outputEchoGuard;

    // Available device identifiers and names
    std::vector<juce::String> m_availableInputDeviceIdentifiers;
    QStringList m_availableInputDeviceNames;
    std::vector<juce::String> m_availableOutputDeviceIdentifiers;
    QStringList m_availableOutputDeviceNames;
    std::vector<juce::String> m_availableControllerDeviceIdentifiers;
    std::vector<int> m_availableControllerInputIndexes;
    QStringList m_availableControllerDeviceNames;
    int m_selectedMidiOutputIndex = -1;
    juce::String m_selectedMidiOutputIdentifier;
    QString m_selectedMidiOutputName;
    MidiFeedbackController m_midiFeedback;
    ControlClock::Registration m_controlClockRegistration;
    bool m_flx10RawLedTestRun = false;

    QString m_selectedController;
    QString m_selectedMappingFile;
    juce::MidiDeviceListConnection m_midiDeviceListConnection;

    std::map<QString, bool> m_paramInverted;

    // Learn State
    bool m_isLearning = false;
    QString m_learnParameterId;
    // 14-bit CC accumulation accepts both MSB-first and FLX10 LSB-first delivery.
    std::map<QString, midi_internal::Midi14BitAccumulator> m_14BitAccumulators;
    std::map<QString, midi_internal::MidiUnpairedMsbGate> m_channelFaderMsbGates;
    std::map<QString, float> m_pending14BitMsbFallbacks;
    QMetaObject::Connection m_deckActionsConnection;

    // Live MIDI monitor
    QString m_lastMidiEvent;
    bool m_midiTraceEnabled = false;
    double m_nextMidiMonitorUpdateSeconds = 0.0;
    double m_nextControllerConnectionCheckSeconds = 0.0;
    double m_nextControllerFeedbackResyncSeconds = 0.0;
    // Tracks the last known "no input open" state so housekeeping only logs
    // and retries a device (re)open once per actual state change instead of
    // spamming the log every 5s while a machine simply has no MIDI hardware.
    bool m_lastHousekeepingInputOpen = true;

    struct PendingMidiEvent {
        int msgId = -1;
        float rawEncodedValue = 0.0f;
        double timestampSeconds = 0.0;
        bool noteOff = false;
    };
    static constexpr std::size_t kPendingMidiCapacity = 16'384;
    static constexpr std::size_t kMidiDrainBatchSize = 256;
    std::array<PendingMidiEvent, kPendingMidiCapacity> m_pendingMidiEvents {};
    std::mutex m_pendingMidiMutex;
    std::size_t m_pendingMidiHead = 0;
    std::size_t m_pendingMidiCount = 0;
    bool m_midiDrainScheduled = false;
    std::atomic<std::uint64_t> m_droppedMidiEvents { 0 };

#if defined(Q_OS_LINUX)
    std::vector<std::unique_ptr<QProcess>> m_alsaInputMonitors;
    std::vector<std::unique_ptr<AlsaMidiInput>> m_alsaDirectInputs;
    std::unique_ptr<AlsaMidiOutput> m_alsaMidiOutput;
    std::map<QProcess*, QString> m_alsaMonitorBuffers;
    std::map<QString, int> m_alsaFaderSourceLogCounts;
    QString m_primaryAlsaInputPort;
    // Drops the second copy of a button event that the controller mirrors onto
    // more than one of its ALSA ports; without it every press counts twice.
    midi_internal::AlsaCrossPortButtonFilter m_alsaButtonDuplicates;
#endif

    bool refreshMidiDeviceCache();
    bool refreshMidiDevices(bool notifyMappingList);
    void populateFromAlsaFallback();
    void rebuildControllerDeviceCache();
    bool isPseudoAlsaIdentifier(const juce::String& identifier) const;
    bool isPseudoAlsaOutputIdentifier(const juce::String& identifier) const;
    void startAlsaInputMonitor(const juce::String& pseudoIdentifier);
    void stopAlsaInputMonitor();
    void processDecodedMidiEvent(int msgId, float value, bool isNoteOff,
                                 double eventTimestampSeconds = 0.0);
    void enqueueRawMidiEvent(int msgId, float rawEncodedValue, bool noteOff,
                             double eventTimestampSeconds);
    void drainRawMidiEvents();
    void processRawMidiEvent(int msgId, float rawEncodedValue, bool noteOff,
                             double eventTimestampSeconds);
    bool dispatchFlx10JogAction(const QString& paramId, float value,
                                double eventTimestampSeconds);
    bool handleBeatJumpButton(const QString& paramId, float value);
    void armBeatJumpGraceTimeout(std::size_t deckIndex);
    void endBeatJumpGraceSearch(std::size_t deckIndex);
    void cancelBeatJumpSearch();
    void releaseMomentaryControllerActions();
    flx10::RealtimeIngressResult ingestNativeFlx10ScratchMessage(
        std::uint8_t status,
        std::uint8_t data1,
        std::uint8_t data2,
        double timestampSeconds,
        std::uint64_t sourceId) noexcept;
    void setNativeFlx10ScratchEnabled(bool enabled) noexcept;
    void resetHighResolutionControlState();
    void learnMapping(int msgId);
    void restoreSavedDeviceSelections();
    bool autoOpenFlx10MidiOutputIfNeeded();
    void runControllerHousekeeping(double monotonicSeconds);
    void forceFlx10FeedbackResync();
    void openMidiInputByIdentifier(const juce::String& identifier);
    void openMidiOutputByIdentifier(const juce::String& identifier);
    int findMatchingMidiOutputIndexForInput(int inputIndex) const;
    int findMidiOutputIndexByName(const QString& nameOrIdentifier) const;
    void logAvailableMidiPorts() const;
    [[nodiscard]] bool isSelectedFlx10Controller() const;
    bool shouldUseFlx10Feedback() const;
    bool handleFlx10InputSelect(int msgId, float value, bool isNoteOff);
    void applyFlx10InputOwnership();
    void resetFlx10InputOwnership();
    void startFlx10OutputSession();
    void stopFlx10OutputSession();

    QString normalizeControllerKeyFromXmlBase(const QString& baseName) const;
    QString normalizeControllerKeyFromJsBase(const QString& baseName) const;
    QStringList getAvailableXmlMappingFilesForController(const QString& controllerName) const;
    bool loadBrockDjXmlMapping(const QString& mappingFileName);
    void applyMidiFeedbackMappingElement(const QString& elementName, const QXmlStreamAttributes& attrs, MidiFeedbackMapping& mapping) const;
    void loadNativeMappingIfExists();
    QString nativeMappingFilePath() const;
    int parseMappingNumber(const QString& rawValue) const;
    int midiMessageIdFromStatusAndControl(int statusNo, int controlNo) const;
    DjEngine* engineForDeck(QChar deck) const noexcept;
    MidiPadMode padModeForDeck(QChar deck) const;
    void setPadModeForDeck(QChar deck, MidiPadMode mode);
    void clearPadFxState(QChar deck, DjEngine* engine);
    void stopPadFxToggle(DjEngine* engine, int padIndex);
    void releaseHeldHotCue(QChar deck, DjEngine* engine);
    void handleCuePadHold(QChar deck, DjEngine* engine, int padIndex,
                          bool pressed, bool storeIfEmpty);
    void handlePerformancePad(QChar deck, DjEngine* engine, MidiPadMode mode,
                              int padIndex, bool pressed, bool clearRequest);
    Flx10KeyShiftRange keyShiftRangeForDeck(QChar deck) const;
    void setKeyShiftRangeForDeck(QChar deck, Flx10KeyShiftRange range);
    void stepKeyShiftRange(QChar deck, int direction);
    void handleKeyShiftPad(QChar deck, DjEngine* engine, int padIndex,
                           bool pressed, bool shifted);
    void refreshAllDeckLeds();
    void refreshDeckLeds(QChar deck, DjEngine* engine);
    void refreshTransportAndLoopLeds(QChar deck, DjEngine* engine);
    void refreshHotCueLeds(QChar deck, DjEngine* engine);
    void refreshPadModeLeds(QChar deck);
    void updateKeyShiftModeBlink(double monotonicSeconds);
    void refreshPerformancePadLeds(QChar deck, DjEngine* engine);
    // Monitoring LEDs (MASTER CUE) mirror the engine, which may already have
    // been switched on from the UI before the controller was plugged in.
    void refreshMixerLeds();
    // Whether an FX update may change the unit's engage state. Only the BEAT FX
    // ON button may (Write); everything else — effect selector, routing channel,
    // level knob, beat division — has to leave "is FX on?" exactly as the user
    // set it, wherever they set it (Follow).
    enum class BeatFxEngage { Follow, Write };
    void applyBeatFxState(BeatFxEngage engage = BeatFxEngage::Follow);
    void refreshFxLeds();
    // Beat-synced timing for the hardware FX unit: turns the current beat
    // division into an echo/delay length and pushes it to whatever the unit is
    // routed to (an individual channel or the master bus).
    void pushBeatFxTiming();
    void serviceFlx10BeatFx(double monotonicSeconds);
    [[nodiscard]] flx10::Flx10BeatFxDisplay::State flx10BeatFxState() const;
    void traceFlx10BeatFx(const QString& direction, const QByteArray& packet);
    void traceFlx10BeatFxInput(int msgId, float value, bool noteOff);
    void refreshFlx10StemLeds(QChar deck, DjEngine* engine);
    void stepBeatFxDivision(int direction);
    void updateBeatFxBlink();
    bool sendMidiShort(int statusNo, int controlNo, int value, const QString& messageType = QStringLiteral("raw"));
    bool sendMidiMessageWithDebug(const juce::MidiMessage& message, const QString& messageType);
    void sendMidiNoteLed(int statusNo, int noteNo, int value);
    void sendMappedNoteLed(const QString& paramId, bool on, int onValue = 0x7f);
    int hotCueStatusForDeck(int deck) const;
    int hotCueStatusForDeck(QChar deck) const;
    int hotCueLedValueForColor(const QString& color) const;
};
