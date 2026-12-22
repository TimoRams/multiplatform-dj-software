#pragma once

#include <functional>

#include <limits>
#include "deck/DeckCueLoopController.h"
#include "deck/DeckTrackLoader.h"
#include "audio/cache/AudioCacheTypes.h"
#include "app/ControlClock.h"
#include "sync/DeckSync.h"
#include "scratch/ScratchSession.h"
#include "fx/FxTypes.h"
#include "stems/StemsController.h"

#include <QUrl>
#include <QObject>
#include <QPointer>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QHash>
#include <QElapsedTimer>
#include <atomic>
#include <cstdint>
#include <memory>
#include <juce_audio_formats/juce_audio_formats.h>

#include "domain/DomainTypes.h"
#include "waveform/WaveformTypes.h"

class AudioDeviceService;
class AudioPageCache;
class AudioPresentationClock;
class DeckAudioPipeline;
class DeckTransport;
class LibraryDatabase;
class QTimer;
class TrackData;
class WaveformAnalyzer;
class AnalyzerResultMailbox;
class CoverArtProvider;
namespace analysis::vocal { struct StemSource; }
namespace brockdj::stems { struct StemJobStatus; struct StemWaveformOverlay; }
class LibraryCoverService;
namespace engine::sync {
class SyncCoordinator;
}
namespace engine::scratch {
class RealtimeScratchInput;
}

class DjEngine : public QObject
{
    Q_OBJECT
    Q_PROPERTY(float progress READ getProgress NOTIFY progressChanged)
    Q_PROPERTY(bool isPlaying READ isPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool scrubbing READ isScrubbing NOTIFY scrubbingChanged)
    Q_PROPERTY(bool vinylJogEnabled READ vinylJogEnabled WRITE setVinylJogEnabled NOTIFY vinylJogEnabledChanged)
    Q_PROPERTY(bool scratchVisualActive READ isScratchVisualActive NOTIFY scrubbingChanged)
    Q_PROPERTY(bool isReverse READ isReverse NOTIFY reverseChanged)
    Q_PROPERTY(bool keylock READ keylock WRITE setKeylock NOTIFY keylockChanged)
    Q_PROPERTY(double keySemitoneOffset READ keySemitoneOffset WRITE setKeySemitoneOffset NOTIFY keySemitoneOffsetChanged)
    Q_PROPERTY(double tempoPercent READ getTempoPercent WRITE setTempoPercent NOTIFY tempoChanged)
    Q_PROPERTY(double tempoRangePercent READ tempoRangePercent WRITE setTempoRangePercent NOTIFY tempoRangeChanged)
    Q_PROPERTY(double currentBpm READ getCurrentBpm NOTIFY currentBpmChanged)
    Q_PROPERTY(double tempoRatio READ getTempoRatio NOTIFY tempoChanged)
    Q_PROPERTY(TrackData* trackData READ getTrackData CONSTANT)
    Q_PROPERTY(double quantizeBeats READ quantizeBeats WRITE setQuantizeBeats NOTIFY quantizeBeatsChanged)
    Q_PROPERTY(bool quantizeEnabled READ quantizeEnabled WRITE setQuantizeEnabled NOTIFY quantizeEnabledChanged)
    Q_PROPERTY(bool syncEnabled READ syncEnabled WRITE setSyncEnabled NOTIFY syncChanged)
    Q_PROPERTY(bool syncMaster READ isSyncMaster NOTIFY syncMasterChanged)
    Q_PROPERTY(bool loopActive READ audibleLoopActive NOTIFY loopChanged)
    Q_PROPERTY(bool loopInSet READ loopInSet NOTIFY loopChanged)
    Q_PROPERTY(double loopLengthBeats READ loopLengthBeats NOTIFY loopChanged)
    Q_PROPERTY(double loopInPosition READ loopInPosition NOTIFY loopChanged)
    Q_PROPERTY(double loopOutPosition READ loopOutPosition NOTIFY loopChanged)
    Q_PROPERTY(double loopPreviewOutPosition READ loopPreviewOutPosition NOTIFY progressChanged)
    Q_PROPERTY(bool slipActive READ slipActive NOTIFY slipChanged)
    Q_PROPERTY(bool slipPreviewActive READ slipPreviewActive NOTIFY slipPreviewChanged)
    Q_PROPERTY(bool seekPreviewActive READ seekPreviewActive NOTIFY seekPreviewChanged)
    Q_PROPERTY(double seekPreviewPosition READ seekPreviewPosition NOTIFY seekPreviewChanged)
    Q_PROPERTY(double beatJumpBeats READ beatJumpBeats WRITE setBeatJumpBeats NOTIFY beatJumpBeatsChanged)

    Q_PROPERTY(QString trackTitle   READ trackTitle   NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackArtist  READ trackArtist  NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackAlbum   READ trackAlbum   NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackNumber  READ trackNumber  NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackKey     READ trackKey     NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackDuration READ trackDuration NOTIFY trackMetadataChanged)
    Q_PROPERTY(double trackDurationSec READ trackDurationSec NOTIFY trackMetadataChanged)
    Q_PROPERTY(bool    hasTrack     READ hasTrack     NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString trackFilePath READ trackFilePath NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString coverArtUrl  READ coverArtUrl  NOTIFY trackMetadataChanged)
    Q_PROPERTY(bool    hasCoverArt  READ hasCoverArt  NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString analysisReloadNotice READ analysisReloadNotice NOTIFY analysisReloadNoticeChanged)
    Q_PROPERTY(QString trackLoadError READ trackLoadError NOTIFY trackLoadErrorChanged)
    Q_PROPERTY(QVariantList currentSegments READ currentSegments NOTIFY segmentsChanged)
    Q_PROPERTY(QVariantList memoryCues READ memoryCues NOTIFY memoryCuesChanged)
    Q_PROPERTY(QString usbEditStatus READ usbEditStatus NOTIFY usbEditStateChanged)
    Q_PROPERTY(bool usbEditsPending READ usbEditsPending NOTIFY usbEditStateChanged)
    Q_PROPERTY(bool externalGridShiftAllowed READ externalGridShiftAllowed NOTIFY usbEditStateChanged)
    Q_PROPERTY(QString externalGridEditMessage READ externalGridEditMessage NOTIFY usbEditStateChanged)
    Q_PROPERTY(bool readOnlyExternalTrack READ readOnlyExternalTrack NOTIFY trackMetadataChanged)
    Q_PROPERTY(QString externalSourceId READ externalSourceId NOTIFY trackMetadataChanged)
    Q_PROPERTY(double externalCacheProgress READ externalCacheProgress NOTIFY externalCacheProgressChanged)
    Q_PROPERTY(bool externalCacheReady READ externalCacheReady NOTIFY externalCacheProgressChanged)
    Q_PROPERTY(QString usbRemovalNotice READ usbRemovalNotice NOTIFY usbRemovalNoticeChanged)
    Q_PROPERTY(QString usbPathRecovery READ usbPathRecovery NOTIFY trackMetadataChanged)

    Q_PROPERTY(double waveformPointsPerSecond READ waveformPointsPerSecond CONSTANT)
    Q_PROPERTY(double preRollSeconds READ getPreRollSeconds CONSTANT)

    Q_PROPERTY(double pixelsPerSecond READ pixelsPerSecond WRITE setPixelsPerSecond NOTIFY pixelsPerSecondChanged)

    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(double trim READ trim WRITE setTrim NOTIFY trimChanged)
    Q_PROPERTY(double eqHigh READ eqHigh WRITE setEqHigh NOTIFY eqHighChanged)
    Q_PROPERTY(double eqMid READ eqMid WRITE setEqMid NOTIFY eqMidChanged)
    Q_PROPERTY(double eqLow READ eqLow WRITE setEqLow NOTIFY eqLowChanged)
    Q_PROPERTY(double filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(bool polarityInverted READ polarityInverted WRITE setPolarityInverted NOTIFY polarityInvertedChanged)
    Q_PROPERTY(bool cueEnabled READ cueEnabled WRITE setCueEnabled NOTIFY cueEnabledChanged)
    // 0 unknown, 1 this computer, 2 another source (other USB port or line).
    Q_PROPERTY(int inputOwnership READ inputOwnership NOTIFY inputOwnershipChanged)
    Q_PROPERTY(bool inputExternal READ inputExternal NOTIFY inputOwnershipChanged)
    Q_PROPERTY(bool masterCueEnabled READ masterCueEnabled WRITE setMasterCueEnabled NOTIFY masterCueEnabledChanged)
    Q_PROPERTY(double headphoneMix READ headphoneMix WRITE setHeadphoneMix NOTIFY headphoneMixChanged)

    Q_PROPERTY(float vuLevelL READ vuLevelL NOTIFY vuLevelChanged)
    Q_PROPERTY(float vuLevelR READ vuLevelR NOTIFY vuLevelChanged)
    Q_PROPERTY(float preFaderVuLevelL READ preFaderVuLevelL NOTIFY vuLevelChanged)
    Q_PROPERTY(float preFaderVuLevelR READ preFaderVuLevelR NOTIFY vuLevelChanged)
    Q_PROPERTY(float masterVuLevelL READ masterVuLevelL NOTIFY vuLevelChanged)
    Q_PROPERTY(float masterVuLevelR READ masterVuLevelR NOTIFY vuLevelChanged)
    Q_PROPERTY(bool clipDetected READ clipDetected NOTIFY vuLevelChanged)
    Q_PROPERTY(bool onAir READ onAir NOTIFY onAirChanged)
    
    Q_PROPERTY(float gainReduction READ gainReduction NOTIFY gainReductionChanged)
    Q_PROPERTY(QVariantList hotCues READ hotCues NOTIFY hotCuesChanged)
    Q_PROPERTY(QVariantList savedLoops READ savedLoops NOTIFY savedLoopsChanged)
    Q_PROPERTY(bool beatgridLocked READ beatgridLocked WRITE setBeatgridLocked NOTIFY beatgridLockedChanged)
    Q_PROPERTY(double mainCueSec READ mainCueSec NOTIFY mainCueChanged)
    Q_PROPERTY(QString lastAudioDeviceError READ lastAudioDeviceError NOTIFY audioDeviceErrorChanged)
    Q_PROPERTY(QString audioDeviceFallbackMessage READ audioDeviceFallbackMessage NOTIFY audioDeviceFallbackChanged)
    Q_PROPERTY(bool vinylBrakeActive READ isVinylBrakeActive NOTIFY vinylBrakeChanged)
    Q_PROPERTY(bool echoOutActive    READ isEchoOutActive    NOTIFY echoOutChanged)
    Q_PROPERTY(bool backspinActive   READ isBackspinActive   NOTIFY backspinChanged)
    Q_PROPERTY(bool rollOutActive    READ isRollOutActive    NOTIFY rollOutChanged)
    // Real-time stems: 0 idle, 1 queued, 2 separating, 3 ready, 4 failed.
    Q_PROPERTY(int stemsState READ stemsState NOTIFY stemsStateChanged)
    Q_PROPERTY(double stemsProgress READ stemsProgress NOTIFY stemsStateChanged)
    Q_PROPERTY(bool stemsCached READ stemsCached NOTIFY stemsStateChanged)
    Q_PROPERTY(bool stemsPlayheadReady READ stemsPlayheadReady NOTIFY stemsStateChanged)
    Q_PROPERTY(QString stemsError READ stemsError NOTIFY stemsStateChanged)
    // Gains in order VOCALS, MELODY, BASS, DRUMS (0..1).
    Q_PROPERTY(QVariantList stemGains READ stemGains NOTIFY stemGainsChanged)
    Q_PROPERTY(QVariantList stemEffects READ stemEffects NOTIFY stemGainsChanged)

public:
    static constexpr double WAVEFORM_POINTS_PER_SECOND = TrackData::WAVEFORM_POINTS_PER_SECOND;
    // Silent pre-roll zone before track start (t=0): waveform/beatgrid extends backward,
    // audio output is silence (JUCE transport stays at 0 during pre-roll).
    static constexpr double PRE_ROLL_SECONDS = TransportLimits::kPreRollSeconds;
    /** Stop Qt timers and waveform analysis before QML / MIDI teardown. */
    void prepareForShutdown();
    /** Detach file readers from scratch/transport; call after audio device is closed. */
    void releaseTransportReaders();

    explicit DjEngine(AudioDeviceService& audioDeviceService, AudioPageCache& audioPageCache,
                      DeckAudioPipeline& audioPipeline,
                      ControlClock& controlClock,
                      engine::sync::SyncCoordinator& syncCoordinator, int deckIndex,
                      QObject* parent = nullptr);
    ~DjEngine() override;
    void setBackgroundOptimizationEnabled(bool enabled) noexcept;
    void setRealtimeScratchInput(
        std::shared_ptr<engine::scratch::RealtimeScratchInput> input) noexcept;

    [[nodiscard]] float getProgress() const;
    [[nodiscard]] Q_INVOKABLE float getDuration() const;
    [[nodiscard]] Q_INVOKABLE double getPreRollSeconds() const;
    [[nodiscard]] double getPosition() const;
    // Latency-compensated position in seconds, used by the waveform renderer.
    [[nodiscard]] double getVisualPosition() const;
    // QML-safe access to the interpolated visual playhead.
    [[nodiscard]] Q_INVOKABLE double getVisualPositionQml() const;
    [[nodiscard]] double getSlipPreviewPosition() const noexcept;
    // Lock-free atomic read of the playhead position (seconds).
    // Called from QML FrameAnimation every VSync frame — must be wait-free.
    [[nodiscard]] Q_INVOKABLE double getPlayheadPositionAtomic() const;
    // Address of that same atomic. A consumer running on its own thread — the
    // controller display feed — reads the position through this rather than
    // calling into the engine, so it depends on no engine invariant and on no
    // Qt thread affinity. The cell lives as long as the deck does.
    [[nodiscard]] const std::atomic<double>* audioPlayheadSink() const noexcept;
    [[nodiscard]] const AudioPresentationClock* displayPresentationClock() const noexcept;
    [[nodiscard]] std::uint64_t displayTrackGeneration() const noexcept;
    // Seconds by which the rendered playhead runs ahead of what is audible.
    // Anything showing a position to a person has to subtract it; the atomic
    // above is the render cursor, not the ear's.
    [[nodiscard]] double visualLatencyCompensationSeconds() const noexcept
    {
        return static_cast<double>(
            m_visualLatencyCompensationSeconds.load(std::memory_order_relaxed));
    }
    [[nodiscard]] bool isPlaying() const;
    [[nodiscard]] bool isScrubbing() const { return m_scratch.scrubbing(); }
    [[nodiscard]] bool isScratchReleaseActive() const { return m_scratch.releaseGlide(); }
    [[nodiscard]] Q_INVOKABLE bool isScratchVisualActive() const {
        return m_scratch.scrubbing() || m_scratch.releaseGlide();
    }

    [[nodiscard]] double pixelsPerSecond() const { return m_pixelsPerSecond; }
    // During Qt Quick sync the GUI thread is blocked. Copy the generation
    // token there and retain only guarded pages in asynchronous tile work.
    [[nodiscard]] AudioCacheHandle waveformAudioHandle() const noexcept { return m_loadedAudioCacheHandle; }
    [[nodiscard]] AudioPageCache& waveformAudioCache() const noexcept { return m_audioPageCache; }
    [[nodiscard]] double waveformPointsPerSecond() const { return WAVEFORM_POINTS_PER_SECOND; }

    // Scratch: bridge PD physics + Hermite pull. Waveform/turntable → setScrubPosition; MIDI → scratchBySeconds.
    Q_INVOKABLE void pauseForScrub(double anchorPositionSec = std::numeric_limits<double>::quiet_NaN());
    Q_INVOKABLE void scratchBySeconds(double deltaSeconds, bool vinylOneToOnePosition = false);
    void scratchBySecondsTimed(double deltaSeconds,
                               double eventIntervalSeconds,
                               double measuredRate
                                   = std::numeric_limits<double>::quiet_NaN());
    Q_INVOKABLE void setScrubPosition(double positionSeconds);
    [[nodiscard]] Q_INVOKABLE double platterAngleDegrees() const;
    Q_INVOKABLE void resumeAfterScrub();
    Q_INVOKABLE void applyScratchReleaseJog(double deltaSeconds);
    Q_INVOKABLE void finishScrubWithoutInertia();
    [[nodiscard]] bool vinylJogEnabled() const noexcept { return m_vinylJogEnabled; }
    void setVinylJogEnabled(bool enabled);
    Q_INVOKABLE void jogFrameBySeconds(double deltaSeconds);
    [[nodiscard]] bool jogFrameCueActive() const noexcept { return m_frameCueCursor >= 0.0; }
    void stopFrameCue();
    // Hardware release path: signed normalized speed, where 1.0 is track speed.
    void requestScratchRelease(double normalizedReleaseSpeed, bool allowInertia = true);
    void submitScratchReleaseSpeed(double normalizedReleaseSpeed);
    // Outer-rim jog nudge: temporarily speeds up/slows down playback without entering scratch mode.
    Q_INVOKABLE void applyJogNudge(double signedTicks, double eventTimestampSeconds = 0.0);
    [[nodiscard]] bool slipPreviewActive() const;
    [[nodiscard]] bool seekPreviewActive() const noexcept { return m_seekPreviewActive; }
    [[nodiscard]] double seekPreviewPosition() const noexcept { return m_seekPreviewPosition; }
    Q_INVOKABLE void beginSeekPreview(float progress);
    Q_INVOKABLE void updateSeekPreview(float progress);
    Q_INVOKABLE void commitSeekPreview();
    Q_INVOKABLE void cancelSeekPreview();

    // Manual beat-grid correction: rebuilds the BeatMarker array so that the
    // current playhead position becomes beat 1 / bar 1.  Emits beatgridChanged
    // via TrackData, which the waveform renderer picks up automatically.
    Q_INVOKABLE void setDownbeatAtCurrentPosition();
    Q_INVOKABLE void setDownbeatAtPosition(double anchorSec);
    Q_INVOKABLE void nudgeBeatgridMs(double milliseconds);
    Q_INVOKABLE void nudgeBeatgridBeats(double beats);

    // Half-time / double-time correction.
    // Finds the nearest existing downbeat to the current playhead as a stable
    // anchor, doubles/halves the stored BPM, then rebuilds the grid from there.
    Q_INVOKABLE void doubleBpm();
    Q_INVOKABLE void halveBpm();

    // Beatgrid-aligned loop controls
    Q_INVOKABLE void setLoopIn();
    Q_INVOKABLE void setLoopOut();
    Q_INVOKABLE void setLoop4Beats();
    Q_INVOKABLE void toggleLoop4Beats();
    Q_INVOKABLE void toggleLoopThreeQuarter();
    // BEAT LOOP pads: an N-beat loop from the (quantized) playhead. Pressing
    // the length that is already looping exits it; another length keeps the
    // loop-in point and resizes the loop.
    Q_INVOKABLE void setBeatLoop(double beats);
    // SLIP LOOP / loop roll: holds an N-beat loop with slip engaged while the
    // pad is held; on release playback resumes where it would have been.
    Q_INVOKABLE void beginSlipLoop(double beats);
    Q_INVOKABLE void endSlipLoop();
    [[nodiscard]] bool slipLoopActive() const { return m_slipLoopActive; }
    Q_INVOKABLE void halveLoopLength();
    Q_INVOKABLE void doubleLoopLength();
    Q_INVOKABLE void clearLoop();
    Q_INVOKABLE bool testEmergencyLoop();
    Q_INVOKABLE bool saveHotCueBank(int bank);
    Q_INVOKABLE bool recallHotCueBank(int bank);
    Q_INVOKABLE bool pressGateCuePad(int index);
    Q_INVOKABLE void releaseGateCuePad(int index);
    Q_INVOKABLE bool latchGateCue();
    Q_INVOKABLE void pressHotCuePad(int index);
    Q_INVOKABLE void releaseHotCuePad(int index);
    Q_INVOKABLE bool beginSlipHotCue(int index);
    Q_INVOKABLE void endSlipHotCue(int index);
    Q_PROPERTY(bool emergencyLoopActive READ emergencyLoopActive NOTIFY loopChanged)
    bool emergencyLoopActive() const { return m_emergencyLoop && loopActive(); }
    Q_INVOKABLE void deactivateLoop();
    Q_INVOKABLE void reactivateLoop();
    Q_INVOKABLE void beatJump(double beats);
    [[nodiscard]] double beatJumpBeats() const noexcept { return m_beatJumpBeats; }
    Q_INVOKABLE void setBeatJumpBeats(double beats);
    void beginFastSearch();
    void fastSearchBySeconds(double deltaSeconds);
    void endFastSearch();
    [[nodiscard]] bool fastSearchActive() const noexcept
    { return m_fastSearchActive.load(std::memory_order_acquire); }

    Q_INVOKABLE void ejectTrack();

    // Per-deck output channel assignment (1-indexed first channel of the stereo pair).
    // DeckA defaults to masterFirstChannel; DeckB is set to masterFirstChannel+2.
    Q_INVOKABLE void setOutputFirstChannel(int firstChannel);

    // Master volume + anti-clip (global, shared across all decks)
    Q_INVOKABLE void setMasterVolume(float v);
    Q_INVOKABLE void setAntiClip(bool enabled);
    [[nodiscard]] Q_INVOKABLE double totalLatencyMs() const;
    [[nodiscard]] Q_INVOKABLE QVariantList latencyBreakdown() const;
    [[nodiscard]] Q_INVOKABLE QVariantMap audioPerformanceStats() const;
    Q_INVOKABLE void triggerHotCue(int index);
    Q_INVOKABLE void storeHotCue(int index);
    Q_INVOKABLE void clearHotCue(int index);
    // Unified cue pad: hot cue or loop cue on the same 8 pads.
    Q_INVOKABLE void triggerCuePad(int index);
    Q_INVOKABLE void storeCuePad(int index);
    Q_INVOKABLE void clearCuePad(int index);
    [[nodiscard]] Q_INVOKABLE bool hasStorableLoopRegion() const;
    [[nodiscard]] Q_INVOKABLE bool isLoopCuePad(int index) const;
    Q_INVOKABLE void setHotCueColor(int index, const QString& colorHex);
    Q_INVOKABLE void editCuePad(int index, const QString& label, const QString& colorHex);
    Q_INVOKABLE void storeMemoryCue(const QString& label = {});
    Q_INVOKABLE void renameMemoryCue(int index, const QString& label);
    Q_INVOKABLE void deleteMemoryCue(int index);
    Q_INVOKABLE void recallMemoryCue(int index);
    Q_INVOKABLE void jumpMemoryCue(int direction);
    Q_INVOKABLE void setSavedLoopArmed(int index, bool armed);
    Q_INVOKABLE void triggerSavedLoop(int index);
    Q_INVOKABLE void storeSavedLoop(int index);
    Q_INVOKABLE void clearSavedLoop(int index);
    Q_INVOKABLE void cueButtonPress();
    Q_INVOKABLE void cueButtonRelease();

    // ── PAD FX ────────────────────────────────────────────────────────────────
    // Applies a named effect to the PAD FX slot (independent of the FX bar).
    // effectName: "Echo"|"Reverb"|"Roll"|"Flanger"|"Filter"|"Phaser"|"Bitcrusher"|"SlipRoll"|"Trans"
    Q_INVOKABLE void setPadFx(const QString& effectName, float wet = 1.0f);
    Q_INVOKABLE void clearPadFx();

    // ── Vinyl Brake ───────────────────────────────────────────────────────────
    Q_INVOKABLE void startVinylBrake();
    Q_INVOKABLE void stopVinylBrake();
    [[nodiscard]] bool isVinylBrakeActive() const { return m_vinylBrakeActive; }

    // ── Echo Out ──────────────────────────────────────────────────────────────
    Q_INVOKABLE void startEchoOut();
    Q_INVOKABLE void stopEchoOut();
    [[nodiscard]] bool isEchoOutActive() const { return m_echoOutActive; }

    // ── Backspin ──────────────────────────────────────────────────────────────
    Q_INVOKABLE void startBackspin();
    Q_INVOKABLE void stopBackspin();
    [[nodiscard]] bool isBackspinActive() const { return m_backspinActive; }

    // ── Roll Out ──────────────────────────────────────────────────────────────
    Q_INVOKABLE void startRollOut();
    Q_INVOKABLE void stopRollOut();
    [[nodiscard]] bool isRollOutActive() const { return m_rollOutActive; }
    [[nodiscard]] TrackData* getTrackData() const;
    void beginWaveformReanalysis(const QString& filePath);
    void finishWaveformReanalysis(const QString& filePath);
    void onLibraryAnalysisStored(const QString& trackId);

    [[nodiscard]] QString trackTitle()    const { return m_trackTitle; }
    [[nodiscard]] QString trackArtist()   const { return m_trackArtist; }
    [[nodiscard]] QString trackAlbum()    const { return m_trackAlbum; }
    [[nodiscard]] QString trackNumber()   const { return m_trackNumber; }
    [[nodiscard]] QString trackKey()      const { return m_trackKey; }
    [[nodiscard]] QString trackDuration() const { return m_trackDuration; }
    [[nodiscard]] double  trackDurationSec() const;
    [[nodiscard]] bool    hasTrack()      const { return m_hasTrack; }
    [[nodiscard]] QString localTrackId() const { return m_currentTrackId; }
    [[nodiscard]] QString trackFilePath() const { return m_trackFilePath; }
    [[nodiscard]] quint64 trackLoadGeneration() const { return m_trackLoader.currentGeneration(); }
    [[nodiscard]] QString externalTrackIdentity() const
    { return m_readOnlyExternalTrack ? m_performanceKey.mid(9) : QString{}; }
    [[nodiscard]] bool polarityInverted() const { return m_polarityInverted; }
    [[nodiscard]] QString coverArtUrl()   const { return m_coverArtUrl; }
    [[nodiscard]] bool    hasCoverArt()   const { return m_hasCoverArt; }
    [[nodiscard]] QImage  currentCoverImage() const;
    [[nodiscard]] QVariantList currentSegments() const { return m_currentSegments; }
    [[nodiscard]] QVariantList memoryCues() const { return m_memoryCues; }
    [[nodiscard]] QString usbEditStatus() const { return m_usbEditStatus; }
    [[nodiscard]] bool usbEditsPending() const { return m_usbEditsPending; }
    [[nodiscard]] bool externalGridShiftAllowed() const;
    [[nodiscard]] QString externalGridEditMessage() const;
    void refreshUsbEditAccess();
    void acceptUsbEditResult(const QString& session, quint64 sequence, bool success, const QString& message);
    [[nodiscard]] bool readOnlyExternalTrack() const { return m_readOnlyExternalTrack; }
    [[nodiscard]] QString externalSourceId() const { return m_externalSourceId; }
    [[nodiscard]] double externalCacheProgress() const { return m_externalCacheProgress; }
    [[nodiscard]] bool externalCacheReady() const { return m_externalCacheReady; }
    [[nodiscard]] QString usbRemovalNotice() const { return m_usbRemovalNotice; }
    [[nodiscard]] QString usbPathRecovery() const { return m_usbPathRecovery; }
    std::optional<QString> prepareUsbEject(const QString& sourceId);
    void finishUsbEjectPreparation(const QString& sourceId);
    [[nodiscard]] double  getTempoPercent() const { return m_tempoPercent; }
    [[nodiscard]] double  tempoRangePercent() const { return m_tempoRangePercent; }
    // Beat phase: 0.0 = on the beat, 0.5 = halfway between beats, approaches 1.0 just before the next beat.
    // What sync sees of this deck right now (audible position, beat/bar phase, latency).
    [[nodiscard]] engine::sync::DeckSyncInputSnapshot sampleSyncInput() const { return buildSyncInputSnapshot(); }
    [[nodiscard]] Q_INVOKABLE double getBeatPhase() const;
    [[nodiscard]] Q_INVOKABLE double visualBeatPhase() const;
    // Bar phase: 0.0 = on the downbeat ("the 1"), 0.25/0.5/0.75 = beats 2/3/4 of
    // the bar. Anchored to downbeat markers so sync can arrange grids bar-aligned.
    [[nodiscard]] Q_INVOKABLE double getBarPhase() const;
    [[nodiscard]] Q_INVOKABLE double getBeatPosition() const;
    [[nodiscard]] Q_INVOKABLE QVariantMap beatDisplayInfo() const;
    // Returns the local grid BPM multiplied by the current tempo ratio.
    // Shows 0.0 until BPM analysis is complete.
    [[nodiscard]] double getCurrentBpm() const;
    // Speed multiplier for the waveform renderer (e.g. 1.08 at +8%).
    [[nodiscard]] double  getTempoRatio()   const { return 1.0 + m_tempoPercent / 100.0; }

    [[nodiscard]] bool keylock() const { return m_keylock; }

    // Mixer Getters
    [[nodiscard]] double volume() const { return m_volume; }
    [[nodiscard]] double trim() const { return m_trim; }
    [[nodiscard]] double eqHigh() const { return m_eqHigh; }
    [[nodiscard]] double eqMid() const { return m_eqMid; }
    [[nodiscard]] double eqLow() const { return m_eqLow; }
    [[nodiscard]] double filter() const { return m_filter; }
    [[nodiscard]] bool cueEnabled() const;
    [[nodiscard]] bool masterCueEnabled() const;
    [[nodiscard]] double headphoneMix() const;
    [[nodiscard]] bool quantizeEnabled() const { return m_quantizeEnabled; }
    [[nodiscard]] bool syncEnabled() const { return m_syncController->snapshot().syncEnabled; }
    [[nodiscard]] bool isSyncMaster() const { return m_syncController->snapshot().isMaster; }
    [[nodiscard]] bool loopActive() const { return m_cueLoopController.activeLoop().active; }
    [[nodiscard]] bool audibleLoopActive() const noexcept;
    [[nodiscard]] bool loopInSet() const { return m_cueLoopController.activeLoop().inSet; }
    [[nodiscard]] double loopLengthBeats() const { return m_cueLoopController.activeLoop().lengthBeats; }
    [[nodiscard]] double loopInPosition() const { return m_cueLoopController.activeLoop().inSec; }
    [[nodiscard]] double loopOutPosition() const { return m_cueLoopController.activeLoop().outSec; }
    [[nodiscard]] double loopPreviewOutPosition() const;

    // VU meter getters — read atomic peaks from the audio thread
    [[nodiscard]] float vuLevelL() const;
    [[nodiscard]] float vuLevelR() const;
    [[nodiscard]] float takePreFaderFeedbackPeak() noexcept;
    [[nodiscard]] float preFaderVuLevelL() const;
    [[nodiscard]] float preFaderVuLevelR() const;
    [[nodiscard]] float masterVuLevelL() const;
    [[nodiscard]] float masterVuLevelR() const;
    [[nodiscard]] bool clipDetected() const;
    [[nodiscard]] bool onAir() const;
    [[nodiscard]] float gainReduction() const;

    // Explicit bootstrap boundary; AudioEngine stores only this audio endpoint.
    [[nodiscard]] DeckAudioPipeline& audioEndpoint() const noexcept;
    [[nodiscard]] QVariantList hotCues() const;
    [[nodiscard]] QVariantList savedLoops() const;
    [[nodiscard]] bool beatgridLocked() const;
    void setBeatgridLocked(bool locked);
    [[nodiscard]] double mainCueSec() const { return m_cueLoopController.mainCue().positionSec; }
    [[nodiscard]] QString lastAudioDeviceError() const;
    [[nodiscard]] QString audioDeviceFallbackMessage() const;
    [[nodiscard]] QString analysisReloadNotice() const
    { return m_analysisReloadRequired ? tr("Neue Analyse · Track neu laden") : QString(); }
    [[nodiscard]] QString trackLoadError() const { return m_trackLoadError; }
    void reportTrackLoadError(const QString& message);

    void setCoverArtProvider(CoverArtProvider* provider, const QString& deckId);
    void setLibraryCoverService(LibraryCoverService* service);
    void setLibraryDatabase(LibraryDatabase* db);

public slots:
    void loadTrack(const QString& rawPath);
    Q_INVOKABLE void loadExternalTrack(const QVariantMap& request);
    Q_INVOKABLE void externalSourceUnavailable(const QString& sourceId);
    Q_INVOKABLE void ejectExternalSource(const QString& sourceId);
    void togglePlay();
    void setLibraryPlayback(bool enabled);
    Q_INVOKABLE QString localPathForDrop(const QUrl& url) const;
    void setPosition(float progress);
    void setTempoPercent(double percent);
    Q_INVOKABLE void setTempoRangePercent(double percent);
    Q_INVOKABLE void setManualBpm(double bpm);
    Q_INVOKABLE bool applyAudioDeviceSettings(int sampleRate, int bufferSize);
    Q_INVOKABLE bool applyAudioDeviceSettings(const QString& deviceType,
                                              const QString& outputDevice,
                                              int sampleRate,
                                              int bufferSize,
                                              int masterFirstChannel = 1,
                                              int headphonesFirstChannel = -1,
                                              int boothFirstChannel = -1);
    Q_INVOKABLE QStringList getAvailableAudioDeviceTypes() const;
    Q_INVOKABLE QStringList getAvailableAudioOutputDevices(const QString& deviceType = QString()) const;
    Q_INVOKABLE QStringList getAvailableOutputChannelPairs(const QString& deviceType = QString(),
                                                           const QString& outputDevice = QString()) const;
    Q_INVOKABLE QString getCurrentAudioDeviceType() const;
    Q_INVOKABLE QString getCurrentAudioOutputDevice() const;
    Q_INVOKABLE int getCurrentAudioSampleRate() const;
    Q_INVOKABLE int getCurrentAudioBufferSize() const;
    Q_INVOKABLE bool isJackServerRunning() const;
    Q_INVOKABLE QString jackServerStatus() const;
    
    // Playback control
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    
    // Mixer Setters
    void setVolume(double value);
    void setTrim(double value);
    void setEqHigh(double value);
    void setEqMid(double value);
    void setEqLow(double value);
    void setFilter(double value);
    // Real-time audio path: update DSP without NOTIFY signals (knob drag / fader).
    void applyVolume(double value);
    void applyTrim(double value);
    void applyEqHigh(double value);
    void applyEqMid(double value);
    void applyEqLow(double value);
    void applyFilter(double value);
    void applyPolarityInverted(bool inverted);
    void setPolarityInverted(bool inverted);
    void setCueEnabled(bool value);
    // External ownership pauses the deck, silences its master/cue contribution
    // and refuses further play requests until ownership returns or is unknown.
    void setInputOwnership(int ownership);
    [[nodiscard]] int inputOwnership() const noexcept { return m_inputOwnership; }
    [[nodiscard]] bool inputExternal() const noexcept { return m_inputOwnership == 2; }
public:
    // A BROCKDJ Link remote only mirrors another computer's decks: it never starts playback.
    // Loading and positioning (the mirror) stay possible.
    void setLinkPlaybackBlocked(bool blocked);
    // On such a computer the user-facing transport, cue, pad and loop actions are not
    // executed here: the sink hands (deck index, action name, argument) to the audio computer.
    // Returns true when the action was taken over.
    using LinkActionSink = std::function<bool(int deckIndex, const char* action, double value)>;
    void setLinkActionSink(LinkActionSink sink) { m_linkActionSink = std::move(sink); }
    bool forwardLinkAction(const char* action, double value = 0.0)
    {
        return m_linkActionSink && m_linkActionSink(m_deckIndex, action, value);
    }
    // A load requested here (library, drop, controller) goes to the audio computer instead. The
    // mirror that shows that computer's deck loads for real and says so with setLinkMirrorLoading().
    using LinkLoadSink = std::function<bool(int deckIndex, const QString& path)>;
    void setLinkLoadSink(LinkLoadSink sink) { m_linkLoadSink = std::move(sink); }
    void setLinkMirrorLoading(bool on) noexcept { m_linkMirrorLoading = on; }
    // The mirror of the audio computer's deck may start playback (silently) although users cannot.
    void setLinkMirrorPlaying(bool on) noexcept { m_linkMirrorPlaying = on; }
    bool forwardLinkLoad(const QString& path)
    {
        return m_linkLoadSink && !m_linkMirrorLoading && !path.isEmpty() && m_linkLoadSink(m_deckIndex, path);
    }
    // For the on-screen controls that cannot be intercepted inside the engine (sync, tempo, reverse).
    Q_INVOKABLE bool remoteAction(const QString& action, double value = 0.0)
    {
        const QByteArray name = action.toUtf8();
        return forwardLinkAction(name.constData(), value);
    }
    [[nodiscard]] bool linkPlaybackBlocked() const noexcept { return m_linkPlaybackBlocked; }
public slots:
    Q_INVOKABLE void setMasterCueEnabled(bool value);
    Q_INVOKABLE void setHeadphoneMix(double value);
    void setQuantizeEnabled(bool enabled);
    double quantizeBeats() const noexcept { return m_quantizeBeats; }
    void setQuantizeBeats(double beats);
    void setSyncEnabled(bool enabled);
    Q_INVOKABLE void makeSyncMaster();
    // Re-aligns the beat phase with the sync master using a tempo nudge (no seek).
    // Intended for "press SYNC again while already synced" — turns off nothing.
    Q_INVOKABLE void reSync();
    void setKeylock(bool value);

    // Key Shift: a manual pitch offset in semitones, applied on top of
    // whatever pitch the current tempo produces, independent of the keylock
    // toggle. Absolute, not additive — setting it again replaces the offset.
    [[nodiscard]] double keySemitoneOffset() const { return m_keySemitoneOffset; }
    Q_INVOKABLE void setKeySemitoneOffset(double semitones);
    // Pitch the deck currently applies to its track (Key Shift + varispeed).
    [[nodiscard]] double audiblePitchSemitones() const;
    // KEY SYNC: engages keylock and sets the smallest Key Shift that makes
    // this deck harmonically compatible with `target`. Returns false (and
    // changes nothing) when either key is unknown.
    Q_INVOKABLE bool syncKeyTo(DjEngine* target);
    // INSTANT DOUBLES: loads `source`'s track and, once loaded, mirrors its
    // playhead, tempo, keylock, Key Shift and play state. Returns false when
    // the load could not start (no source track, load lock, same deck).
    Q_INVOKABLE bool instantDoubleFrom(DjEngine* source);

    // STEMS (Serato-style VOCALS / MELODY / BASS / DRUMS). Separation runs in
    // the background from the playhead forward; parts not separated yet play
    // unchanged.
    void attachStemsController(StemsController* controller);
    [[nodiscard]] int stemsState() const { return m_stemsState; }
    [[nodiscard]] double stemsProgress() const { return m_stemsProgress; }
    [[nodiscard]] bool stemsCached() const { return m_stemsCached; }
    [[nodiscard]] bool stemsPlayheadReady() const { return m_stemsPlayheadReady; }
    [[nodiscard]] QString stemsError() const { return m_stemsError; }
    [[nodiscard]] QVariantList stemGains() const;
    [[nodiscard]] QVariantList stemEffects() const;
    Q_INVOKABLE void toggleStemEffect(int effect);
    Q_INVOKABLE void setStemGain(int stem, double gain);
    Q_INVOKABLE void toggleStemMute(int stem);
    void toggleStemGroup(unsigned mask);
    void setSoundColorStemMask(unsigned mask, bool requestStems);
    // Only `stem` audible; pressing the same solo again restores all stems.
    Q_INVOKABLE void soloStem(int stem);
    Q_INVOKABLE void resetStemGains();
    // Null while every stem is at unity or no stems exist for the loaded track.
    [[nodiscard]] std::shared_ptr<const brockdj::stems::StemWaveformOverlay> stemWaveformOverlay() const;
    // Starts separation for the loaded track (when auto-separation is off or
    // after the model was installed).
    Q_INVOKABLE bool separateStems();

    // FX chain
    // Color FX (Sound Color) slot
    void setFxEffectType(EffectType type);
    void setFxWetDry(float amount);
    void setFxSCKnob(float knob);               // bipolar -1..+1 for Sound Color
    void setFxSCParam(float param);             // 0..1 mode parameter for Sound Color
    void setFxExternalDelayTime(float seconds); // ≥0 = BPM-synced override; <0 = off
    void setFxPrimaryParam(float v);            // effect-specific primary param (0..1)

    // Beat FX chain slots (1-based slot index)
    void setFxSlotEffectType(int slot, EffectType type);
    void setFxSlotWetDry(int slot, float amount);
    void setFxSlotExternalDelayTime(int slot, float seconds, bool falling = false);
    void setFxSlotQuantizeEnabled(int slot, bool enabled);
    void setFxSlotBandMask(int slot, int mask);
    void setFxSlotPrimaryParam(int slot, float v);

    [[nodiscard]] bool isReverse() const;
    Q_INVOKABLE void setReverse(bool on);

    [[nodiscard]] bool slipActive() const;
    Q_INVOKABLE void setSlip(bool on);
    [[nodiscard]] bool slipReverseActive() const;
    void setSlipReverseHeld(bool held);

    // Keep the engine's pixel-scale in sync with the waveform renderer.
    void setPixelsPerSecond(double pps) {
        if (m_pixelsPerSecond == pps) return;
        m_pixelsPerSecond = pps;
        emit pixelsPerSecondChanged();
    }
    // GUI-owner-thread publication. The renderer sends only on chunk/view/state
    // boundaries, never once per rendered frame.
    void updateWaveformDemand(waveform::WaveformDemand demand);
    // Slip/seek preview publication is merged with, never substituted for,
    // the audible viewport demand.
    void updateWaveformPreviewDemand(waveform::WaveformDemand demand);
    void clearWaveformPreviewDemand();

signals:
    void usbEditStateChanged();
    void usbEditsRequested(const QString& sessionId, quint64 sequence, const QVariantMap& changes);
    void progressChanged();
    void playingChanged();
    void scrubbingChanged();
    void reverseChanged();
    void tempoChanged();
    void currentBpmChanged();
    void tempoRangeChanged();
    void trackLoaded();
    void trackEjected();
    void usbRemovalNoticeChanged();
    void stemsStateChanged();
    void stemGainsChanged();
    void trackMetadataChanged();
    void analysisReloadNoticeChanged();
    void trackLoadErrorChanged();
    void externalCacheProgressChanged();
    void pixelsPerSecondChanged();
    
    // Mixer Signals
    void volumeChanged();
    void trimChanged();
    void eqHighChanged();
    void eqMidChanged();
    void eqLowChanged();
    void filterChanged();
    void polarityInvertedChanged();
    void cueEnabledChanged();
    void inputOwnershipChanged();
    void masterCueEnabledChanged();
    void headphoneMixChanged();
    void quantizeEnabledChanged();
    void quantizeBeatsChanged();
    void syncChanged();
    void syncMasterChanged();
    void loopChanged();
    void slipChanged();
    void slipPreviewChanged();
    void seekPreviewChanged();
    void beatJumpBeatsChanged();
    void keylockChanged();
    void keySemitoneOffsetChanged();
    void vuLevelChanged();
    void onAirChanged();
    void gainReductionChanged();
    void segmentsChanged();
    void hotCuesChanged();
    void savedLoopsChanged();
    void memoryCuesChanged();
    void beatgridLockedChanged();
    void mainCueChanged();
    void audioDeviceErrorChanged();
    void audioDeviceFallbackChanged();
    void audioDeviceListChanged();
    // Device enumeration (especially external interfaces on macOS/CoreAudio,
    // or backends that become ready shortly after the GUI on Linux) can
    // settle after the settings UI already populated its combo boxes once.
    // This fires whenever the backend actually (re)applies a device
    // configuration — including delayed startup retries — so the settings
    // window/panel can refresh its device lists instead of showing whatever
    // was enumerable at the moment it happened to be opened.
    void audioDeviceConfigurationChanged();
    void vinylBrakeChanged();
    void vinylJogEnabledChanged();
    void echoOutChanged();
    void backspinChanged();
    void rollOutChanged();

private slots:

private:
    struct LatencySnapshot {
        int backendOutputSamples = 0;
        int outputRawSamples = 0;
        int bufferSamples = 0;
        int keylockSamples = 0;
        int resamplerSamples = 0;
        int limiterSamples = 0;
        int mixerFxSamples = 0;
        double sampleRate = 44100.0;
    };

    LatencySnapshot buildLatencySnapshot() const;

    void resetTrackLoadState();
    void publishCombinedWaveformDemand();
    void setPositionInternal(double progress, bool resetSlipPosition,
                             const DeckCueLoopController::ActiveLoopState* movedLoop = nullptr, double sourceReference = -1.0);
    void applyInstantDouble(DjEngine& source);
    void beginExternalCache(AudioCacheHandle handle);
    void updateExternalCache();
    void resetExternalCache();
    [[nodiscard]] bool persistedPerformanceToggle(const char* name, bool fallback) const;
    void persistPerformanceToggle(const char* name, bool enabled);
    void beginTrackLoad(QString path,
                        std::optional<ExternalTrackLoadSnapshot> external = std::nullopt);
    void applyPreparedTrack(TrackLoadResult result);
    void applyPreparedTrackVisuals(TrackVisualResult result);
    void updateTrackDuration(double durationSec);
    bool hydrateLibraryStateForTrack(const QString& rawPath, double durationSec);
    void attachCacheToTransport(AudioCacheHandle cacheHandle, double trackSampleRate,
                                double trackDurationSeconds);
    void returnToSlipPosition();
    bool isSlipDiverted() const;

    void persistCurrentAnalysisToLibrary(bool manualGridEdit = false);
    void clearHotCueState();
    void loadHotCuesForCurrentTrack();
    void persistHotCueSlot(int index);
    bool isValidHotCueIndex(int index) const;
    bool isHotCuePad(int index) const;
    void triggerHotCueJump(int index);
    void clearSavedLoopState();
    void loadSavedLoopsForCurrentTrack();
    void persistSavedLoopSlot(int index);
    bool isValidSavedLoopIndex(int index) const;
    void activateLoopRange(double inSec, double outSec, bool jumpToIn);
    void loadMainCueForCurrentTrack();
    [[nodiscard]] QVariantMap usbCueSnapshot() const;
    void queueUsbEdits();
    void setUsbEditStatus(const QString& message);
    void savePerformanceExtras();
    void loadPerformanceExtras();
    void serviceArmedLoops();
    void installExternalCues(const ExternalTrackLoadSnapshot& external);
    void persistMainCuePoint();
    void resetMainCueButtonState();
    void startMainCueHoldPreview(quint64 pressSerial);

    enum class StopEffect { VinylBrake, Backspin, EchoOut, RollOut };
    void activateStopEffect(StopEffect effect);
    void deactivateStopEffect(StopEffect effect);

    using HotCueSlot = DeckCueLoopController::HotCue;
    using SavedLoopSlot = DeckCueLoopController::SavedLoop;
    HotCueSlot& slotAt(int i) { return m_cueLoopController.hotCues()[static_cast<size_t>(i)]; }
    const HotCueSlot& slotAt(int i) const { return m_cueLoopController.hotCues()[static_cast<size_t>(i)]; }
    SavedLoopSlot& savedLoopAt(int i) { return m_cueLoopController.savedLoops()[static_cast<size_t>(i)]; }
    const SavedLoopSlot& savedLoopAt(int i) const { return m_cueLoopController.savedLoops()[static_cast<size_t>(i)]; }

    AudioDeviceService& m_audioDeviceService;
    AudioPageCache& m_audioPageCache;
    DeckAudioPipeline* m_audioPipeline = nullptr;
    std::unique_ptr<DeckTransport> m_transport;
    DeckCueLoopController m_cueLoopController;
    DeckTrackLoader m_trackLoader;
    juce::AudioFormatManager formatManager;
    QTimer* m_analysisPersistTimer = nullptr;

    TrackData* m_trackData;
    std::unique_ptr<WaveformAnalyzer> m_analyzer;
    std::shared_ptr<AnalyzerResultMailbox> m_analysisMailbox;
    waveform::WaveformDemand m_waveformDemand;
    waveform::WaveformDemand m_primaryWaveformDemand;
    waveform::WaveformDemand m_previewWaveformDemand;

    QString m_trackTitle;
    QString m_trackArtist;
    QString m_trackAlbum;
    QString m_trackNumber;
    QString m_trackGenre;
    QString m_trackComment;
    QString m_trackKey;
    QString m_trackDuration;
    bool    m_hasTrack = false;

    CoverArtProvider*     m_coverProvider       = nullptr;
    LibraryCoverService*  m_libraryCoverService = nullptr;
    LibraryDatabase*      m_libraryDb         = nullptr;
    QString m_deckId;
    // Last values reported by the opt-in playback health log, so it can print
    // the increase per second instead of an ever-growing total.
    std::uint64_t m_lastStarvationBlocks = 0;
    std::uint64_t m_lastDroppedRequests = 0;
    std::uint64_t m_lastScratchStarvationBlocks = 0;
    std::uint64_t m_lastScratchDroppedRequests = 0;
    std::uint64_t m_lastHardwareXruns = 0;
    std::uint64_t m_lastKeylockSeedsOnAudioThread = 0;
    QString m_performanceKey;
    double m_lastActiveLoopPosition = -1;
    bool m_activeLoopWasPlaying = false;
    QString m_currentTrackId;
    QString m_trackFilePath;
    std::uint64_t m_reanalyzedVisualGeneration = 0;
    QString m_coverArtUrl;
    bool m_analysisReloadRequired = false;
    QString m_trackLoadError;
    bool    m_hasCoverArt = false;
    bool m_currentLoadHasReusableAnalysis = false;
    QVariantList m_currentSegments;
    QVariantList m_memoryCues;
    QVariantMap m_usbInitialCues;
    bool m_usbCuesModified = false;
    QString m_usbEditSession;
    QString m_usbEditStatus;
    quint64 m_usbEditSequence = 0;
    bool m_usbEditsPending = false;
    qint64 m_usbGridOffsetMs = 0;
    QHash<int, int> m_usbLoopHotCueSlots;
    QString m_externalSourceId;
    QString m_usbPathRecovery;
    bool m_readOnlyExternalTrack = false;
    AudioCacheHandle m_externalCacheHandle;
    AudioCacheHandle m_loadedAudioCacheHandle;
    QTimer* m_externalCacheTimer = nullptr;
    std::int64_t m_externalCacheNextPage = 0;
    double m_externalCacheProgress = 0.0;
    bool m_externalCacheReady = false;
    bool m_preparingUsbEject = false;
    QString m_usbCacheSourceId;
    QString m_usbRemovalNotice;

    // Tempo control: ±6/8/16/32/100% (WIDE) selectable range
    double m_tempoPercent = 0.0;
    double m_tempoRangePercent = 8.0;
    // Jog outer-rim nudge: temporary speed offset from rim turning (no touch press).
    double m_jogNudgePercent = 0.0;
    double m_jogNudgeCommandPercent = 0.0;
    bool m_vinylJogEnabled = true;
    double m_frameCueCursor = -1.0;
    QElapsedTimer m_lastJogNudgeClock;
    double m_lastJogNudgeEventSeconds = 0.0;
    double m_quantizeBeats = 1.0;
    double m_beatJumpBeats = 4.0;
    std::atomic<bool> m_fastSearchActive { false };
    std::atomic<double> m_fastSearchPublishedPositionSeconds { 0.0 };
    double m_fastSearchPositionSeconds = 0.0;

    bool m_slipLoopActive = false;
    QPointer<DjEngine> m_instantDoubleSource;
    void cancelStems();
    [[nodiscard]] bool ensureStemsRequested();
    void pollStems();
    void setStemsError(const QString& error);
    [[nodiscard]] analysis::vocal::StemSource analysisVocalStems() const;
    QPointer<StemsController> m_stemsController;
    QMetaObject::Connection m_stemsSettingsConnection;
    std::shared_ptr<brockdj::stems::StemJobStatus> m_stemStatus;
    AudioCacheHandle m_stemHandle;
    int m_stemsState = 0;
    double m_stemsProgress = 0.0;
    bool m_stemsCached = false;
    bool m_stemsPlayheadReady = false;
    QString m_stemsError;
    std::uint64_t m_instantDoubleGeneration = 0;
    double m_beatLoopRequestedBeats = 0.0;
    double m_beatLoopOutSec = -1.0;
    bool m_slipLoopRestoreSlip = false;
    bool m_vinylBrakeActive = false;
    bool m_echoOutActive    = false;
    bool m_backspinActive   = false;
    bool m_rollOutActive    = false;

    // Throttle vuLevelChanged / gainReductionChanged so the UI is not repainted
    // at 250 Hz from the 4 ms control timer while dragging mixer controls.
    float m_lastNotifiedVuL     = 0.0f;
    float m_lastNotifiedVuR     = 0.0f;
    float m_lastNotifiedPreVuL   = 0.0f;
    float m_lastNotifiedPreVuR   = 0.0f;
    float m_lastNotifiedMasterVuL = 0.0f;
    float m_lastNotifiedMasterVuR = 0.0f;
    float m_lastNotifiedGr       = 1.0f;
    bool m_lastNotifiedOnAir     = false;
    QElapsedTimer m_vuNotifyClock;
    double m_lastNotifiedProgressSec = 0.0;
    double m_lastNotifiedCurrentBpm = 0.0;
    QElapsedTimer m_progressNotifyClock;

    // Mixer state
    double m_volume = 0.8;
    double m_trim = 1.0;
    double m_eqHigh = 0.0;
    double m_eqMid = 0.0;
    double m_eqLow = 0.0;
    double m_filter = 0.0;
    bool   m_polarityInverted = false;
    bool m_playLogged    = false;   // true once logPlay() has been called for the current track load
    double m_playedAccumSec = 0.0;  // accumulated real playback seconds since last track load
    QElapsedTimer m_playHistoryClock;
    bool m_keylock = false;
    double m_keySemitoneOffset = 0.0;
    bool m_quantizeEnabled = false;
    bool m_seekPreviewActive = false;
    double m_seekPreviewPosition = 0.0;
    QElapsedTimer m_overviewSeekWait;
    void serviceOverviewSeek();
    void finishOverviewSeek();
    bool m_quantizedOverviewSeekPending = false;

    // Quantized cue trigger: when quantize is on and the deck is playing, a hot
    // cue / cue press is deferred to the next beat so the jump lands exactly on
    // the grid (CDJ-style). The deferred jump is serviced by the ControlClock.
    struct PendingLoopMove {
        DeckCueLoopController::ActiveLoopState original;
        DeckCueLoopController::ActiveLoopState destination;
        double beats = 0.0;
        DeckCueLoopController::BeatGridSnapshot grid;
    };
    std::optional<PendingLoopMove> m_pendingLoopMove;
    void applyLoopMove(const PendingLoopMove& move, double position);
    bool m_pendingBeatJump = false;
    double m_pendingBeatJumpBeats = 0.0;
    void   scheduleQuantizedCueJump(double targetSec);
    void   cancelQuantizedCueJump();
    bool   serviceQuantizedCueJump();
    void   performCueJump(double targetSec, double sourceReference = -1.0);
    double nextBeatBoundaryAfter(double sec) const;

    struct BeatInterval { double prevSec; double lengthSec; };
    BeatInterval beatIntervalAt(double positionSec) const;
    double quantizedBeatAt(double sec) const;
    double beatDurationAround(double sec) const;
    double beatCountBetween(double startSec, double endSec) const;
    void updateSmartCue(double position);
    int m_slipHotCuePad = -1;
    int m_gateCuePad = -1;
    double m_gateCuePosition = 0.0;
    bool startEmergencyLoop(double end);
    bool m_emergencyLoop = false;
    bool m_lastAudibleLoopActive = false;
    bool m_usbCacheInterrupted = false;
    bool m_cacheRecoveryStopped = false;
    void syncCacheRecovery();
    bool m_replacementLoadFailed = false;
    void startLoopAt(double startSec, double lengthBeats);
    void applyLoopRangeToAudioSource();
    void clearLoopRangeOnAudioSource();
    void updateFxBeatSyncPosition();

    void updateSpeedAndPitch();
    [[nodiscard]] double keylockLatencySeconds() const;
    // Bypass for internal/sync use — no follower-lock guard, no master propagation.
    void applyTempoPercent(double percent);
    // Clamped transport seek used by sync to arrange phase (handles pre-roll).
    void applySyncSeekOffset(double seekOffset);
    // When a synced follower starts playing, re-match tempo and arrange bars to
    // the master so it drops in phase-locked (Serato-style).
    void alignToSyncMasterOnPlay();
    [[nodiscard]] engine::sync::DeckSyncInputSnapshot buildSyncInputSnapshot() const;
    void publishSyncInputAndApplyActions();
    void applyPendingSyncActions();
    void refreshSyncFacadeSignals();
    void onFastControlTick(const ControlTickContext& context);
    void onTransportControlTick(const ControlTickContext& context);
    void onSyncInputControlTick(const ControlTickContext& context);
    void onSyncApplyControlTick(const ControlTickContext& context);
    void onWaveformControlTick(const ControlTickContext& context);
    void onMeterControlTick(const ControlTickContext& context);
    void refreshHardwareLatency();
    void setSnapAnchor(double positionSec, bool valid);
    void armSnapFromTransportPosition();
    void armVisualSeekSettle();
    void freezeTransportAt(double positionSec);
    void terminateScratchSession(double positionSec);
    void syncScratchBridgeToTransport();
    void ensureTransportRunningForPlayIntent();
    void applyScratchNeutralRouting();
    void completeScratchRelease(bool allowInertia);
    void restorePostScrubPlaybackState(double finalCursorSeconds);
    void syncAnalyzerRealtimeInteractionHint() noexcept;
    void publishDisplayedSegments(QVariantList segments);
    [[nodiscard]] engine::scratch::ScratchLoopCtx scratchLoopCtx() const noexcept;
    void updateScrubPlayheadAnchor();
    void tickScratchPhysics();
    void decayJogNudge();
    void emitPlaybackStateChanged() {
        emit progressChanged(); emit vuLevelChanged(); emit gainReductionChanged();
    }

    void applyMixerEq();
    void applyMixerFilter();
    void notifyVuMetersIfNeeded();
    void notifyProgressIfNeeded();

    // m_latencySeconds tracks effective output latency reported by the audio device.
    // getOutputLatencyInSamples() is JUCE's callback->speaker delay and already
    // includes the callback buffer on compliant drivers.
    std::atomic<float> m_latencySeconds  { 0.0f };
    std::atomic<float> m_visualLatencyCompensationSeconds { 0.0f };
    mutable LatencySnapshot m_lastLatencySnapshot;

    // Per-instance latency log state (avoids shared-static bug with multiple decks).
    int  m_lastLoggedEffectiveSamples  = -1;
    int  m_lastLoggedOutputRawSamples  = -1;
    int  m_lastLoggedBufferSamples     = -1;
    int  m_lastLoggedSampleRateRounded = -1;
    bool m_latencyLoggedNoDevice       = false;

    double m_pixelsPerSecond = WAVEFORM_POINTS_PER_SECOND * 1.5;
    engine::scratch::ScratchSession m_scratch;
    std::uint64_t m_pendingScratchReleaseGeneration = 0;
    bool m_scratchSnapReadPending = false;
    bool m_backgroundOptimizationEnabled = false;

    // Pre-roll countdown: when play is pressed while visual position is negative,
    // we advance the visual clock ourselves until it reaches 0, then start transport.

    engine::sync::SyncCoordinator& m_syncCoordinator;
    ControlClock& m_controlClock;
    const int m_deckIndex = 0;
    int m_inputOwnership = 0;
    bool m_linkPlaybackBlocked = false;
    LinkActionSink m_linkActionSink;
    LinkLoadSink m_linkLoadSink;
    bool m_linkMirrorLoading = false;
    bool m_linkMirrorPlaying = false;
    std::unique_ptr<engine::sync::DeckSyncController> m_syncController;
    ControlClock::Registration m_controlClockRegistration;
    bool m_lastPublishedSyncEnabled = false;
    bool m_lastPublishedSyncMaster = false;
};
