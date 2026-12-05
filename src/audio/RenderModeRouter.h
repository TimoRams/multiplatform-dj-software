#pragma once

#include <limits>
#include "audio/AudioParameters.h"
#include "audio/TimeStretchReadAheadSource.h"
#include "stems/StemFxSend.h"
#include "audio/TempoTimeline.h"
#include "audio/internal/ScratchResampler.h"
#include "deck/scratch/ScratchController.h"
#include "deck/scratch/ScratchInput.h"
#include "deck/scratch/PointerScratchTrajectory.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

class HermiteResamplingAudioSource;
class CachedPlaybackAudioSource;

namespace engine::audio {

enum class RenderMode : std::uint8_t {
    Direct,
    Keylock,
    Scratch
};

enum class ScratchReleasePhase : std::uint8_t {
    Idle,
    ReleasePending,
    CoastToDeck,
    CoastToStop,
    HandoffPending,
    TailSuppression
};

struct ScratchReleaseSnapshot {
    std::uint64_t generation = 0;
    ScratchReleasePhase phase = ScratchReleasePhase::Idle;
    engine::scratch::ScratchReleaseDisposition disposition =
        engine::scratch::ScratchReleaseDisposition::HandoffNow;
    double finalCursorSeconds = 0.0;
};

// Normal playback: proven Hermite varispeed (keylock off) or transport pass-through (keylock on).
// Scratch playback: velocity-based virtual turntable + dedicated scratch resampler.
class RenderModeRouter : public juce::AudioSource, public TimeStretchReadAheadSource {
public:
    explicit RenderModeRouter(juce::AudioSource* inputSource, bool deleteInputWhenDeleted = false);
    ~RenderModeRouter() override;

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill) override;
    bool readAhead(int offset, juce::AudioBuffer<float>& destination,
                   int count) noexcept override;
    bool readAheadForPlayback(int offset, juce::AudioBuffer<float>& destination,
                             int count) noexcept override;
    void setReadAheadPosition(double seconds, double rate, int frames = 128,
                              int horizon = 0) noexcept;
    double readAheadTempo(int offset) noexcept override;
    double readAheadPosition() noexcept override;
    std::uint64_t readAheadTransportGeneration() const noexcept override {
        return m_readerHandoffGeneration.load(std::memory_order_acquire);
    }
    bool readAheadPlaybackActive() const noexcept override {
        return !isScratchPathActive() && m_normalPlaybackEnabled.load(std::memory_order_acquire);
    }
    bool readAheadScratchActive() const noexcept override { return isScratchPathActive(); }
    void setReadAheadEnabled(bool enabled) noexcept { m_readAheadEnabled.store(enabled); }
    double normalPlaybackPositionSeconds() noexcept;
    double normalPlaybackTempo() noexcept;

    void beginScratch(double anchorSeconds,
                      double trackSampleRate,
                      double trackLengthSeconds,
                      bool wasPlayingBeforeScratch,
                      double normalPlaybackSpeed,
                      bool usePlaybackBoundary = false);
    [[nodiscard]] engine::scratch::ScratchReleaseDisposition endScratch(bool allowInertia);
    [[nodiscard]] std::uint64_t requestScratchRelease(double normalizedReleaseSpeed,
                                                      bool allowInertia,
                                                      bool playbackIntent) noexcept;
    void submitScratchReleaseSpeed(double normalizedReleaseSpeed) noexcept;
    void engageScratchDuringInertia() noexcept;
    void addTargetDeltaSeconds(double deltaSeconds, double trackSampleRate) noexcept;
    // Control-thread hint: warm cache pages as the hand moves so the audio
    // callback does not discover a cold region and fade out mid-scratch.
    void prefetchScratchTarget() noexcept;
    // measuredRate: hand speed in playback rates as measured by the input, or
    // a non-finite value when the input cannot measure it better than the
    // per-event quotient. See ScratchController::submitHandDelta.
    void submitHandDeltaSeconds(double deltaSeconds,
                                double dtSeconds,
                                double measuredRate
                                    = std::numeric_limits<double>::quiet_NaN()) noexcept;
    // On-screen pointer (waveform drag, virtual platter): as above, and the
    // reported position is timestamped so the callback can render the pointer
    // path continuously instead of chasing each frame-rate report.
    void submitPointerDeltaSeconds(double deltaSeconds, double dtSeconds) noexcept;
    // Set only with audio stopped; tests advance pointer and audio time together.
    void setPointerScratchClockForTesting(double (&clock)() noexcept) noexcept {
        m_pointerScratchClock = &clock;
    }
    void submitReleaseDeltaSeconds(double deltaSeconds, double dtSeconds) noexcept;
    void syncScratchReadPosition(double displaySec, double trackSampleRate) noexcept;
    void publishScratchDisplay(double displaySec) noexcept;

    void configureTrack(double trackSampleRate, double trackLengthSeconds) noexcept;
    void syncReadPositionSeconds(double positionSeconds, double trackSampleRate) noexcept;
    void prepareNormalPlaybackHandoff(double positionSeconds, double trackSampleRate) noexcept;
    void prepareNormalPlaybackHandoffFromScratchCursor(double trackSampleRate) noexcept;
    void exitScratchMode(double positionSeconds, double trackSampleRate) noexcept;

    void setDeckTempoRatio(double ratio) noexcept;
    void setJogNudgeRatio(double ratio) noexcept;
    void setNormalPlaybackEnabled(bool enabled) noexcept;
    void setKeylockEnabled(bool enabled) noexcept {
        m_keylockPassthrough.store(enabled, std::memory_order_relaxed);
    }
    void setLoopRangeSeconds(double loopInSec, double loopOutSec, bool active,
                             double trackSampleRate) noexcept;
    // Audio callback only, before replacing the current loop range.
    void rebaseLoopTimeline() noexcept;
    void setReverse(bool reverse) noexcept;

    [[nodiscard]] bool isScratching() const noexcept;
    [[nodiscard]] RenderMode activeRenderMode() const noexcept
    { return m_activeRenderMode.load(std::memory_order_acquire); }
    [[nodiscard]] bool isInertiaActive() const noexcept;
    [[nodiscard]] double scratchRate() const noexcept;
    [[nodiscard]] double readPositionSeconds(double trackSampleRate) const noexcept;
    [[nodiscard]] double displayPositionSeconds() const noexcept;
    [[nodiscard]] bool normalPlaybackHandoffPending() const noexcept;
    [[nodiscard]] ScratchReleaseSnapshot scratchReleaseSnapshot() const noexcept;
    [[nodiscard]] bool scratchReleaseComplete(std::uint64_t generation) const noexcept;

    void snapHermiteToDeckTempo() noexcept;

    [[nodiscard]] engine::scratch::VirtualTurntable& platter() noexcept { return m_platter; }
    [[nodiscard]] const engine::scratch::VirtualTurntable& platter() const noexcept { return m_platter; }

    void armScalerCrossfade() noexcept { m_crossfadeRemaining.store(kCrossfadeSamples, std::memory_order_relaxed); }
    // Called from the same audio callback's command consumption, just before a
    // mid-playback position jump (hot cue, loop-out, quantized cue) is applied
    // to the transport, so the very next rendered block blends away the
    // resulting waveform discontinuity instead of clicking.
    void armNormalSeekDeclick() noexcept { m_normalSeekTailPending = true; }
    void resetNormalPlaybackAfterSeek() noexcept;

    void setTrackCacheSource(AudioPageCache* cache, AudioCacheHandle handle);
    void setStemMixState(brockdj::stems::StemMixState* state) noexcept;
    void setFrameCuePosition(double seconds) noexcept { m_frameCuePosition.store(seconds, std::memory_order_release); }
    void setStemColorSend(brockdj::stems::StemFxSend* send) noexcept { m_stemColorSend = send; }
    void setRealtimeScratchInput(
        std::shared_ptr<engine::scratch::RealtimeScratchInput> input) noexcept;
    void setPlaybackSource(CachedPlaybackAudioSource* source) noexcept {
        m_playbackSource.store(source, std::memory_order_release);
    }
    [[nodiscard]] ScratchCacheStats scratchCacheStats() const noexcept { return m_scratchResampler.cacheStats(); }
    [[nodiscard]] ScratchMotionStats scratchMotionStats() const noexcept { return m_scratchResampler.motionStats(); }

    // Audio thread publishes scratch playhead here (seconds) for lock-free UI reads.
    void setAudioPlayheadSink(std::atomic<double>* sink) noexcept { m_audioPlayheadSink = sink; }

private:
    void applyDeckTempoToHermite() noexcept;
    [[nodiscard]] double effectiveDeckTempoRatio() const noexcept;
    void consumePendingAudioCommands() noexcept;
    void consumeScratchReleaseCommand() noexcept;
    void resolveScratchRelease() noexcept;
    void finishCoastHandoffAfterScratchBlock(double trackSampleRate) noexcept;
    void completeActiveReleaseHandoff(double trackSampleRate) noexcept;
    [[nodiscard]] bool applyReaderHandoff(double positionSeconds,
                                          double trackSampleRate,
                                          bool releaseOwned = false) noexcept;
    void applyNormalPlaybackHandoff(double positionSeconds,
                                    double trackSampleRate,
                                    std::uint64_t generation) noexcept;
    void completeCursorHandoffAfterScratchBlock(double trackSampleRate) noexcept;
    double activePlaybackRate(double trackSampleRate, int bufferSize) noexcept;
    void applyNormalPathCrossfade(const juce::AudioSourceChannelInfo& info) noexcept;
    void captureScratchTail(const juce::AudioSourceChannelInfo& info) noexcept;
    void applyScratchExitTail(const juce::AudioSourceChannelInfo& info) noexcept;
    void captureNormalTail(const juce::AudioSourceChannelInfo& info) noexcept;
    void applyNormalStopTail(const juce::AudioSourceChannelInfo& info) noexcept;
    void renderFrameCue(double seconds, const juce::AudioSourceChannelInfo& info) noexcept;
    void applyNormalStartFade(const juce::AudioSourceChannelInfo& info) noexcept;
    void applyNormalSeekDeclick(const juce::AudioSourceChannelInfo& info) noexcept;
    void publishScratchCursor(double readPositionSamples, double trackSampleRate) noexcept;
    void publishReleaseSnapshot(std::uint64_t generation,
                                ScratchReleasePhase phase,
                                engine::scratch::ScratchReleaseDisposition disposition,
                                double finalCursorSeconds) noexcept;
    [[nodiscard]] bool isScratchPathActive() const noexcept;
    [[nodiscard]] double signedDeckTempoRatio() const noexcept;
    [[nodiscard]] bool readRealtimeScratchInput(
        engine::scratch::RealtimeScratchSnapshot& snapshot) noexcept;

    juce::OptionalScopedPointer<juce::AudioSource> m_transport;
    juce::PositionableAudioSource* m_positionableTransportSource = nullptr;
    std::atomic<CachedPlaybackAudioSource*> m_playbackSource { nullptr };
    std::unique_ptr<HermiteResamplingAudioSource> m_hermite;

    engine::scratch::ScratchController m_controller;
    engine::scratch::VirtualTurntable m_platter;
    engine::scratch::PointerScratchTrajectory m_pointerTrajectory;
    double (*m_pointerScratchClock)() noexcept = engine::scratch::RealtimeScratchInput::clockSeconds;
    ScratchResampler m_scratchResampler;
    ScratchResampler m_scratchExitResampler;
    brockdj::stems::StemMixState* m_readAheadStems = nullptr;
    brockdj::stems::StemFxSend* m_stemColorSend = nullptr;
    bool renderReadAhead(int offset, juce::AudioBuffer<float>& destination, int count,
                         brockdj::stems::StemFxSend* color) noexcept;
    brockdj::stems::StemGainSmoother m_readAheadStemSmoother;
    juce::AudioBuffer<float> m_scratchExitAudio;
    int m_scratchExitRemaining = 0;
    bool m_deckLandingStarted = false;
    std::shared_ptr<engine::scratch::RealtimeScratchInput> m_realtimeScratchInputOwner;
    std::atomic<engine::scratch::RealtimeScratchInput*> m_realtimeScratchInput { nullptr };
    std::atomic<std::uint64_t> m_startScratchInputGeneration { 0 };
    std::atomic<bool> m_startAtPlaybackBoundary { false };
    std::uint64_t m_audioScratchInputGeneration = 0;
    std::uint64_t m_appliedRealtimeReleaseMotionSequence = 0;
    double m_audioScratchInputAnchorSamples = 0.0;
    engine::scratch::RealtimeScratchSnapshot m_lastRealtimeScratchSnapshot;

    std::atomic<double> m_deckTempoRatio { 1.0 };
    std::atomic<double> m_jogNudgeRatio { 1.0 };
    std::atomic<bool> m_normalPlaybackEnabled { false };
    std::atomic<std::uint64_t> m_transportIntentGeneration { 0 };
    std::uint64_t m_appliedTransportIntentGeneration = 0;
    std::atomic<bool> m_keylockPassthrough { false };
    std::atomic<RenderMode> m_activeRenderMode { RenderMode::Direct };
    std::atomic<bool> m_reverse { false };
    std::atomic<double> m_trackSampleRate { 44100.0 };
    std::atomic<double> m_trackLengthSeconds { 0.0 };
    std::atomic<double> m_scratchDisplaySec { 0.0 };
    std::atomic<bool> m_scratchDisplayFollowsAudio { false };
    std::atomic<double> m_audioScratchReadPositionSamples { 0.0 };
    std::atomic<std::int64_t> m_lastScratchPrefetchPage {-1};

    double m_outputSampleRate = 44100.0;
    AudioPageCache* m_readAheadCache = nullptr;
    std::atomic<double> m_frameCuePosition {-1.0};
    double m_renderedFrameCuePosition = -1.0;
    int m_frameCueSample = 0;
    AudioCacheHandle m_readAheadHandle;
    TempoTimeline m_tempoTimeline;
    std::array<double, 8192> m_normalRates {};
    bool m_timelineReady = false;
    double m_readAheadDirection = 1.0;
    double m_playbackBlockPositionSeconds = 0.0;
    std::atomic<bool> m_readAheadEnabled { true };
    std::atomic<std::uint64_t> m_readerHandoffGeneration { 0 };
    int m_blockSize = 512;
    std::atomic<bool> m_useScratchScaler { false };
    bool m_prevScratchPath = false;

    std::atomic<int> m_crossfadeRemaining { 0 };
    static constexpr int kCrossfadeSamples =
        AudioRoutingConstants::kScratchCrossfadeMaxSamples;

    std::atomic<bool> m_loopActive { false };
    std::atomic<double> m_loopInSample { 0.0 };
    std::atomic<double> m_loopOutSample { 0.0 };
    std::atomic<std::uint64_t> m_loopCommandGeneration { 0 };
    std::uint64_t m_appliedLoopCommandGeneration = 0;

    std::atomic<double> m_startPositionSeconds { 0.0 };
    std::atomic<double> m_startSampleRate { 44100.0 };
    std::atomic<double> m_startLengthSeconds { 0.0 };
    std::atomic<std::uint64_t> m_startCommandGeneration { 0 };
    std::uint64_t m_appliedStartCommandGeneration = 0;

    std::atomic<double> m_readerSyncPositionSeconds { 0.0 };
    std::atomic<double> m_readerSyncSampleRate { 44100.0 };
    std::atomic<std::uint64_t> m_readerSyncGeneration { 0 };
    std::uint64_t m_appliedReaderSyncGeneration = 0;

    std::atomic<double> m_handoffPositionSeconds { 0.0 };
    std::atomic<double> m_handoffSampleRate { 44100.0 };
    std::atomic<bool> m_handoffFromScratchCursor { false };
    std::atomic<std::uint64_t> m_handoffCommandGeneration { 0 };
    std::atomic<std::uint64_t> m_cancelledHandoffGeneration { 0 };
    std::uint64_t m_appliedHandoffCommandGeneration = 0;
    std::atomic<std::uint64_t> m_completedHandoffCommandGeneration { 0 };
    bool m_cursorHandoffPending = false;
    std::uint64_t m_cursorHandoffGeneration = 0;
    double m_cursorHandoffSampleRate = 44100.0;

    // Control-thread release publication. The odd/even sequence makes the
    // multi-field command coherent without making the audio callback spin.
    std::atomic<std::uint64_t> m_releaseCommandSequence { 0 };
    std::atomic<std::uint64_t> m_releaseCommandGeneration { 0 };
    std::atomic<double> m_releaseCommandSpeed { 0.0 };
    std::atomic<double> m_releaseCommandDeckRate { 1.0 };
    std::atomic<double> m_releaseCommandSampleRate { 44100.0 };
    std::atomic<bool> m_releaseCommandPlaybackIntent { false };
    std::atomic<bool> m_releaseCommandAllowInertia { true };
    std::atomic<bool> m_releaseCommandKeylock { false };
    std::atomic<bool> m_releaseCommandReverse { false };
    std::atomic<bool> m_releaseCommandLoop { false };
    std::atomic<std::uint64_t> m_releaseGenerationCounter { 0 };
    std::atomic<std::uint64_t> m_requestedReleaseGeneration { 0 };
    std::atomic<std::uint64_t> m_cancelledReleaseGeneration { 0 };
    std::atomic<std::uint64_t> m_completedReleaseGeneration { 0 };
    std::atomic<double> m_latestReleaseSpeed { 0.0 };

    struct AudioReleaseCommand {
        std::uint64_t generation = 0;
        double speed = 0.0;
        double deckRate = 1.0;
        double sampleRate = 44100.0;
        bool playbackIntent = false;
        bool allowInertia = true;
        bool keylock = false;
        bool reverse = false;
        bool loop = false;
    };
    AudioReleaseCommand m_audioReleaseCommand;
    std::uint64_t m_appliedReleaseGeneration = 0;
    ScratchReleasePhase m_audioReleasePhase = ScratchReleasePhase::Idle;
    engine::scratch::ScratchReleaseDisposition m_audioReleaseDisposition =
        engine::scratch::ScratchReleaseDisposition::HandoffNow;

    // Audio-thread acknowledgement snapshot, also protected by an odd/even
    // sequence so the facade never observes a new generation with an old cursor.
    std::atomic<std::uint64_t> m_releaseAckSequence { 0 };
    std::atomic<std::uint64_t> m_releaseAckGeneration { 0 };
    std::atomic<std::uint8_t> m_releaseAckPhase {
        static_cast<std::uint8_t>(ScratchReleasePhase::Idle) };
    std::atomic<std::uint8_t> m_releaseAckDisposition {
        static_cast<std::uint8_t>(engine::scratch::ScratchReleaseDisposition::HandoffNow) };
    std::atomic<double> m_releaseAckCursorSeconds { 0.0 };

    std::array<float, 2> m_lastScratchOutput { 0.0f, 0.0f };
    bool m_lastScratchOutputValid = false;
    bool m_scratchExitTailPending = false;
    std::uint64_t m_tailReleaseGeneration = 0;
    std::array<float, 2> m_lastNormalOutput { 0.0f, 0.0f };
    bool m_lastNormalOutputValid = false;
    bool m_normalPlaybackWasEnabled = false;
    bool m_normalSeekTailPending = false;

    std::atomic<double>* m_audioPlayheadSink = nullptr;
};

} // namespace engine::audio
