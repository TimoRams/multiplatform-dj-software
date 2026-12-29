#pragma once

#include "audio/AudioBusMixer.h"
#include "audio/AudioParameters.h"
#include "audio/LoudnessMeter.h"
#include "audio/SetRecorder.h"
#include "audio/SamplerAudioEngine.h"
#include "audio/DeckAudioPipeline.h"
#include "fx/FxTypes.h"
#include "platform/AudioThreadScheduling.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>

struct AudioEngineRealtimeStats {
    std::uint64_t allocationsFromAudioThread = 0;
    std::uint64_t bufferGrowthsFromAudioThread = 0;
    std::uint64_t blockingLockAttempts = 0;
    std::uint64_t invalidEndpointReads = 0;
    std::uint64_t staleGenerationReads = 0;
    std::uint64_t oversizedCallbacks = 0;
    std::uint64_t silentOversizedCallbacks = 0;
    std::uint64_t nonFiniteDeckBlocks = 0;
};

enum class AuxAudioDestination { Master, Headphones };

class IAuxAudioEndpoint {
public:
    virtual ~IAuxAudioEndpoint() = default;
    virtual AuxAudioDestination destination() const noexcept { return AuxAudioDestination::Master; }
    virtual void prepareAuxAudio(int maximumBlockSize, double sampleRate) = 0;
    virtual void releaseAuxAudio() = 0;
    virtual void mixAuxAudio(juce::AudioBuffer<float>& destinationBuffer,
                             juce::AudioBuffer<float>& scratchBuffer,
                             int numberOfSamples) noexcept = 0;
};

// Application-wide, audio-only summing endpoint. Registration and retirement are
// control-thread operations; getNextAudioBlock() never locks or allocates.
class AudioEngine final : public juce::AudioSource {
public:
    static constexpr std::size_t kMaximumDecks = 4;
    static constexpr int kProcessingChunkSize = 2048;

    class AuxRegistration final {
    public:
        AuxRegistration() = default;
        ~AuxRegistration();
        AuxRegistration(const AuxRegistration&) = delete;
        AuxRegistration& operator=(const AuxRegistration&) = delete;
        AuxRegistration(AuxRegistration&& other) noexcept;
        AuxRegistration& operator=(AuxRegistration&& other) noexcept;
        void reset() noexcept;
        [[nodiscard]] bool isValid() const noexcept { return m_bus != nullptr; }

    private:
        friend class AudioEngine;
        AuxRegistration(AudioEngine* bus, std::uint64_t generation,
                        IAuxAudioEndpoint* endpoint) noexcept;
        AudioEngine* m_bus = nullptr;
        IAuxAudioEndpoint* m_endpoint = nullptr;
        std::uint64_t m_generation = 0;
    };

    explicit AudioEngine(AudioPageCache& cache);
    ~AudioEngine() override;

    [[nodiscard]] AuxRegistration registerAuxEndpoint(IAuxAudioEndpoint& endpoint);
    [[nodiscard]] DeckAudioPipeline& deck(std::size_t index) noexcept;
    [[nodiscard]] const DeckAudioPipeline& deck(std::size_t index) const noexcept;
    void beginShutdown() noexcept;

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill) override;
    void renderWithMicrophone(const juce::AudioSourceChannelInfo& bufferToFill,
                              const float* monoInput);

    void registerCallback(juce::AudioDeviceManager& adm);
    void unregisterCallback(juce::AudioDeviceManager& adm);

    SetRecorder& recorder() noexcept { return m_recorder; }
    SamplerAudioEngine& sampler() noexcept { return m_sampler; }
    brockdj::rmx::RmxProcessor& rmx() noexcept { return m_masterMixer.rmx(); }
    // Hard mute of everything this computer sends to its audio device (link remotes).
    static void setOutputSilenced(bool silenced);
    static bool outputSilenced();
    static void setMasterVolume(float v);
    static void setAntiClipEnabled(bool enabled);
    static bool antiClipEnabled();
    static float gainReduction();
    static int limiterLatencySamples();
    static void setLibraryPlayback(bool enabled);
    static double callbackAverageUsec();
    static double callbackWorstUsec();
    static uint64_t callbackCount();
    static uint64_t callbackTotalUsec();
    static uint64_t callbackOverrunCount();
    static void resetCallbackStats();
    static void requestRealtimeThreadScheduling(
        int priority = platform::AudioThreadScheduling::kDefaultRealtimePriority) noexcept;
    [[nodiscard]] static platform::AudioThreadSchedulingStatus
        realtimeThreadSchedulingStatus() noexcept;

    static void setMicrophone(float gain, bool muted, bool talkover, bool booth, bool recording);
    static float microphonePeak() noexcept;
    static void setOutputRouting(int masterFirstCh, int boothFirstCh, int headphonesFirstCh);
    static int masterFirstChannel();
    static int boothFirstChannel();
    static int headphonesFirstChannel();

    static void setSplitCue(bool enabled);
    static void setMasterMono(bool enabled);
    static void setMasterCueEnabled(bool enabled);
    static bool masterCueEnabled();
    static void setHeadphoneMix(float mix);
    static float headphoneMix();
    static void setHeadphoneGain(float gain);
    static float headphoneGain();
    static void setPflEnabled(int deckIndex, bool enabled);
    static bool pflEnabled(int deckIndex);
    static void setDeckInputSuppressed(int deckIndex, bool suppressed);
    static bool deckInputSuppressed(int deckIndex);

    static void setCrossfaderPosition(float position);
    static void setCrossfaderRouting(float position, CrossfaderAssignment deckA,
                                    CrossfaderAssignment deckB);
    static void setCrossfaderCurve(CrossfaderCurve curve);
    static void setCrossfaderEffect(CrossfaderEffect effect, float amount);
    static void setAutomixBassCuts(float deckA, float deckB);
    static void setCrossfaderAssignment(int deckIndex, CrossfaderAssignment assignment);
    static void setMasterFx(EffectType type, float amount);
    static void configureMasterFx(EffectType type, float amount, float seconds, float parameter, int bandMask, bool falling = false);
    static void setMasterFxBeatGrid(bool enabled, double position, double duration);
    static void setMasterFxTiming(float externalDelaySeconds, float primaryParameter);

    // Lock-free snapshots published by the canonical audio graph. ON AIR is a
    // routing state (actual channel-fader gain × actual crossfader gain), not
    // an inference from transport state or signal level.
    [[nodiscard]] static bool deckOnAir(int deckIndex) noexcept;
    // Same routing gain as a 0..1 weight, used to pick the dominant deck in a blend.
    [[nodiscard]] static float deckAirGain(int deckIndex) noexcept;
    [[nodiscard]] static float deckTransitionCut(int deckIndex) noexcept;
    // Master peaks after master gain, before the protective limiter.
    // K-weighted 100 ms master energies (BS.1770) since the last call; UI thread only.
    template <typename Consumer>
    static int drainLoudnessBlocks(Consumer&& consumer) noexcept
    { return s_loudnessBlocks.drain(std::forward<Consumer>(consumer)); }
    struct StereoScopePoint {
        float left = 0.0f;
        float right = 0.0f;
    };
    static constexpr int kStereoScopeCapacity = 256;
    // Single UI reader. Audio capture is disabled while Development Controls are closed.
    static void setStereoScopeEnabled(bool enabled) noexcept;
    static int drainStereoScope(std::span<StereoScopePoint> points) noexcept;

    [[nodiscard]] static float masterVuL_s() noexcept;
    [[nodiscard]] static float masterVuR_s() noexcept;

    [[nodiscard]] float masterVuL() const noexcept
    { return masterVuL_s(); }
    [[nodiscard]] float masterVuR() const noexcept
    { return masterVuR_s(); }
    [[nodiscard]] bool masterClipDetected() const noexcept
    { return s_masterClipDetected.load(std::memory_order_relaxed); }
    static bool masterClipDetected_s();

    [[nodiscard]] AudioEngineRealtimeStats realtimeStats() const noexcept;
    [[nodiscard]] const juce::AudioBuffer<float>& masterTap() const noexcept
    { return m_masterBuf; }
    void resetRealtimeStats() noexcept;

private:
    void unregisterAux(std::uint64_t generation, IAuxAudioEndpoint* endpoint) noexcept;
    void waitForEndpointReaders() const noexcept;
    void processChunk(juce::AudioBuffer<float>& output, int outputStart, int samples,
                      double blockEndTimeSeconds,
                      const std::array<DeckAudioPipeline*, kMaximumDecks>& endpoints,
                      IAuxAudioEndpoint* aux,
                      const AudioParameters& parameters,
                      float& peakL, float& peakR,
                      float& minimumGainReduction) noexcept;

    std::array<std::unique_ptr<DeckAudioPipeline>, kMaximumDecks> m_decks;
    std::atomic<IAuxAudioEndpoint*> m_auxEndpoint { nullptr };
    std::atomic<std::uint64_t> m_auxGeneration { 0 };
    std::atomic<std::uint64_t> m_nextGeneration { 1 };
    mutable std::atomic<std::uint32_t> m_activeEndpointReaders { 0 };
    std::mutex m_registrationMutex;
    std::atomic<bool> m_shuttingDown { false };
    std::atomic<bool> m_isPrepared { false };
    std::atomic<double> m_sampleRate { 44100.0 };

    std::array<juce::AudioBuffer<float>, kMaximumDecks> m_deckBuffers;
    juce::AudioBuffer<float> m_masterBuf;
    juce::AudioBuffer<float> m_masterCueTap;
    juce::AudioBuffer<float> m_headphoneBuf;
    juce::AudioBuffer<float> m_previewScratch;
    juce::AudioBuffer<float> m_previewBus;
    juce::AudioBuffer<float> m_samplerCue;
    SamplerAudioEngine m_sampler;
    SetRecorder m_recorder;
    brockdj::audio::KWeightedBlockMeter m_loudnessMeter;
    MasterMixer m_masterMixer;
    HeadphoneBus m_headphoneBus;
    AudioOutputRouter m_outputRouter;
    struct InputSourcePlayer final : juce::AudioSourcePlayer {
        const float* input = nullptr;
        void audioDeviceIOCallbackWithContext(const float* const* inputs, int inputCount,
            float* const* outputs, int outputCount, int samples,
            const juce::AudioIODeviceCallbackContext& context) override;
    };
    InputSourcePlayer m_sourcePlayer;
    juce::AudioBuffer<float> m_microphoneMix;
    std::array<float, kProcessingChunkSize> m_microphone {};
    float m_microphoneEnvelope = 0.0f;
    float m_microphoneDuck = 1.0f;
    static std::atomic<float> s_microphonePeak;
    static std::atomic<bool> s_outputSilenced;

    std::atomic<std::uint64_t> m_allocationsRt { 0 };
    std::atomic<std::uint64_t> m_bufferGrowthsRt { 0 };
    std::atomic<std::uint64_t> m_blockingLocksRt { 0 };
    std::atomic<std::uint64_t> m_invalidEndpointReads { 0 };
    std::atomic<std::uint64_t> m_staleGenerationReads { 0 };
    std::atomic<std::uint64_t> m_oversizedCallbacks { 0 };
    std::atomic<std::uint64_t> m_silentOversizedCallbacks { 0 };
    std::atomic<std::uint64_t> m_nonFiniteDeckBlocks { 0 };

    static AudioParameterStore s_parameterStore;
    static std::atomic<float> s_gainReduction;
    static std::atomic<int> s_limiterLatencySamples;
    static std::atomic<uint64_t> s_callbackCount;
    static std::atomic<uint64_t> s_callbackTotalUsec;
    static std::atomic<uint64_t> s_callbackWorstUsec;
    static std::atomic<uint64_t> s_callbackOverruns;
    static std::atomic<bool> s_masterClipDetected;
    static std::array<std::atomic<bool>, kMaximumDecks> s_deckOnAir;
    static std::array<std::atomic<float>, kMaximumDecks> s_deckAirGain;
    static std::array<std::atomic<float>, kMaximumDecks> s_deckTransitionCut;
    static std::atomic<float> s_masterPeakSnapshotL;
    static std::atomic<float> s_masterPeakSnapshotR;
    static brockdj::audio::LoudnessBlockQueue s_loudnessBlocks;
    static void captureStereoScope(const juce::AudioBuffer<float>& master, int samples) noexcept;
    static std::atomic<bool> s_stereoScopeEnabled;
    static juce::AbstractFifo s_stereoScopeFifo;
    static std::array<StereoScopePoint, kStereoScopeCapacity> s_stereoScopePoints;
    static platform::AudioThreadScheduling s_audioThreadScheduling;
};
