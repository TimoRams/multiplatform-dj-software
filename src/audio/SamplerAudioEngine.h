#pragma once

#include "audio/TimeStretchProcessor.h"
#include <array>
#include <atomic>
#include <memory>
#include <vector>

// Immutable, fully resident PCM. Ownership and reclamation stay on the control
// thread, under the short publication gate shared with render and seed readers.
struct SamplerSample {
    ~SamplerSample() { if (budget) budget->fetch_sub(budgetBytes, std::memory_order_relaxed); }
    std::shared_ptr<std::atomic<std::uint64_t>> budget;
    std::uint64_t budgetBytes = 0;
    juce::AudioBuffer<float> pcm;
    double sampleRate = 44100;
    double bpm = 0;
    float gain = 1;
    bool loop = false;
    bool sync = false;
};

struct SamplerBeatClock {
    double bpm = 120;
    double beat = 0;
    double timestamp = 0;
    std::uint64_t generation = 0;
};

struct SamplerStartOptions {
    double pitchRatio = 1;     // varispeed factor for one-shots
    double gateBeats = 0;      // 0 = play to the end
    bool overlap = false;      // ratchet hits: never replace the previous hit of the same pad
};

// The knobs of one pad, like the part knobs of a groovebox. Neutral values leave the sample untouched.
struct SamplerPartSound {
    float level = 1;     // 0..1.25
    float pitch = 0;     // semitones, -12..12 (one-shots; synced loops keep their pitch)
    float pan = 0;       // -1 left .. 1 right
    float filter = 1;    // cutoff 0..1 (20 Hz .. 20 kHz). Fully open is off: right for the low-pass, left for the high-pass
    float decay = 1;     // 1 = the whole sample, lower = shorter tail (one-shots)
    float reso = 0;      // 0..1, resonance of the filter
    int fx = 0;          // effect of this pad, see Fx
    float fxAmount = 0;  // 0..1
    float attack = 0;    // 0 = 5 ms .. 1 = 1 s fade-in
    int filterType = 0;  // see FilterType
    enum Fx { FxOff, FxDrive, FxCrush, FxRing, FxDelay, FxCount };
    enum FilterType { LowPass, HighPass, BandPass, FilterTypeCount };
    // The cutoff at which each filter type lets everything through.
    static constexpr float openCutoff(int type) noexcept { return type == HighPass ? 0.0f : type == BandPass ? 0.5f : 1.0f; }
    bool isDefault() const noexcept {
        return level == 1 && pitch == 0 && pan == 0 && filter == 1 && filterType == LowPass && decay == 1
            && reso == 0 && attack == 0 && fx == FxOff;
    }
};

class SamplerAudioEngine final {
public:
    static constexpr int kSlots = 32, kVoices = 8, kSequenceSteps = 64;
    enum State { Empty, Ready, Pending, Playing, Busy };
    struct PlaybackSnapshot {
        bool valid = false;
        State state = Empty;
        std::uint64_t generation = 0;
        double positionSeconds = 0, durationSeconds = 0, progress = 0, remainingBeats = 0;
    };
    PlaybackSnapshot playback(int slot) const noexcept;
    PlaybackSnapshot previewPlayback() const noexcept;
    // Control-thread publication; the preview never consumes a performance voice.
    void installPreview(std::unique_ptr<SamplerSample> sample);
    void stopPreview() noexcept { m_previewRequested.store(false, std::memory_order_release); }
    void collectStoppedPreview();
    bool isPrepared() const noexcept { return m_prepared.load(std::memory_order_acquire); }
    bool previewPlaying() const noexcept { return m_previewRequested.load() || m_previewActive.load(); }
    SamplerAudioEngine();
    ~SamplerAudioEngine();
    void prepare(int maximumBlock, double rate);
    void release();
    // Control-thread only. Replaces a slot atomically; previous playback fades.
    void install(int slot, std::unique_ptr<SamplerSample> sample);
    bool trigger(int slot, int quantizeBeats);
    void stop(int slot);
    void stopAll();
    // Sample roll: while on, the pad of `slot` is struck again every `beats` beats, sample-accurate on the clock
    // (a hit never lands later than the block it falls in). With `quantize` the first hit waits for the grid.
    void startRoll(int slot, double beats, bool quantize) noexcept;
    void stopRoll() noexcept;
    [[nodiscard]] bool rolling() const noexcept { return m_rollSlot.load(std::memory_order_acquire) >= 0; }
    void setSequencerPattern(int bank, int track, std::uint16_t steps) noexcept;
    void setSequencerBank(int bank) noexcept;
    void setSequencerEnabled(bool enabled) noexcept;
    void setSequencerSwing(float swing) noexcept;
    void setSequencerVelocity(int bank, int track, int step, int velocity) noexcept;
    void setSequencerLength(int bank, int steps) noexcept;
    void setSequencerTracks(int bank, std::uint8_t muted, std::uint8_t solo) noexcept;
    // Auto-fill: extra hits in the last beat of every Nth bar (0 = off).
    void setSequencerFill(int everyBars, int density) noexcept;
    // Beat repeat while held: loops `steps` sixteenths from the engage point
    // (0 = off). The playhead keeps running underneath, so release is in time.
    void setSequencerRoll(int steps) noexcept;
    // Electribe-style per-step parameter locks. An all-zero word is the default (always, no pitch, full length, one hit).
    struct StepLock {
        int probability = 100;   // 0..100 percent chance that the step plays
        int pitch = 0;           // -24..24 semitones (one-shots; synced loops keep their pitch)
        int gate = 0;            // 0 = natural length, 1..16 = n quarter steps
        int ratchet = 1;         // 1..4 hits inside the step
        bool isDefault() const noexcept { return probability == 100 && pitch == 0 && gate == 0 && ratchet == 1; }
    };
    static std::uint32_t packLock(const StepLock& lock) noexcept;
    static StepLock unpackLock(std::uint32_t word) noexcept;
    void setSequencerLock(int bank, int track, int step, const StepLock& lock) noexcept;
    // Motion sequence: one lane per parameter and bank, one value (0..254) per step, 255 = nothing recorded.
    static constexpr int kMotionParams = 3;   // 0 FILTER (0.5 = off), 1 PITCH (0.5 = 0 st, +-12), 2 LEVEL (1 = full)
    void setMotionRecording(bool recording) noexcept { m_motionRecording.store(recording, std::memory_order_release); }
    bool motionRecording() const noexcept { return m_motionRecording.load(std::memory_order_acquire); }
    // The knob position. While touched it overrides the recorded motion and, when recording, is written into the lane.
    void setMotionKnob(int param, float value, bool touched) noexcept;
    float motionShown(int param) const noexcept;      // the value that is audible right now
    int motionStep(int bank, int param, int step) const noexcept;
    void setMotionStep(int bank, int param, int step, int value) noexcept;
    void clearMotion(int bank, int param) noexcept;   // param < 0: all lanes of the bank
    bool sequencerFillActive() const noexcept { return m_sequenceFillActive.load(std::memory_order_relaxed); }
    // Deterministic fill decision for one step; 0 = no extra hit.
    static int fillVelocity(std::int64_t bar, int stepInBeat, int track, int density, int trackPeak) noexcept;
    int sequencerStep() const noexcept { return m_sequencerStep.load(std::memory_order_relaxed); }
    bool sequencerRunning() const noexcept { return m_sequenceRunning.load(std::memory_order_acquire); }
    int sequencerBank() const noexcept { return m_activeSequenceBank.load(std::memory_order_acquire); }
    int sequencerPendingBank() const noexcept {
        const int requested = m_sequenceBank.load(std::memory_order_acquire);
        return sequencerRunning() && m_sequencerEnabled.load(std::memory_order_acquire)
            && requested != sequencerBank() ? requested : -1;
    }
    void publishClock(const SamplerBeatClock& clock) noexcept;
    void setGain(float gain) noexcept;
    // Control thread. Takes effect at once, also on a pad that is playing.
    void setPartSound(int slot, const SamplerPartSound& sound) noexcept;
    SamplerPartSound partSound(int slot) const noexcept;
    void setCue(bool cue) noexcept { m_cue.store(cue); }
    bool cue() const noexcept { return m_cue.load(); }
    int state(int slot) const noexcept;
    std::uint64_t residentBytes() const noexcept;
    TimeStretchRealtimeStats realtimeStats() const noexcept;
    void render(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cue,
                int samples, double startTime) noexcept;
private:
    struct Voice;
    struct PlaybackCell {
        std::atomic<std::uint64_t> sequence {0}, generation {0};
        std::atomic<int> state {Empty};
        std::atomic<double> position {0}, duration {0}, progress {0}, remaining {0};
        PlaybackSnapshot read() const noexcept;
        void publish(State state, std::uint64_t generation, double position,
                     double duration, double progress, double remaining = 0) noexcept;
    };
    void publishVoice(const Voice& voice, double beat) noexcept;
    void renderPreview(juce::AudioBuffer<float>& cue, int count, int outputOffset) noexcept;
    void renderBlock(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cue,
                     int samples, double startTime, int outputOffset,
                     const SamplerBeatClock& clock, bool sequencerEnabled) noexcept;
    struct ReadGuard;
    struct Source;
    float nextRandom() noexcept;
    void processBus(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cue, int samples, int outputOffset,
                    float gain, float previousGain, float cueTarget, float previousCueGain) noexcept;
    struct Command { int slot = -1; int quantize = 0; bool stop = false; std::uint64_t generation = 0; };
    bool enqueue(Command command);
    void closeGate();
    void openGate() noexcept;
    SamplerBeatClock clockSnapshot() noexcept;
    void retire(Voice& voice) noexcept;
    void start(int slot, int quantize, double beat, const SamplerBeatClock& clock,
               bool sequenced = false, double scheduledBeat = 0, float velocity = 1,
               const SamplerStartOptions& options = {}) noexcept;
    std::array<std::unique_ptr<SamplerSample>, kSlots> m_samples;
    std::array<std::unique_ptr<Voice>, kVoices> m_voices;
    std::array<std::atomic<int>, kSlots> m_states {};
    std::array<PlaybackCell, kSlots> m_playback;
    PlaybackCell m_previewPlayback;
    std::unique_ptr<SamplerSample> m_previewSample;
    std::atomic<bool> m_previewRequested {false}, m_previewActive {false};
    double m_previewPosition = 0;
    float m_previewEnvelope = 0;
    std::array<float, 2> m_previewLast {}, m_previewTail {};
    int m_previewTailRemaining = 0;
    std::uint64_t m_previewGeneration = 0;
    std::array<std::atomic<std::uint64_t>, kSlots> m_generations {};
    struct PartAtomics { std::atomic<float> level {1}, pitch {0}, pan {0}, filter {1}, decay {1}, reso {0}, fxAmount {0}, attack {0};
                         std::atomic<int> fx {0}, filterType {0}; };
    std::array<PartAtomics, kSlots> m_part;
    std::array<std::array<std::atomic<std::uint8_t>, kSequenceSteps>, kSlots> m_sequenceVelocities {};
    std::array<std::atomic<int>, 4> m_sequenceLengths;
    std::array<std::atomic<std::uint16_t>, 4> m_sequenceTracks {};
    std::array<std::array<std::atomic<std::uint32_t>, kSequenceSteps>, kSlots> m_sequenceLocks {};
    std::array<std::array<std::array<std::atomic<std::uint8_t>, kSequenceSteps>, kMotionParams>, 4> m_motion {};
    std::array<std::atomic<float>, kMotionParams> m_motionKnob {}, m_motionShownValue {};
    std::array<std::atomic<bool>, kMotionParams> m_motionTouched {};
    std::atomic<bool> m_motionRecording {false};
    std::array<float, kMotionParams> m_motionTarget {0.5f, 0.5f, 1.0f}, m_motionSmoothed {0.5f, 0.5f, 1.0f};
    std::uint32_t m_random = 0x9e3779b9u;
    std::vector<float> m_busLeft, m_busRight;
    std::array<float, 2> m_filterState1 {}, m_filterState2 {};
    // The delay of the DELAY effect: every pad sends into it, the echoes are shared.
    std::vector<float> m_sendLeft, m_sendRight, m_delayLeft, m_delayRight;
    std::size_t m_delayWrite = 0;
    std::atomic<int> m_sequenceBank {0}, m_sequencerStep {0};
    std::atomic<int> m_activeSequenceBank {0};
    std::atomic<bool> m_sequenceRunning {false};
    std::atomic<bool> m_sequencerEnabled {false};
    std::atomic<float> m_sequencerSwing {0};
    std::atomic<int> m_sequenceFillEvery {0}, m_sequenceFillDensity {50}, m_sequenceRoll {0};
    std::atomic<bool> m_sequenceFillActive {false};
    std::int64_t m_sequenceElapsed = 0;
    std::int64_t m_rollAnchorElapsed = -1;
    int m_rollAnchorStep = 0;
    std::atomic<int> m_rollSlot {-1};
    std::atomic<float> m_rollBeats {0.25f};
    std::atomic<bool> m_rollQuantize {true};
    double m_rollNext = -1;       // beat of the next hit; audio thread only
    int m_rollRunningSlot = -1;   // audio thread only
    std::int64_t m_lastSequenceStep = -1;
    std::int64_t m_sequenceOriginStep = 0;
    std::uint64_t m_sequenceClockGeneration = 0;
    int m_activeSequenceLength = 16;
    bool m_sequenceWasEnabled = false;
    std::atomic<bool> m_gate {false};
    std::atomic<unsigned> m_readers {0};
    std::array<Command, 256> m_commands {};
    std::atomic<unsigned> m_write {0}, m_read {0};
    std::atomic<bool> m_panic {false};
    std::atomic<float> m_gain {0.72f};
    std::atomic<bool> m_cue {false};
    std::atomic<unsigned> m_clockSequence {0};
    std::atomic<double> m_clockBpm {120}, m_clockBeat {0}, m_clockTime {0};
    std::atomic<std::uint64_t> m_clockGeneration {0};
    SamplerBeatClock m_lastClock;
    double m_rate = 44100;
    float m_smoothedGain = 0.72f;
    float m_smoothedCueGain = 0;
    std::atomic<bool> m_prepared {false};
    std::uint64_t m_order = 0;
};
