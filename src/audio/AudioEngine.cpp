#include "audio/AudioEngine.h"
#include "audio/DeckChannelProcessor.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <utility>

AudioParameterStore AudioEngine::s_parameterStore;
std::atomic<float> AudioEngine::s_gainReduction { 1.0f };
std::atomic<int> AudioEngine::s_limiterLatencySamples { 0 };
std::atomic<uint64_t> AudioEngine::s_callbackCount { 0 };
std::atomic<uint64_t> AudioEngine::s_callbackTotalUsec { 0 };
std::atomic<uint64_t> AudioEngine::s_callbackWorstUsec { 0 };
std::atomic<uint64_t> AudioEngine::s_callbackOverruns { 0 };
std::atomic<bool> AudioEngine::s_masterClipDetected { false };
std::array<std::atomic<bool>, AudioEngine::kMaximumDecks> AudioEngine::s_deckOnAir {};
std::array<std::atomic<float>, AudioEngine::kMaximumDecks> AudioEngine::s_deckAirGain {};
std::array<std::atomic<float>, AudioEngine::kMaximumDecks> AudioEngine::s_deckTransitionCut {};
std::atomic<float> AudioEngine::s_masterPeakSnapshotL { 0.0f };
std::atomic<float> AudioEngine::s_masterPeakSnapshotR { 0.0f };
brockdj::audio::LoudnessBlockQueue AudioEngine::s_loudnessBlocks;
std::atomic<bool> AudioEngine::s_stereoScopeEnabled { false };
juce::AbstractFifo AudioEngine::s_stereoScopeFifo { kStereoScopeCapacity };
std::array<AudioEngine::StereoScopePoint, AudioEngine::kStereoScopeCapacity> AudioEngine::s_stereoScopePoints {};
platform::AudioThreadScheduling AudioEngine::s_audioThreadScheduling;

namespace {

class EndpointReadGuard final {
public:
    explicit EndpointReadGuard(std::atomic<std::uint32_t>& readers) noexcept
        : m_readers(readers)
    {
        m_readers.fetch_add(1, std::memory_order_seq_cst);
    }
    ~EndpointReadGuard()
    {
        m_readers.fetch_sub(1, std::memory_order_seq_cst);
    }

private:
    std::atomic<std::uint32_t>& m_readers;
};

bool sanitizeStereo(juce::AudioBuffer<float>& buffer, int samples) noexcept
{
    bool foundNonFinite = false;
    for (int channel = 0; channel < std::min(2, buffer.getNumChannels()); ++channel) {
        float* data = buffer.getWritePointer(channel);
        for (int sample = 0; sample < samples; ++sample) {
            if (!std::isfinite(data[sample])) {
                data[sample] = 0.0f;
                foundNonFinite = true;
            }
        }
    }
    return foundNonFinite;
}

bool containsNonFiniteStereo(const juce::AudioBuffer<float>& buffer, int samples) noexcept
{
    if (buffer.getNumChannels() < 1 || buffer.getNumSamples() < samples)
        return false;
    for (int channel = 0; channel < std::min(2, buffer.getNumChannels()); ++channel) {
        const float* data = buffer.getReadPointer(channel);
        for (int sample = 0; sample < samples; ++sample)
            if (!std::isfinite(data[sample]))
                return true;
    }
    return false;
}

} // namespace

AudioEngine::AuxRegistration::AuxRegistration(AudioEngine* bus, std::uint64_t generation,
                                               IAuxAudioEndpoint* endpoint) noexcept
    : m_bus(bus), m_endpoint(endpoint), m_generation(generation)
{
}

AudioEngine::AuxRegistration::~AuxRegistration()
{
    reset();
}

AudioEngine::AuxRegistration::AuxRegistration(AuxRegistration&& other) noexcept
    : m_bus(std::exchange(other.m_bus, nullptr))
    , m_endpoint(std::exchange(other.m_endpoint, nullptr))
    , m_generation(std::exchange(other.m_generation, 0))
{
}

AudioEngine::AuxRegistration& AudioEngine::AuxRegistration::operator=(
    AuxRegistration&& other) noexcept
{
    if (this != &other) {
        reset();
        m_bus = std::exchange(other.m_bus, nullptr);
        m_endpoint = std::exchange(other.m_endpoint, nullptr);
        m_generation = std::exchange(other.m_generation, 0);
    }
    return *this;
}

void AudioEngine::AuxRegistration::reset() noexcept
{
    if (m_bus)
        m_bus->unregisterAux(m_generation, m_endpoint);
    m_bus = nullptr;
    m_endpoint = nullptr;
    m_generation = 0;
}

std::atomic<float> AudioEngine::s_microphonePeak {0.0f};
std::atomic<bool> AudioEngine::s_outputSilenced {false};

void AudioEngine::setMicrophone(float gain, bool muted, bool talkover, bool booth, bool recording)
{
    s_parameterStore.update([=](AudioParameters& p) {
        p.microphoneGain = gain;
        p.microphoneMuted = muted;
        p.microphoneTalkover = talkover;
        p.microphoneToBooth = booth;
        p.microphoneToRecording = recording;
    });
}

float AudioEngine::microphonePeak() noexcept
{
    return s_microphonePeak.load(std::memory_order_relaxed);
}

void AudioEngine::InputSourcePlayer::audioDeviceIOCallbackWithContext(
    const float* const* inputs, int inputCount, float* const* outputs, int outputCount,
    int samples, const juce::AudioIODeviceCallbackContext& context)
{
    for (int i = 0; i < inputCount && !input; ++i)
        input = inputs[i];
    // Keep hardware input separate from the output buffers passed to the mixer.
    juce::AudioSourcePlayer::audioDeviceIOCallbackWithContext(
        nullptr, 0, outputs, outputCount, samples, context);
    input = nullptr;
}

AudioEngine::AudioEngine(AudioPageCache& cache)
{
    for (auto& pipeline : m_decks)
        pipeline = std::make_unique<DeckAudioPipeline>(cache);
}

AudioEngine::~AudioEngine()
{
    beginShutdown();
    m_sourcePlayer.setSource(nullptr);
}

DeckAudioPipeline& AudioEngine::deck(std::size_t index) noexcept
{
    jassert(index < m_decks.size());
    return *m_decks[std::min(index, m_decks.size() - 1)];
}

const DeckAudioPipeline& AudioEngine::deck(std::size_t index) const noexcept
{
    jassert(index < m_decks.size());
    return *m_decks[std::min(index, m_decks.size() - 1)];
}

AudioEngine::AuxRegistration AudioEngine::registerAuxEndpoint(IAuxAudioEndpoint& endpoint)
{
    std::lock_guard lock(m_registrationMutex);
    if (m_shuttingDown.load(std::memory_order_acquire)
        || m_auxEndpoint.load(std::memory_order_acquire))
        return {};

    if (m_isPrepared.load(std::memory_order_acquire))
        endpoint.prepareAuxAudio(kProcessingChunkSize,
                                 m_sampleRate.load(std::memory_order_acquire));

    const std::uint64_t generation = m_nextGeneration.fetch_add(1, std::memory_order_relaxed);
    m_auxGeneration.store(generation, std::memory_order_release);
    m_auxEndpoint.store(&endpoint, std::memory_order_release);
    return {this, generation, &endpoint};
}

void AudioEngine::unregisterAux(std::uint64_t generation,
                                IAuxAudioEndpoint* endpoint) noexcept
{
    if (!endpoint)
        return;
    {
        std::lock_guard lock(m_registrationMutex);
        if (m_auxGeneration.load(std::memory_order_acquire) != generation
            || m_auxEndpoint.load(std::memory_order_acquire) != endpoint)
            return;
        m_auxEndpoint.store(nullptr, std::memory_order_seq_cst);
        m_auxGeneration.fetch_add(1, std::memory_order_acq_rel);
    }
    waitForEndpointReaders();
}

void AudioEngine::waitForEndpointReaders() const noexcept
{
    while (m_activeEndpointReaders.load(std::memory_order_seq_cst) != 0)
        std::this_thread::yield();
}

void AudioEngine::beginShutdown() noexcept
{
    m_recorder.stopRecording();
    m_shuttingDown.store(true, std::memory_order_release);
    {
        std::lock_guard lock(m_registrationMutex);
        m_auxEndpoint.store(nullptr, std::memory_order_seq_cst);
        m_auxGeneration.fetch_add(1, std::memory_order_acq_rel);
    }
    waitForEndpointReaders();
}

void AudioEngine::registerCallback(juce::AudioDeviceManager& adm)
{
    m_sourcePlayer.setSource(this);
    adm.addAudioCallback(&m_sourcePlayer);
}

void AudioEngine::unregisterCallback(juce::AudioDeviceManager& adm)
{
    adm.removeAudioCallback(&m_sourcePlayer);
    m_sourcePlayer.setSource(nullptr);
    waitForEndpointReaders();
}

void AudioEngine::prepareToPlay(int, double sampleRate)
{
    s_audioThreadScheduling.reset();
    const double validRate = std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
    m_sampleRate.store(validRate, std::memory_order_release);
    m_recorder.configure(validRate);
    m_loudnessMeter.prepare(validRate);

    for (auto& buffer : m_deckBuffers)
        buffer.setSize(2, kProcessingChunkSize, false, true, true);
    m_masterBuf.setSize(2, kProcessingChunkSize, false, true, true);
    m_microphoneMix.setSize(2, kProcessingChunkSize, false, true, true);
    m_microphoneEnvelope = 0.0f;
    m_microphoneDuck = 1.0f;
    s_microphonePeak.store(0.0f, std::memory_order_relaxed);
    m_masterCueTap.setSize(2, kProcessingChunkSize, false, true, true);
    m_headphoneBuf.setSize(2, kProcessingChunkSize, false, true, true);
    m_previewScratch.setSize(2, kProcessingChunkSize, false, true, true);
    m_previewBus.setSize(2, kProcessingChunkSize, false, true, true);
    m_samplerCue.setSize(2, kProcessingChunkSize, false, true, true);
    m_sampler.prepare(kProcessingChunkSize, validRate);
    m_masterMixer.prepare(validRate, kProcessingChunkSize);
    m_headphoneBus.prepare(validRate, kProcessingChunkSize);
    s_limiterLatencySamples.store(m_masterMixer.limiterLatencySamples(),
                                  std::memory_order_relaxed);

    EndpointReadGuard guard(m_activeEndpointReaders);
    for (auto& pipeline : m_decks)
        pipeline->prepareToPlay(kProcessingChunkSize, validRate);
    if (auto* aux = m_auxEndpoint.load(std::memory_order_seq_cst))
        aux->prepareAuxAudio(kProcessingChunkSize, validRate);
    m_isPrepared.store(true, std::memory_order_release);
}

void AudioEngine::releaseResources()
{
    s_microphonePeak.store(0.0f, std::memory_order_relaxed);
    m_sampler.release();
    m_recorder.configure(0);
    m_isPrepared.store(false, std::memory_order_release);
    EndpointReadGuard guard(m_activeEndpointReaders);
    for (auto& pipeline : m_decks)
        pipeline->releaseResources();
    if (auto* aux = m_auxEndpoint.load(std::memory_order_seq_cst))
        aux->releaseAuxAudio();
    s_masterPeakSnapshotL.store(0.0f, std::memory_order_release);
    s_masterPeakSnapshotR.store(0.0f, std::memory_order_release);
    for (auto& state : s_deckOnAir)
        state.store(false, std::memory_order_release);
    for (auto& gain : s_deckAirGain)
        gain.store(0.0f, std::memory_order_release);
    for (auto& cut : s_deckTransitionCut)
        cut.store(0.0f, std::memory_order_relaxed);
}

void AudioEngine::getNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill)
{
    renderWithMicrophone(bufferToFill, m_sourcePlayer.input);
}

void AudioEngine::renderWithMicrophone(const juce::AudioSourceChannelInfo& bufferToFill,
                                       const float* monoInput)
{
    const juce::ScopedNoDenormals noDenormals;
    // A computer that only remote-controls another one must never make a sound:
    // whatever the render below produces is cleared again on every exit path.
    struct SilenceGuard {
        const juce::AudioSourceChannelInfo& info;
        ~SilenceGuard()
        {
            if (s_outputSilenced.load(std::memory_order_relaxed)) {
                info.clearActiveBufferRegion();
                s_microphonePeak.store(0.0f, std::memory_order_relaxed);
            }
        }
    } silenceGuard {bufferToFill};
    s_audioThreadScheduling.observeCallbackThread();
    const auto callbackStartTicks = juce::Time::getHighResolutionTicks();
    auto* output = bufferToFill.buffer;
    const int start = bufferToFill.startSample;
    const int totalSamples = bufferToFill.numSamples;
    if (!output || totalSamples <= 0 || start < 0
        || start > output->getNumSamples()
        || totalSamples > output->getNumSamples() - start)
        return;

    if (!m_isPrepared.load(std::memory_order_acquire)) {
        bufferToFill.clearActiveBufferRegion();
        return;
    }

    if (totalSamples > kProcessingChunkSize)
        m_oversizedCallbacks.fetch_add(1, std::memory_order_relaxed);

    EndpointReadGuard guard(m_activeEndpointReaders);
    std::array<DeckAudioPipeline*, kMaximumDecks> endpoints {};
    for (std::size_t index = 0; index < kMaximumDecks; ++index)
        endpoints[index] = m_decks[index].get();
    const auto auxGenerationBefore = m_auxGeneration.load(std::memory_order_acquire);
    auto* aux = m_auxEndpoint.load(std::memory_order_seq_cst);
    const auto auxGenerationAfter = m_auxGeneration.load(std::memory_order_acquire);
    if (aux && (auxGenerationBefore == 0 || auxGenerationBefore != auxGenerationAfter)) {
        m_staleGenerationReads.fetch_add(1, std::memory_order_relaxed);
        aux = nullptr;
    }

    float callbackPeakL = 0.0f;
    float callbackPeakR = 0.0f;
    float minimumGainReduction = 1.0f;
    const AudioParameters parameters = s_parameterStore.snapshot();
    s_limiterLatencySamples.store(parameters.libraryPlayback ? 0 : m_masterMixer.limiterLatencySamples(),
                                  std::memory_order_relaxed);
    const double callbackTime = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double sampleRate = m_sampleRate.load(std::memory_order_relaxed);
    for (int offset = 0; offset < totalSamples; offset += kProcessingChunkSize) {
        const int chunkSamples = std::min(kProcessingChunkSize, totalSamples - offset);
        if (monoInput)
            std::copy_n(monoInput + offset, chunkSamples, m_microphone.begin());
        else
            std::fill_n(m_microphone.begin(), chunkSamples, 0.0f);
        for (int channel = 0; channel < output->getNumChannels(); ++channel)
            output->clear(channel, start + offset, chunkSamples);
        processChunk(*output, start + offset, chunkSamples,
                     callbackTime + (offset + chunkSamples) / sampleRate,
                     endpoints, aux, parameters,
                     callbackPeakL, callbackPeakR, minimumGainReduction);
    }

    s_masterPeakSnapshotL.store(callbackPeakL, std::memory_order_release);
    s_masterPeakSnapshotR.store(callbackPeakR, std::memory_order_release);

    // Use the gains that the audio graph actually reached after its click-free
    // ramps. THRU is naturally represented by a crossfader gain of one.
    constexpr float kRoutingEpsilon = 1.0e-4f;
    for (std::size_t index = 0; index < kMaximumDecks; ++index) {
        const auto* endpoint = endpoints[index];
        const float channelGain = endpoint && endpoint->mixerPtr()
            ? endpoint->mixer().channelFaderGain() : 0.0f;
        s_deckTransitionCut[index].store(parameters.libraryPlayback || parameters.deckInputSuppressed[index]
            ? 0.0f : m_masterMixer.transitionCut(index), std::memory_order_relaxed);
        if (parameters.libraryPlayback) {
            s_deckOnAir[index].store(index == 0 && parameters.masterGain > kRoutingEpsilon,
                                     std::memory_order_release);
            s_deckAirGain[index].store(index == 0 ? parameters.masterGain : 0.0f,
                                      std::memory_order_relaxed);
            continue;
        }
        const float crossfaderGain = m_masterMixer.crossfaderGain(index);
        s_deckOnAir[index].store(channelGain > kRoutingEpsilon
                                    && crossfaderGain > kRoutingEpsilon,
                                std::memory_order_release);
        s_deckAirGain[index].store(channelGain * crossfaderGain, std::memory_order_relaxed);
    }
    s_masterClipDetected.store(callbackPeakL > 1.001f || callbackPeakR > 1.001f,
                               std::memory_order_relaxed);
    s_gainReduction.store(parameters.limiterEnabled ? minimumGainReduction : 1.0f,
                          std::memory_order_relaxed);

    const auto elapsedTicks = juce::Time::getHighResolutionTicks() - callbackStartTicks;
    const auto frequency = juce::Time::getHighResolutionTicksPerSecond();
    const uint64_t elapsedUsec = frequency > 0
        ? static_cast<uint64_t>((static_cast<long double>(elapsedTicks) * 1000000.0L)
                                / static_cast<long double>(frequency))
        : 0;
    s_callbackCount.fetch_add(1, std::memory_order_relaxed);
    s_callbackTotalUsec.fetch_add(elapsedUsec, std::memory_order_relaxed);
    uint64_t observedWorst = s_callbackWorstUsec.load(std::memory_order_relaxed);
    while (elapsedUsec > observedWorst
           && !s_callbackWorstUsec.compare_exchange_weak(observedWorst, elapsedUsec,
                                                         std::memory_order_relaxed,
                                                         std::memory_order_relaxed)) {
    }
    const double rate = m_sampleRate.load(std::memory_order_relaxed);
    if (rate > 0.0) {
        const uint64_t budgetUsec = static_cast<uint64_t>(
            static_cast<double>(totalSamples) * 1000000.0 / rate);
        if (budgetUsec > 0 && elapsedUsec > budgetUsec)
            s_callbackOverruns.fetch_add(1, std::memory_order_relaxed);
    }
}

bool AudioEngine::deckOnAir(int deckIndex) noexcept
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return false;
    return s_deckOnAir[static_cast<std::size_t>(deckIndex)].load(std::memory_order_acquire);
}

float AudioEngine::deckAirGain(int deckIndex) noexcept
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return 0.0f;
    return s_deckAirGain[static_cast<std::size_t>(deckIndex)].load(std::memory_order_relaxed);
}

float AudioEngine::deckTransitionCut(int deckIndex) noexcept
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return 0.0f;
    return s_deckTransitionCut[static_cast<std::size_t>(deckIndex)].load(std::memory_order_relaxed);
}

float AudioEngine::masterVuL_s() noexcept
{
    return s_masterPeakSnapshotL.load(std::memory_order_acquire);
}

float AudioEngine::masterVuR_s() noexcept
{
    return s_masterPeakSnapshotR.load(std::memory_order_acquire);
}

void AudioEngine::processChunk(
    juce::AudioBuffer<float>& output, int outputStart, int samples,
    double blockEndTimeSeconds,
    const std::array<DeckAudioPipeline*, kMaximumDecks>& endpoints,
    IAuxAudioEndpoint* aux, const AudioParameters& parameters,
    float& peakL, float& peakR,
    float& minimumGainReduction) noexcept
{
    std::array<const juce::AudioBuffer<float>*, kMaximumDecks> programs {};
    std::array<const juce::AudioBuffer<float>*, kMaximumDecks> tailReturns {};
    std::array<const juce::AudioBuffer<float>*, kMaximumDecks> pfl {};
    for (std::size_t index = 0; index < endpoints.size(); ++index) {
        auto* endpoint = endpoints[index];
        if (!endpoint || !endpoint->hasEverHadTrack())
            continue;
        auto& deckBuffer = m_deckBuffers[index];
        deckBuffer.clear(0, 0, samples);
        deckBuffer.clear(1, 0, samples);
        juce::AudioSourceChannelInfo info(&deckBuffer, 0, samples);
        endpoint->getNextAudioBlockAtTime(info, blockEndTimeSeconds,
                                          parameters.libraryPlayback && index == 0);
        if (parameters.libraryPlayback)
            continue;
        bool nonFinite = sanitizeStereo(deckBuffer, samples);
        const auto& preFader = endpoint->preFaderBuffer();
        if (preFader.getNumChannels() < 1 || preFader.getNumSamples() < samples) {
            m_invalidEndpointReads.fetch_add(1, std::memory_order_relaxed);
        } else {
            nonFinite = containsNonFiniteStereo(preFader, samples) || nonFinite;
        }
        if (nonFinite)
            m_nonFiniteDeckBlocks.fetch_add(1, std::memory_order_relaxed);
        programs[index] = &deckBuffer;
        tailReturns[index] = &endpoint->postFaderTailBuffer();
        pfl[index] = &preFader;
    }

    const bool privateHeadphones = parameters.headphonesFirstChannel > 0
        && (parameters.masterFirstChannel <= 0 || std::abs(parameters.headphonesFirstChannel - parameters.masterFirstChannel) >= 2)
        && (parameters.boothFirstChannel <= 0 || std::abs(parameters.headphonesFirstChannel - parameters.boothFirstChannel) >= 2);
    if (parameters.libraryPlayback) {
        for (int channel = 0; channel < 2; ++channel) {
            auto* direct = m_masterBuf.getWritePointer(channel);
            const float* deck = endpoints[0] && endpoints[0]->hasEverHadTrack()
                ? m_deckBuffers[0].getReadPointer(channel) : nullptr;
            for (int sample = 0; sample < samples; ++sample) {
                const float value = deck ? deck[sample] * parameters.masterGain : 0.0f;
                direct[sample] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
            }
        }
        peakL = std::max(peakL, m_masterBuf.getMagnitude(0, 0, samples));
        peakR = std::max(peakR, m_masterBuf.getMagnitude(1, 0, samples));
        s_microphonePeak.store(0.0f, std::memory_order_relaxed);
        m_recorder.capture(m_masterBuf, samples);
        m_loudnessMeter.process(m_masterBuf.getReadPointer(0), m_masterBuf.getReadPointer(1), samples,
                                [](double energy) { s_loudnessBlocks.push(static_cast<float>(energy)); });
        captureStereoScope(m_masterBuf, samples);
        AudioOutputRouter::writeStereo(m_masterBuf, output, outputStart, samples,
                                       parameters.masterFirstChannel);
        if (aux && privateHeadphones && aux->destination() == AuxAudioDestination::Headphones) {
            m_previewBus.clear(0, 0, samples);
            m_previewBus.clear(1, 0, samples);
            aux->mixAuxAudio(m_previewBus, m_previewScratch, samples);
            m_previewBus.applyGain(0, samples, parameters.headphoneGain);
            AudioOutputRouter::writeStereo(m_previewBus, output, outputStart, samples,
                                           parameters.headphonesFirstChannel);
        }
        return;
    }

    m_masterMixer.mixPrograms(programs, tailReturns, parameters, m_masterBuf, samples);
    m_previewBus.clear(0, 0, samples);
    m_previewBus.clear(1, 0, samples);
    if (aux) {
        const auto destination = aux->destination();
        if (destination != AuxAudioDestination::Headphones || privateHeadphones)
            aux->mixAuxAudio(destination == AuxAudioDestination::Headphones
                                ? m_previewBus : m_masterBuf, m_previewScratch, samples);
    }
    m_samplerCue.clear(0, 0, samples);
    m_samplerCue.clear(1, 0, samples);
    m_sampler.render(m_masterBuf, m_samplerCue, samples,
                     blockEndTimeSeconds - samples / m_sampleRate.load(std::memory_order_relaxed));
    if (privateHeadphones)
        for (int ch = 0; ch < 2; ++ch) m_previewBus.addFrom(ch, 0, m_samplerCue, ch, 0, samples);
    float micPeak = 0.0f;
    const double sampleRate = m_sampleRate.load(std::memory_order_relaxed);
    const auto smoothing = [sampleRate](double seconds) {
        return static_cast<float>(-std::expm1(-1.0 / (sampleRate * seconds)));
    };
    const float attack = smoothing(0.015);
    const float release = smoothing(0.25);
    for (int i = 0; i < samples; ++i) {
        const float input = std::isfinite(m_microphone[i]) ? m_microphone[i] : 0.0f;
        micPeak = std::max(micPeak, std::abs(input));
        const float mic = parameters.microphoneMuted ? 0.0f
            : std::clamp(input * parameters.microphoneGain, -1.0f, 1.0f);
        m_microphone[i] = mic;
        const float magnitude = std::abs(mic);
        m_microphoneEnvelope += (magnitude - m_microphoneEnvelope)
            * (magnitude > m_microphoneEnvelope ? attack : release);
        const float target = parameters.microphoneTalkover && m_microphoneEnvelope > 0.025f
            ? 0.25f : 1.0f;
        m_microphoneDuck += (target - m_microphoneDuck)
            * (target < m_microphoneDuck ? attack : release);
        for (int channel = 0; channel < 2; ++channel)
            m_masterBuf.getWritePointer(channel)[i] *= m_microphoneDuck;
    }
    s_microphonePeak.store(micPeak, std::memory_order_relaxed);
    sanitizeStereo(m_masterBuf, samples);
    // The master cue tap is refreshed unconditionally: the headphone bus fades
    // it in and out across a block, and fading through a buffer that stopped
    // being written the moment MASTER CUE was switched off would click.
    m_masterMixer.finalize(parameters, m_masterBuf, samples, &m_masterCueTap);
    for (int channel = 0; channel < 2; ++channel) {
        const float* music = m_masterBuf.getReadPointer(channel);
        float* combined = m_microphoneMix.getWritePointer(channel);
        for (int i = 0; i < samples; ++i)
            combined[i] = m_microphone[i] == 0.0f ? music[i]
                : std::clamp(music[i] + m_microphone[i], -1.0f, 1.0f);
    }
    m_recorder.capture(parameters.microphoneToRecording ? m_microphoneMix : m_masterBuf, samples);
    // Loudness is measured on what actually leaves the master (after the limiter).
    m_loudnessMeter.process(m_masterBuf.getReadPointer(0), m_masterBuf.getReadPointer(1), samples,
                            [](double energy) { s_loudnessBlocks.push(static_cast<float>(energy)); });
    const auto& meter = m_masterMixer.meter();
    // Meter the requested master level before protection so enabling the
    // limiter cannot conceal overloads. Audio output still uses the limited buffer.
    peakL = std::max(peakL, meter.preLimiterPeakL);
    peakR = std::max(peakR, meter.preLimiterPeakR);
    minimumGainReduction = std::min(minimumGainReduction, meter.minimumGainReduction);

    m_headphoneBus.mix(pfl, m_masterCueTap, parameters,
                       m_headphoneBuf, samples, &m_previewBus);
    captureStereoScope(m_microphoneMix, samples);
    m_outputRouter.write(m_microphoneMix, m_headphoneBuf, parameters,
                         output, outputStart, samples,
                         parameters.microphoneToBooth ? nullptr : &m_masterBuf);
}

void AudioEngine::setStereoScopeEnabled(bool enabled) noexcept
{
    if (s_stereoScopeEnabled.load(std::memory_order_relaxed) == enabled)
        return;
    if (!enabled)
        s_stereoScopeEnabled.store(false, std::memory_order_relaxed);
    { const auto discarded = s_stereoScopeFifo.read(kStereoScopeCapacity); }
    if (enabled)
        s_stereoScopeEnabled.store(true, std::memory_order_relaxed);
}

int AudioEngine::drainStereoScope(std::span<StereoScopePoint> points) noexcept
{
    const auto read = s_stereoScopeFifo.read(static_cast<int>(std::min<std::size_t>(points.size(), kStereoScopeCapacity)));
    int count = 0;
    read.forEach([&](int index) { points[count++] = s_stereoScopePoints[index]; });
    return count;
}

void AudioEngine::captureStereoScope(const juce::AudioBuffer<float>& master, int samples) noexcept
{
    if (!s_stereoScopeEnabled.load(std::memory_order_relaxed))
        return;

    constexpr int stride = 19;
    const auto write = s_stereoScopeFifo.write((samples + stride - 1) / stride);
    const auto* left = master.getReadPointer(0);
    const auto* right = master.getReadPointer(1);
    int sample = 0;
    write.forEach([&](int index) {
        s_stereoScopePoints[index] = {left[sample], right[sample]};
        sample += stride;
    });
}

void AudioEngine::setOutputSilenced(bool silenced)
{
    s_outputSilenced.store(silenced, std::memory_order_relaxed);
}

bool AudioEngine::outputSilenced()
{
    return s_outputSilenced.load(std::memory_order_relaxed);
}

void AudioEngine::setMasterVolume(float value)
{
    s_parameterStore.update([value](AudioParameters& p) {
        p.masterGain = std::clamp(value, 0.0f, 1.5f);
    });
}

void AudioEngine::setAntiClipEnabled(bool enabled)
{
    s_parameterStore.update([enabled](AudioParameters& p) { p.limiterEnabled = enabled; });
}

bool AudioEngine::antiClipEnabled()
{
    return s_parameterStore.controlSnapshot().limiterEnabled;
}

float AudioEngine::gainReduction()
{
    return s_gainReduction.load(std::memory_order_relaxed);
}

int AudioEngine::limiterLatencySamples()
{
    return s_limiterLatencySamples.load(std::memory_order_relaxed);
}

void AudioEngine::setLibraryPlayback(bool enabled)
{
    s_parameterStore.update([enabled](AudioParameters& p) { p.libraryPlayback = enabled; });
}

double AudioEngine::callbackAverageUsec()
{
    const uint64_t count = s_callbackCount.load(std::memory_order_relaxed);
    return count == 0 ? 0.0
                      : static_cast<double>(s_callbackTotalUsec.load(std::memory_order_relaxed))
                            / static_cast<double>(count);
}

double AudioEngine::callbackWorstUsec()
{
    return static_cast<double>(s_callbackWorstUsec.load(std::memory_order_relaxed));
}

uint64_t AudioEngine::callbackCount()
{
    return s_callbackCount.load(std::memory_order_relaxed);
}

uint64_t AudioEngine::callbackTotalUsec()
{
    return s_callbackTotalUsec.load(std::memory_order_relaxed);
}

uint64_t AudioEngine::callbackOverrunCount()
{
    return s_callbackOverruns.load(std::memory_order_relaxed);
}

void AudioEngine::requestRealtimeThreadScheduling(int priority) noexcept
{
    s_audioThreadScheduling.requestRealtimePriority(priority);
}

platform::AudioThreadSchedulingStatus AudioEngine::realtimeThreadSchedulingStatus() noexcept
{
    return s_audioThreadScheduling.status();
}

void AudioEngine::resetCallbackStats()
{
    s_callbackCount.store(0, std::memory_order_relaxed);
    s_callbackTotalUsec.store(0, std::memory_order_relaxed);
    s_callbackWorstUsec.store(0, std::memory_order_relaxed);
    s_callbackOverruns.store(0, std::memory_order_relaxed);
}

void AudioEngine::setOutputRouting(int master, int booth, int headphones)
{
    s_parameterStore.update([master, booth, headphones](AudioParameters& p) {
        p.masterFirstChannel = master;
        p.boothFirstChannel = booth;
        p.headphonesFirstChannel = headphones;
    });
}

int AudioEngine::masterFirstChannel()
{
    return s_parameterStore.controlSnapshot().masterFirstChannel;
}

int AudioEngine::boothFirstChannel()
{
    return s_parameterStore.controlSnapshot().boothFirstChannel;
}

int AudioEngine::headphonesFirstChannel()
{
    return s_parameterStore.controlSnapshot().headphonesFirstChannel;
}

void AudioEngine::setSplitCue(bool enabled)
{
    s_parameterStore.update([enabled](AudioParameters& p) { p.splitCue = enabled; });
}
void AudioEngine::setMasterMono(bool enabled)
{
    s_parameterStore.update([enabled](AudioParameters& p) { p.masterMono = enabled; });
}

void AudioEngine::setMasterCueEnabled(bool enabled)
{
    s_parameterStore.update([enabled](AudioParameters& p) { p.masterCueEnabled = enabled; });
}

bool AudioEngine::masterCueEnabled()
{
    return s_parameterStore.controlSnapshot().masterCueEnabled;
}

void AudioEngine::setHeadphoneMix(float mix)
{
    s_parameterStore.update([mix](AudioParameters& p) {
        p.headphoneMix = std::clamp(mix, 0.0f, 1.0f);
    });
}

float AudioEngine::headphoneMix()
{
    return s_parameterStore.controlSnapshot().headphoneMix;
}

void AudioEngine::setHeadphoneGain(float gain)
{
    s_parameterStore.update([gain](AudioParameters& p) {
        p.headphoneGain = std::clamp(gain, 0.0f, 2.0f);
    });
}

float AudioEngine::headphoneGain()
{
    return s_parameterStore.controlSnapshot().headphoneGain;
}

void AudioEngine::setPflEnabled(int deckIndex, bool enabled)
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return;
    s_parameterStore.update([deckIndex, enabled](AudioParameters& p) {
        p.pflEnabled[static_cast<std::size_t>(deckIndex)] = enabled;
    });
}

bool AudioEngine::pflEnabled(int deckIndex)
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return false;
    return s_parameterStore.controlSnapshot().pflEnabled[
        static_cast<std::size_t>(deckIndex)];
}

void AudioEngine::setDeckInputSuppressed(int deckIndex, bool suppressed)
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return;
    s_parameterStore.update([deckIndex, suppressed](AudioParameters& p) {
        p.deckInputSuppressed[static_cast<std::size_t>(deckIndex)] = suppressed;
    });
}

bool AudioEngine::deckInputSuppressed(int deckIndex)
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return false;
    return s_parameterStore.controlSnapshot().deckInputSuppressed[
        static_cast<std::size_t>(deckIndex)];
}

void AudioEngine::setCrossfaderPosition(float position)
{
    s_parameterStore.update([position](AudioParameters& p) {
        p.crossfaderPosition = std::clamp(position, -1.0f, 1.0f);
    });
}

void AudioEngine::setCrossfaderRouting(float position, CrossfaderAssignment deckA,
                                     CrossfaderAssignment deckB)
{
    s_parameterStore.update([=](AudioParameters& p) {
        p.crossfaderPosition = std::clamp(position, -1.0f, 1.0f);
        p.crossfaderAssignments[0] = deckA;
        p.crossfaderAssignments[1] = deckB;
    });
}

void AudioEngine::setCrossfaderCurve(CrossfaderCurve curve)
{
    s_parameterStore.update([curve](AudioParameters& p) { p.crossfaderCurve = curve; });
}

void AudioEngine::setCrossfaderEffect(CrossfaderEffect effect, float amount)
{
    s_parameterStore.update([=](AudioParameters& p) {
        p.crossfaderEffect = effect;
        p.crossfaderEffectAmount = std::clamp(amount, 0.0f, 1.0f);
    });
}

void AudioEngine::setAutomixBassCuts(float deckA, float deckB)
{
    s_parameterStore.update([=](AudioParameters& p) {
        p.automixBassCuts = {std::clamp(deckA, 0.0f, 1.0f), std::clamp(deckB, 0.0f, 1.0f)};
    });
}

void AudioEngine::setCrossfaderAssignment(int deckIndex,
                                          CrossfaderAssignment assignment)
{
    if (deckIndex < 0 || deckIndex >= static_cast<int>(kMaximumDecks))
        return;
    s_parameterStore.update([deckIndex, assignment](AudioParameters& p) {
        p.crossfaderAssignments[static_cast<std::size_t>(deckIndex)] = assignment;
    });
}

void AudioEngine::setMasterFx(EffectType type, float amount)
{
    s_parameterStore.update([type, amount](AudioParameters& parameters) {
        parameters.masterFxType = static_cast<int>(type);
        parameters.masterFxAmount = std::clamp(amount, 0.0f, 1.0f);
    });
}

void AudioEngine::configureMasterFx(EffectType type, float amount, float seconds,
                                    float parameter, int bandMask, bool falling)
{
    s_parameterStore.update([=](AudioParameters& parameters) {
        parameters.masterFxType = static_cast<int>(type);
        parameters.masterFxAmount = std::clamp(amount, 0.0f, 1.0f);
        parameters.masterFxExternalDelaySeconds = seconds;
        parameters.masterFxFalling = falling;
        parameters.masterFxPrimaryParameter = std::clamp(parameter, 0.0f, 1.0f);
        parameters.masterFxBandMask = bandMask & 7;
    });
}

void AudioEngine::setMasterFxBeatGrid(bool enabled, double position, double duration)
{
    s_parameterStore.update([=](AudioParameters& parameters) {
        parameters.masterFxQuantize = enabled;
        parameters.masterFxBeatPosition = position;
        parameters.masterFxBeatDuration = duration;
    });
}

void AudioEngine::setMasterFxTiming(float externalDelaySeconds, float primaryParameter)
{
    s_parameterStore.update([externalDelaySeconds, primaryParameter](AudioParameters& parameters) {
        parameters.masterFxExternalDelaySeconds = externalDelaySeconds;
        parameters.masterFxFalling = false;
        parameters.masterFxPrimaryParameter = std::clamp(primaryParameter, 0.0f, 1.0f);
    });
}

bool AudioEngine::masterClipDetected_s()
{
    return s_masterClipDetected.load(std::memory_order_relaxed);
}

AudioEngineRealtimeStats AudioEngine::realtimeStats() const noexcept
{
    return {
        m_allocationsRt.load(std::memory_order_relaxed),
        m_bufferGrowthsRt.load(std::memory_order_relaxed),
        m_blockingLocksRt.load(std::memory_order_relaxed),
        m_invalidEndpointReads.load(std::memory_order_relaxed),
        m_staleGenerationReads.load(std::memory_order_relaxed),
        m_oversizedCallbacks.load(std::memory_order_relaxed),
        m_silentOversizedCallbacks.load(std::memory_order_relaxed),
        m_nonFiniteDeckBlocks.load(std::memory_order_relaxed)
    };
}

void AudioEngine::resetRealtimeStats() noexcept
{
    m_allocationsRt.store(0, std::memory_order_relaxed);
    m_bufferGrowthsRt.store(0, std::memory_order_relaxed);
    m_blockingLocksRt.store(0, std::memory_order_relaxed);
    m_invalidEndpointReads.store(0, std::memory_order_relaxed);
    m_staleGenerationReads.store(0, std::memory_order_relaxed);
    m_oversizedCallbacks.store(0, std::memory_order_relaxed);
    m_silentOversizedCallbacks.store(0, std::memory_order_relaxed);
    m_nonFiniteDeckBlocks.store(0, std::memory_order_relaxed);
}
