#pragma once
#include "SamplerAudioEngine.h"
#include "SamplerMidiPickup.h"
#include <QTimer>
#include "app/ControlClock.h"
#include <QObject>
#include <QVariantList>
#include <QFutureWatcher>
#include <QString>
#include <array>

class DjEngine;
class LinkManager;
class MidiClockController;
namespace engine::sync { class SyncCoordinator; }

class SamplerController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int bank READ bank WRITE setBank NOTIFY changed)
    Q_PROPERTY(int selectedSlot READ selectedSlot WRITE setSelectedSlot NOTIFY changed)
    Q_PROPERTY(QVariantList slots READ slotList NOTIFY changed)
    // The knobs of the selected pad: level, pitch, pan, filter, decay.
    Q_PROPERTY(QVariantMap selectedPart READ selectedPart NOTIFY partChanged)
    Q_PROPERTY(double gain READ gain WRITE setGain NOTIFY changed)
    Q_PROPERTY(bool cue READ cue WRITE setCue NOTIFY changed)
    Q_PROPERTY(int quantize READ quantize WRITE setQuantize NOTIFY changed)
    Q_PROPERTY(bool sequencerEnabled READ sequencerEnabled WRITE setSequencerEnabled NOTIFY changed)
    Q_PROPERTY(int sequencerStep READ sequencerStep NOTIFY playbackChanged)
    Q_PROPERTY(double sequencerSwing READ sequencerSwing WRITE setSequencerSwing NOTIFY changed)
    Q_PROPERTY(QVariantList sequencerPattern READ sequencerPattern NOTIFY changed)
    Q_PROPERTY(QVariantList sequencerSteps READ sequencerSteps NOTIFY changed)
    Q_PROPERTY(QVariantList sequencerTracks READ sequencerTracks NOTIFY changed)
    // Per step: which parameter locks are set (bit 1 probability, 2 pitch, 4 gate, 8 ratchet).
    Q_PROPERTY(QVariantList sequencerLocks READ sequencerLocks NOTIFY changed)
    Q_PROPERTY(bool motionRecording READ motionRecording WRITE setMotionRecording NOTIFY motionChanged)
    // FILTER, PITCH, LEVEL as heard right now (0..1).
    Q_PROPERTY(QVariantList motionValues READ motionValues NOTIFY playbackChanged)
    Q_PROPERTY(int sequencerLength READ sequencerLength WRITE setSequencerLength NOTIFY changed)
    Q_PROPERTY(int sequencerActiveBank READ sequencerActiveBank NOTIFY playbackChanged)
    Q_PROPERTY(int sequencerPendingBank READ sequencerPendingBank NOTIFY playbackChanged)
    Q_PROPERTY(bool sequencerRunning READ sequencerRunning NOTIFY playbackChanged)
    Q_PROPERTY(int sequencerFillEvery READ sequencerFillEvery WRITE setSequencerFillEvery NOTIFY changed)
    Q_PROPERTY(int sequencerFillDensity READ sequencerFillDensity WRITE setSequencerFillDensity NOTIFY changed)
    Q_PROPERTY(bool sequencerFillActive READ sequencerFillActive NOTIFY playbackChanged)
    Q_PROPERTY(int sequencerRoll READ sequencerRoll WRITE setSequencerRoll NOTIFY changed)
    Q_PROPERTY(double internalBpm READ internalBpm WRITE setInternalBpm NOTIFY changed)
    Q_PROPERTY(QString clockSource READ clockSource NOTIFY changed)
    Q_PROPERTY(double bpm READ bpm NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QVariantMap fileInfo READ fileInfo NOTIFY fileInfoChanged)
    Q_PROPERTY(QVariantList playback READ playback NOTIFY playbackChanged)
    Q_PROPERTY(QVariantList bankActivity READ bankActivity NOTIFY playbackChanged)
    Q_PROPERTY(bool midiPickupPending READ midiPickupPending NOTIFY changed)
    Q_PROPERTY(bool previewAvailable READ previewAvailable NOTIFY previewChanged)
    Q_PROPERTY(bool previewPlaying READ previewPlaying NOTIFY previewChanged)
    Q_PROPERTY(bool previewLoading READ previewLoading NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap previewPlayback READ previewPlayback NOTIFY previewChanged)
    Q_PROPERTY(bool editorBusy READ editorBusy NOTIFY editorChanged)
    Q_PROPERTY(QString editorError READ editorError NOTIFY editorChanged)
public:
    QVariantList playback() const;
    QVariantList bankActivity() const;
    bool midiPickupPending() const { return m_midiGainSeen && m_midiPickup.pending(); }
    void setMidiGainNormalized(double value);
    void resetMidiPickup();
    bool previewAvailable() const;
    bool previewPlaying() const { return m_audio.previewPlaying(); }
    bool previewLoading() const { return m_previewLoading; }
    QVariantMap previewPlayback() const;
    bool editorBusy() const { return m_editorSaving || m_editorLoading; }
    QString editorError() const { return m_editorError; }
    Q_INVOKABLE QVariantMap beginEditor(int pad);
    Q_INVOKABLE void cancelEditor(qulonglong session);
    Q_INVOKABLE void setEditorFile(qulonglong session, const QString& path);
    Q_INVOKABLE void captureEditor(qulonglong session, int deck, int beats);
    Q_INVOKABLE void applyEditor(qulonglong session, const QVariantMap& draft);
    Q_INVOKABLE void clearEditor(qulonglong session);
    Q_INVOKABLE void previewEditor(qulonglong session, const QVariantMap& draft);
    Q_INVOKABLE void stopEditorPreview();
    Q_INVOKABLE void requestEditorWaveform(qulonglong session, double start, double end);
    SamplerController(SamplerAudioEngine& audio, ControlClock& clock,
                      const QString& storageDirectory, QObject* parent = nullptr);
    ~SamplerController() override;
    int bank() const { return m_bank; }
    int selectedSlot() const { return m_selectedSlot; }
    double gain() const { return m_gain; }
    bool cue() const { return m_cue; }
    int quantize() const { return m_quantize; }
    bool sequencerEnabled() const { return m_sequencerEnabled; }
    int sequencerStep() const { return m_audio.sequencerStep(); }
    double sequencerSwing() const { return m_sequencerSwing; }
    QVariantList sequencerPattern() const;
    QVariantList sequencerSteps() const;
    QVariantList sequencerTracks() const;
    QVariantList sequencerLocks() const;
    QVariantList motionValues() const;
    bool motionRecording() const { return m_audio.motionRecording(); }
    void setMotionRecording(bool recording);
    Q_INVOKABLE QVariantMap stepLock(int pad, int step) const;
    // key: probability (0-100), pitch (-24..24), gate (0-16), ratchet (1-4)
    Q_INVOKABLE void setStepLock(int pad, int step, const QString& key, int value);
    Q_INVOKABLE void clearStepLock(int pad, int step);
    // Knob of the motion sequence (0 FILTER, 1 PITCH, 2 LEVEL). Touched knobs are recorded while REC is on.
    Q_INVOKABLE void setMotionKnob(int param, double value, bool touched);
    Q_INVOKABLE QVariantList motionLane(int param) const;   // 64 values of the shown pattern, -1 = empty
    Q_INVOKABLE void clearMotion(int param = -1);
    // Sound of one pad of the shown bank. key: level (0-1.25), pitch (-12..12 st), pan (-1..1),
    // filter (cutoff 0..1), ftype (0 low-pass, 1 high-pass, 2 band-pass; sets the cutoff fully open),
    // reso (0..1), attack (0..1), decay (0..1), fx (0 off, 1 drive, 2 crush, 3 ring, 4 echo), fxAmount (0..1).
    Q_INVOKABLE QVariantMap partSound(int pad) const;
    Q_INVOKABLE void setPartParam(int pad, const QString& key, double value);
    Q_INVOKABLE void resetPart(int pad);
    QVariantMap selectedPart() const { return partSound(m_selectedSlot); }
    int sequencerLength() const { return m_patternLengths[m_bank]; }
    int sequencerActiveBank() const { return m_audio.sequencerBank(); }
    int sequencerPendingBank() const { return m_audio.sequencerPendingBank(); }
    bool sequencerRunning() const { return m_audio.sequencerRunning(); }
    int sequencerFillEvery() const { return m_fillEvery; }
    int sequencerFillDensity() const { return m_fillDensity; }
    bool sequencerFillActive() const { return m_audio.sequencerFillActive(); }
    int sequencerRoll() const { return m_roll; }
    double internalBpm() const { return m_internalBpm; }
    QString clockSource() const { return m_clockSource; }
    double bpm() const { return m_clock.bpm; }
    QString error() const { return m_error; }
    QVariantList slotList() const;
    QVariantMap fileInfo() const { return m_fileInfo; }
    void setBank(int bank);
    void setSelectedSlot(int index);
    void setGain(double gain);
    void setCue(bool enabled);
    void setQuantize(int beats);
    void setSequencerEnabled(bool enabled);
    void setSequencerSwing(double swing);
    void setSequencerLength(int steps);
    void setInternalBpm(double bpm);
    void setSequencerFillEvery(int bars);
    void setSequencerFillDensity(int density);
    void setSequencerRoll(int steps);
    void attachMidiClock(MidiClockController* midiClock) { m_midiClock = midiClock; }
    void attachDecks(const std::array<DjEngine*, 4>& decks,
                     engine::sync::SyncCoordinator* sync, LinkManager* link);
    Q_INVOKABLE void trigger(int pad);
    // Roll a pad of the shown bank: it is struck again every `beats` beats on the clock until stopRoll().
    Q_INVOKABLE void startRoll(int pad, double beats, bool quantize = true);
    Q_INVOKABLE void stopRoll();
    Q_INVOKABLE void stop(int pad);
    Q_INVOKABLE void stopAll();
    Q_INVOKABLE void clear(int pad);
    Q_INVOKABLE void loadFile(int pad, const QString& path, double startSec = 0,
                             double endSec = -1, double sourceBpm = 0, bool loop = false, bool sync = false,
                             const QString& name = {}, const QString& color = {}, double gain = 1);
    Q_INVOKABLE void captureDeck(int pad, int deck, int beats = 4);
    // Fills the eight pads of the shown bank with the built-in drum synth (0 = 808, 1 = 909). With
    // `withBeat` it also writes a simple house pattern into the sequencer. Replaces the bank's samples.
    Q_INVOKABLE bool loadDrumKit(int kit, bool withBeat);
    Q_INVOKABLE bool bankHasSamples() const;
    Q_INVOKABLE void setSequencerStep(int pad, int step, bool enabled);
    Q_INVOKABLE void clearSequencerPattern();
    Q_INVOKABLE void setSequencerVelocity(int pad, int step, int velocity);
    Q_INVOKABLE void setSequencerMuted(int pad, bool muted);
    Q_INVOKABLE void setSequencerSolo(int pad, bool solo);
    Q_INVOKABLE void copySequencerPattern(int destination);
    Q_INVOKABLE void edit(int pad, const QString& name, const QString& color,
                          double gain, bool loop, bool sync, double bpm,
                          double startSec, double endSec);
    Q_INVOKABLE void probeFile(const QString& path);
    void shutdown();
signals:
    void changed();
    void motionChanged();
    void playbackChanged();
    void previewChanged();
    void editorChanged();
    void editorSourceReady(qulonglong session, const QVariantMap& info);
    void editorWaveformReady(qulonglong session, double start, double end, const QVariantList& peaks);
    void editorFinished(qulonglong session, bool success, const QString& error);
    void fileInfoChanged();
    void partChanged();
private:
    struct Slot {
        QString asset, name, color = "#e0a344", error;
        std::uint64_t pcmBytes = 0;
        double duration = 0, sampleRate = 44100, bpm = 0, gain = 1, start = 0, end = 0;
        bool loop = false, sync = false, loading = false;
        std::uint64_t generation = 0;
        QVariantList waveform;
    };
    struct Loaded {
        std::unique_ptr<SamplerSample> sample;
        QString asset, error;
        double duration = 0, assetDuration = 0;
        QVariantList waveform;
    };
    void load(int index, const QString& path, double start, double end,
              bool imported, Slot desired, std::uint64_t editorSession = 0);
    bool clearSlot(int index);
    void refreshPlayback();
    void editorProbeFinished(std::uint64_t probeGeneration);
    void finishEditorSave(std::uint64_t session, bool success, const QString& error);
    bool validateEditor(std::uint64_t session, const QVariantMap& draft);
    bool validEditor(std::uint64_t session) const;
    void setEditorError(const QString& error);
    bool save();
    void restore();
    void tick();
    void fail(const QString& message);
    void publishSequencerBank(int bank);
    void setSequencerTrackFlag(int pad, bool enabled, bool solo);
    static QString localPath(const QString& path);
    SamplerAudioEngine& m_audio;
    QTimer m_gainSaveTimer;
    SamplerMidiPickup m_midiPickup;
    bool m_applyingMidiGain = false, m_midiGainSeen = false;
    std::array<SamplerAudioEngine::PlaybackSnapshot, 32> m_playbackCache {};
    std::array<int, 32> m_lastStates {};
    double m_lastUiBpm = 0;
    QString m_lastUiClock;
    std::uint64_t m_nextEditorSession = 0, m_editorSession = 0, m_editorGeneration = 0;
    std::uint64_t m_editorProbeGeneration = 0, m_previewGeneration = 0, m_waveGeneration = 0;
    int m_editorSlot = -1;
    QString m_editorSource, m_editorError;
    double m_editorSourceDuration = 0, m_editorSourceRate = 44100;
    bool m_editorSaving = false, m_editorLoading = false, m_previewLoading = false;
    QVariantMap m_editorCapture;
    std::shared_ptr<std::atomic<bool>> m_previewCancel, m_waveCancel;
    std::shared_ptr<std::atomic<std::uint64_t>> m_budget = std::make_shared<std::atomic<std::uint64_t>>(0);
    ControlClock::Registration m_registration;
    QString m_directory, m_error, m_clockSource = "INTERNAL";
    std::array<Slot, 32> m_slots;
    std::array<SamplerPartSound, 32> m_parts;
    QTimer m_partSaveTimer;
    std::array<std::array<std::uint8_t, SamplerAudioEngine::kSequenceSteps>, 32> m_patterns {};
    std::array<std::array<std::uint32_t, SamplerAudioEngine::kSequenceSteps>, 32> m_locks {};
    std::array<bool, SamplerAudioEngine::kMotionParams> m_motionTouched {};
    std::array<int, 4> m_patternLengths {16, 16, 16, 16};
    std::array<std::uint8_t, 4> m_patternMuted {}, m_patternSolo {};
    std::array<DjEngine*, 4> m_decks {};
    engine::sync::SyncCoordinator* m_sync = nullptr;
    LinkManager* m_link = nullptr;
    MidiClockController* m_midiClock = nullptr;
    std::uint64_t m_externalClockGeneration = 0;
    std::vector<QFutureWatcher<std::shared_ptr<Loaded>>*> m_jobs;
    QVariantMap m_fileInfo;
    std::vector<QFutureWatcher<QVariantMap>*> m_probes;
    std::uint64_t m_probeGeneration = 0;
    int m_bank = 0, m_selectedSlot = 0, m_quantize = 1;
    int m_fillEvery = 0, m_fillDensity = 50, m_roll = 0;
    double m_gain = 0.72, m_sequencerSwing = 0, m_internalBpm = 120;
    bool m_sequencerEnabled = false;
    bool m_cue = false, m_stopped = false;
    SamplerBeatClock m_clock;
};
