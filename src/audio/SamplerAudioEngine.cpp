#include "SamplerAudioEngine.h"
#include "TempoTimeline.h"
#include <algorithm>
#include <cmath>
#include <thread>

struct SamplerAudioEngine::ReadGuard {
    SamplerAudioEngine& engine;
    bool valid;
    explicit ReadGuard(SamplerAudioEngine& e) : engine(e) {
        e.m_readers.fetch_add(1, std::memory_order_seq_cst);
        valid = !e.m_gate.load(std::memory_order_seq_cst);
    }
    ~ReadGuard() { engine.m_readers.fetch_sub(1, std::memory_order_seq_cst); }
};

struct SamplerAudioEngine::Source final : juce::AudioSource, TimeStretchReadAheadSource {
    explicit Source(SamplerAudioEngine& e) : engine(e) {}
    SamplerAudioEngine& engine;
    std::atomic<const SamplerSample*> sample {nullptr};
    std::atomic<double> position {0};
    // The callback owns this timeline, including read-ahead used to snapshot
    // worker seeds. Already scheduled positions survive later tempo changes.
    TempoTimeline timeline;
    std::atomic<std::uint64_t> generation {0};
    void prepareToPlay(int, double) override {}
    void releaseResources() override {}
    static float at(const SamplerSample& s, int channel, double p) noexcept {
        const int length = s.pcm.getNumSamples();
        if (length < 2) return 0;
        if (s.loop) p = std::fmod(std::fmod(p, length) + length, length);
        if (p < 0 || p >= length) return 0;
        const int a = static_cast<int>(p), b = s.loop ? (a + 1) % length : std::min(a + 1, length - 1);
        const float fraction = static_cast<float>(p - a);
        float value = s.pcm.getSample(channel, a) * (1 - fraction) + s.pcm.getSample(channel, b) * fraction;
        // A short seam blend keeps arbitrary user trims continuous without
        // changing loop length or cumulative beat phase.
        const double fade = std::min(length / 4.0, s.sampleRate * 0.003);
        if (s.loop && p < fade && fade > 1) {
            const float mix = static_cast<float>(p / fade);
            value = s.pcm.getSample(channel, length - 1) * (1 - mix) + value * mix;
        }
        return value;
    }
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
        const auto* s = sample.load(std::memory_order_acquire);
        const double conversion = s ? s->sampleRate / engine.m_rate : 1;
        for (int i = 0; i < info.numSamples; ++i) {
            const double p = timeline.position(i) * conversion;
            for (int ch = 0; ch < 2; ++ch)
                info.buffer->setSample(ch, info.startSample + i, s ? at(*s, ch, p) : 0);
        }
        timeline.advance(info.numSamples);
        position.store(timeline.position(0) * conversion, std::memory_order_release);
    }
    bool readAhead(int offset, juce::AudioBuffer<float>& out, int count) noexcept override {
        ReadGuard guard(engine);
        if (!guard.valid || out.getNumSamples() < count || out.getNumChannels() < 2) return false;
        const auto* s = sample.load(std::memory_order_acquire);
        const double conversion = s ? s->sampleRate / engine.m_rate : 1;
        for (int i = 0; i < count; ++i) {
            const double p = timeline.position(offset + i) * conversion;
            for (int ch = 0; ch < 2; ++ch) out.setSample(ch, i, s ? at(*s, ch, p) : 0);
        }
        return true;
    }
    double readAheadTempo(int offset) noexcept override { return timeline.rate(offset); }
    double readAheadPosition() noexcept override { return position.load(); }
    std::uint64_t readAheadTransportGeneration() const noexcept override { return generation.load(); }
    bool readAheadPlaybackActive() const noexcept override { return sample.load() != nullptr; }
};
struct SamplerAudioEngine::Voice {
    explicit Voice(SamplerAudioEngine& e) : source(e), stretch(&source) {}
    Source source;
    TimeStretchProcessor stretch;
    juce::AudioBuffer<float> scratch;
    int slot = -1;
    bool pending = false, stopping = false;
    bool sequenced = false;
    int quantize = 0;
    double targetBeat = 0;
    std::uint64_t clockGeneration = 0, order = 0;
    float envelope = 0;
    float velocity = 1;
    std::array<float, 2> last {}, tail {};
    int tailRemaining = 0;
    double pitchRatio = 1;
    std::int64_t gateRemaining = -1;
    std::array<std::array<float, 2>, 2> svf {};   // filter memory per channel
    float decayGain = 1;                 // amplitude of the part decay
    std::array<float, 2> crushHeld {};   // held sample of the CRUSH effect
    int crushCount = 0;
    double ringPhase = 0;                // oscillator of the RING effect
};

void SamplerAudioEngine::setPartSound(int slot, const SamplerPartSound& sound) noexcept {
    if (slot < 0 || slot >= kSlots) return;
    auto& part = m_part[slot];
    part.level.store(std::clamp(sound.level, 0.0f, 1.25f), std::memory_order_relaxed);
    part.pitch.store(std::clamp(sound.pitch, -12.0f, 12.0f), std::memory_order_relaxed);
    part.pan.store(std::clamp(sound.pan, -1.0f, 1.0f), std::memory_order_relaxed);
    part.filter.store(std::clamp(sound.filter, 0.0f, 1.0f), std::memory_order_relaxed);
    part.attack.store(std::clamp(sound.attack, 0.0f, 1.0f), std::memory_order_relaxed);
    part.filterType.store(std::clamp(sound.filterType, 0, static_cast<int>(SamplerPartSound::FilterTypeCount) - 1), std::memory_order_relaxed);
    part.decay.store(std::clamp(sound.decay, 0.0f, 1.0f), std::memory_order_relaxed);
    part.reso.store(std::clamp(sound.reso, 0.0f, 1.0f), std::memory_order_relaxed);
    part.fxAmount.store(std::clamp(sound.fxAmount, 0.0f, 1.0f), std::memory_order_relaxed);
    part.fx.store(std::clamp(sound.fx, 0, static_cast<int>(SamplerPartSound::FxCount) - 1), std::memory_order_relaxed);
}
SamplerPartSound SamplerAudioEngine::partSound(int slot) const noexcept {
    if (slot < 0 || slot >= kSlots) return {};
    const auto& part = m_part[slot];
    return {part.level.load(std::memory_order_relaxed), part.pitch.load(std::memory_order_relaxed),
            part.pan.load(std::memory_order_relaxed), part.filter.load(std::memory_order_relaxed),
            part.decay.load(std::memory_order_relaxed), part.reso.load(std::memory_order_relaxed),
            part.fx.load(std::memory_order_relaxed), part.fxAmount.load(std::memory_order_relaxed),
            part.attack.load(std::memory_order_relaxed), part.filterType.load(std::memory_order_relaxed)};
}
SamplerAudioEngine::PlaybackSnapshot SamplerAudioEngine::PlaybackCell::read() const noexcept {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto before = sequence.load(std::memory_order_acquire);
        if (before & 1) continue;
        PlaybackSnapshot result {true, static_cast<State>(state.load(std::memory_order_relaxed)),
            generation.load(std::memory_order_relaxed), position.load(std::memory_order_relaxed),
            duration.load(std::memory_order_relaxed), progress.load(std::memory_order_relaxed),
            remaining.load(std::memory_order_relaxed)};
        std::atomic_thread_fence(std::memory_order_acquire);
        if (before == sequence.load(std::memory_order_relaxed)) return result;
    }
    return {};
}
void SamplerAudioEngine::PlaybackCell::publish(State value, std::uint64_t revision, double pos,
                                               double length, double fraction, double wait) noexcept {
    sequence.fetch_add(1, std::memory_order_acq_rel);
    state.store(value, std::memory_order_relaxed); generation.store(revision, std::memory_order_relaxed);
    position.store(pos, std::memory_order_relaxed); duration.store(length, std::memory_order_relaxed);
    progress.store(fraction, std::memory_order_relaxed); remaining.store(wait, std::memory_order_relaxed);
    sequence.fetch_add(1, std::memory_order_release);
}
SamplerAudioEngine::PlaybackSnapshot SamplerAudioEngine::playback(int slot) const noexcept {
    return slot >= 0 && slot < kSlots ? m_playback[slot].read() : PlaybackSnapshot {};
}
SamplerAudioEngine::PlaybackSnapshot SamplerAudioEngine::previewPlayback() const noexcept { return m_previewPlayback.read(); }
void SamplerAudioEngine::publishVoice(const Voice& v, double beat) noexcept {
    if (v.slot < 0) return;
    const auto* sample = v.source.sample.load();
    if (!sample) return;
    const double frames = sample->pcm.getNumSamples();
    double position = v.source.position.load(std::memory_order_relaxed);
    position = sample->loop ? std::fmod(position, frames) : std::clamp(position, 0.0, frames);
    m_playback[v.slot].publish(v.pending ? Pending : Playing, m_generations[v.slot].load(),
        position / sample->sampleRate, frames / sample->sampleRate, position / frames,
        v.pending ? std::max(0.0, v.targetBeat - beat) : 0);
}
void SamplerAudioEngine::installPreview(std::unique_ptr<SamplerSample> sample) {
    closeGate();
    m_previewTail = m_previewLast;
    m_previewTailRemaining = m_previewActive.load() ? std::max(1, static_cast<int>(m_rate * 0.005)) : 0;
    m_previewSample = std::move(sample); m_previewPosition = 0; m_previewEnvelope = 0;
    ++m_previewGeneration;
    m_previewRequested.store(m_previewSample != nullptr);
    m_previewActive.store(m_previewSample != nullptr || m_previewTailRemaining > 0);
    m_previewPlayback.publish(m_previewSample ? Playing : Empty, m_previewGeneration, 0,
        m_previewSample ? m_previewSample->pcm.getNumSamples() / m_previewSample->sampleRate : 0, 0);
    openGate();
}
void SamplerAudioEngine::collectStoppedPreview() {
    if (previewPlaying() || !m_previewSample) return;
    closeGate();
    if (!previewPlaying()) m_previewSample.reset();
    openGate();
}
void SamplerAudioEngine::renderPreview(juce::AudioBuffer<float>& cue, int count, int outputOffset) noexcept {
    const auto* sample = m_previewSample.get();
    const double fadeFrames = sample && !sample->loop
        ? std::max(1.0, std::min(m_rate * 0.005, sample->pcm.getNumSamples() * m_rate / sample->sampleRate / 2))
        : std::max(1.0, m_rate * 0.005);
    const float step = static_cast<float>(1 / fadeFrames);
    const double advance = sample ? sample->sampleRate / m_rate : 1;
    for (int i = 0; i < count; ++i) {
        bool play = sample && m_previewRequested.load(std::memory_order_relaxed);
        if (play && !sample->loop && sample->pcm.getNumSamples() - m_previewPosition <= fadeFrames * advance) {
            m_previewRequested.store(false, std::memory_order_relaxed); play = false;
        }
        m_previewEnvelope = std::clamp(m_previewEnvelope + (play ? step : -step), 0.0f, 1.0f);
        for (int ch = 0; ch < 2; ++ch) {
            float value = sample && m_previewEnvelope > 0
                ? Source::at(*sample, ch, m_previewPosition) * m_previewEnvelope * sample->gain * 0.72f : 0;
            if (m_previewTailRemaining > 0) value += m_previewTail[ch] * static_cast<float>(m_previewTailRemaining / std::max(1.0, m_rate * 0.005));
            if (!std::isfinite(value)) value = 0;
            cue.addSample(ch, outputOffset + i, value); m_previewLast[ch] = value;
        }
        if (m_previewEnvelope > 0) m_previewPosition += advance;
        if (m_previewTailRemaining > 0) --m_previewTailRemaining;
    }
    const bool active = m_previewEnvelope > 0 || m_previewRequested.load() || m_previewTailRemaining > 0;
    m_previewActive.store(active, std::memory_order_release);
    const double length = sample ? sample->pcm.getNumSamples() : 0;
    const double position = length > 0 ? (sample->loop ? std::fmod(m_previewPosition, length)
                                                     : std::min(m_previewPosition, length)) : 0;
    m_previewPlayback.publish(active ? Playing : Ready, m_previewGeneration,
        sample ? position / sample->sampleRate : 0, sample ? length / sample->sampleRate : 0,
        length > 0 ? position / length : 0);
}

SamplerAudioEngine::SamplerAudioEngine() {
    for (auto& length : m_sequenceLengths) length.store(16);
    for (auto& bank : m_motion) for (auto& lane : bank) for (auto& value : lane) value.store(255);
    m_motionKnob[0].store(0.5f); m_motionKnob[1].store(0.5f); m_motionKnob[2].store(1.0f);
    m_motionShownValue[0].store(0.5f); m_motionShownValue[1].store(0.5f); m_motionShownValue[2].store(1.0f);
    for (auto& v : m_voices) v = std::make_unique<Voice>(*this);
}
SamplerAudioEngine::~SamplerAudioEngine() { release(); }
void SamplerAudioEngine::closeGate() {
    m_gate.store(true, std::memory_order_seq_cst);
    while (m_readers.load(std::memory_order_seq_cst)) std::this_thread::yield();
}
void SamplerAudioEngine::openGate() noexcept { m_gate.store(false, std::memory_order_seq_cst); }
void SamplerAudioEngine::prepare(int block, double rate) {
    release(); closeGate(); m_rate = rate;
    for (auto& v : m_voices) {
        v->scratch.setSize(2, block);
        m_busLeft.assign(static_cast<std::size_t>(block), 0.0f);
        m_busRight.assign(static_cast<std::size_t>(block), 0.0f);
        m_sendLeft.assign(static_cast<std::size_t>(block), 0.0f);
        m_sendRight.assign(static_cast<std::size_t>(block), 0.0f);
        m_delayLeft.assign(static_cast<std::size_t>(rate * 3) + 8, 0.0f);
        m_delayRight.assign(static_cast<std::size_t>(rate * 3) + 8, 0.0f);
        m_delayWrite = 0;
        m_filterState1 = {}; m_filterState2 = {};
        v->stretch.prepareToPlay(block, rate);
        v->stretch.setInputPlaybackActive(false);
    }
    m_prepared = true; openGate();
}
void SamplerAudioEngine::release() {
    closeGate();
    for (auto& v : m_voices) {
        if (v->slot >= 0) {
            m_states[v->slot].store(Ready);
            m_playback[v->slot].publish(Ready, m_generations[v->slot].load(), 0, 0, 0);
        }
        v->slot = -1; v->source.sample.store(nullptr); v->tailRemaining = 0;
        v->sequenced = false;
    }
    m_previewRequested.store(false); m_previewActive.store(false); m_previewSample.reset();
    m_previewEnvelope = 0; m_previewTailRemaining = 0;
    m_previewPlayback.publish(Empty, ++m_previewGeneration, 0, 0, 0);
    m_sequenceWasEnabled = false;
    m_sequenceRunning.store(false, std::memory_order_release);
    m_lastSequenceStep = -1;
    m_prepared = false; openGate();
    // A seed worker can itself be a reader. Join only after reopening the gate.
    for (auto& v : m_voices) v->stretch.releaseResources();
    m_read.store(m_write.load());
}
void SamplerAudioEngine::install(int slot, std::unique_ptr<SamplerSample> sample) {
    if (slot < 0 || slot >= kSlots) return;
    closeGate();
    for (auto& v : m_voices) if (v->slot == slot) retire(*v);
    m_samples[slot] = std::move(sample);
    m_generations[slot].fetch_add(1, std::memory_order_release);
    m_states[slot].store(m_samples[slot] ? Ready : Empty);
    m_playback[slot].publish(m_samples[slot] ? Ready : Empty, m_generations[slot].load(), 0,
        m_samples[slot] ? m_samples[slot]->pcm.getNumSamples() / m_samples[slot]->sampleRate : 0, 0);
    openGate();
}
std::uint64_t SamplerAudioEngine::residentBytes() const noexcept {
    std::uint64_t bytes = 0;
    for (const auto& s : m_samples) if (s) bytes += static_cast<std::uint64_t>(s->pcm.getNumSamples()) * 8;
    if (m_previewSample) bytes += static_cast<std::uint64_t>(m_previewSample->pcm.getNumSamples()) * 8;
    return bytes;
}
int SamplerAudioEngine::state(int slot) const noexcept { return slot >= 0 && slot < kSlots ? m_states[slot].load() : Empty; }
bool SamplerAudioEngine::enqueue(Command c) {
    const auto write = m_write.load(std::memory_order_relaxed);
    if (write - m_read.load(std::memory_order_acquire) == m_commands.size()) return false;
    m_commands[write % m_commands.size()] = c;
    m_write.store(write + 1, std::memory_order_release); return true;
}
bool SamplerAudioEngine::trigger(int slot, int quantize) {
    return slot >= 0 && slot < kSlots && enqueue({slot, quantize, false, m_generations[slot].load(std::memory_order_acquire)});
}
void SamplerAudioEngine::stop(int slot) { if (!enqueue({slot, 0, true})) m_panic.store(true); }
void SamplerAudioEngine::stopAll() {
    setSequencerEnabled(false);
    if (!enqueue({-1, 0, true})) m_panic.store(true, std::memory_order_release);
}
void SamplerAudioEngine::setSequencerPattern(int bank, int track, std::uint16_t steps) noexcept {
    if (bank < 0 || bank >= 4 || track < 0 || track >= 8) return;
    for (int step = 0; step < kSequenceSteps; ++step)
        setSequencerVelocity(bank, track, step, step < 16 && (steps & (1u << step)) ? 127 : 0);
}
void SamplerAudioEngine::setSequencerVelocity(int bank, int track, int step, int velocity) noexcept {
    if (bank < 0 || bank >= 4 || track < 0 || track >= 8 || step < 0 || step >= kSequenceSteps) return;
    m_sequenceVelocities[bank * 8 + track][step].store(
        static_cast<std::uint8_t>(std::clamp(velocity, 0, 127)), std::memory_order_release);
}
std::uint32_t SamplerAudioEngine::packLock(const StepLock& lock) noexcept {
    const auto probability = static_cast<std::uint32_t>(100 - std::clamp(lock.probability, 0, 100));
    const auto pitch = static_cast<std::uint32_t>(static_cast<std::uint8_t>(static_cast<std::int8_t>(std::clamp(lock.pitch, -24, 24))));
    const auto gate = static_cast<std::uint32_t>(std::clamp(lock.gate, 0, 16));
    const auto ratchet = static_cast<std::uint32_t>(std::clamp(lock.ratchet, 1, 4) - 1);
    return probability | (pitch << 8) | (gate << 16) | (ratchet << 24);
}
SamplerAudioEngine::StepLock SamplerAudioEngine::unpackLock(std::uint32_t word) noexcept {
    StepLock lock;
    lock.probability = std::clamp(100 - static_cast<int>(word & 255), 0, 100);
    lock.pitch = std::clamp(static_cast<int>(static_cast<std::int8_t>((word >> 8) & 255)), -24, 24);
    lock.gate = std::clamp(static_cast<int>((word >> 16) & 255), 0, 16);
    lock.ratchet = std::clamp(static_cast<int>((word >> 24) & 255) + 1, 1, 4);
    return lock;
}
void SamplerAudioEngine::setSequencerLock(int bank, int track, int step, const StepLock& lock) noexcept {
    if (bank < 0 || bank >= 4 || track < 0 || track >= 8 || step < 0 || step >= kSequenceSteps) return;
    m_sequenceLocks[bank * 8 + track][step].store(packLock(lock), std::memory_order_release);
}
void SamplerAudioEngine::setMotionKnob(int param, float value, bool touched) noexcept {
    if (param < 0 || param >= kMotionParams) return;
    m_motionKnob[param].store(std::clamp(std::isfinite(value) ? value : 0.5f, 0.0f, 1.0f), std::memory_order_release);
    m_motionTouched[param].store(touched, std::memory_order_release);
}
float SamplerAudioEngine::motionShown(int param) const noexcept {
    return param >= 0 && param < kMotionParams ? m_motionShownValue[param].load(std::memory_order_relaxed) : 0.0f;
}
int SamplerAudioEngine::motionStep(int bank, int param, int step) const noexcept {
    if (bank < 0 || bank >= 4 || param < 0 || param >= kMotionParams || step < 0 || step >= kSequenceSteps) return -1;
    const int value = m_motion[bank][param][step].load(std::memory_order_acquire);
    return value == 255 ? -1 : value;
}
void SamplerAudioEngine::setMotionStep(int bank, int param, int step, int value) noexcept {
    if (bank < 0 || bank >= 4 || param < 0 || param >= kMotionParams || step < 0 || step >= kSequenceSteps) return;
    m_motion[bank][param][step].store(static_cast<std::uint8_t>(value < 0 ? 255 : std::clamp(value, 0, 254)),
                                      std::memory_order_release);
}
void SamplerAudioEngine::clearMotion(int bank, int param) noexcept {
    if (bank < 0 || bank >= 4) return;
    for (int p = 0; p < kMotionParams; ++p)
        if (param < 0 || param == p)
            for (int step = 0; step < kSequenceSteps; ++step) m_motion[bank][p][step].store(255, std::memory_order_release);
}
float SamplerAudioEngine::nextRandom() noexcept {
    m_random ^= m_random << 13; m_random ^= m_random >> 17; m_random ^= m_random << 5;
    return static_cast<float>(m_random >> 8) / 16777216.0f;
}
void SamplerAudioEngine::setSequencerLength(int bank, int steps) noexcept {
    if (bank >= 0 && bank < 4 && steps >= 16 && steps <= kSequenceSteps && steps % 16 == 0)
        m_sequenceLengths[bank].store(steps, std::memory_order_release);
}
void SamplerAudioEngine::setSequencerTracks(int bank, std::uint8_t muted, std::uint8_t solo) noexcept {
    if (bank >= 0 && bank < 4)
        m_sequenceTracks[bank].store(static_cast<std::uint16_t>(muted | (solo << 8)), std::memory_order_release);
}
void SamplerAudioEngine::setSequencerFill(int everyBars, int density) noexcept {
    if (everyBars != 0 && everyBars != 1 && everyBars != 2 && everyBars != 4 && everyBars != 8) return;
    m_sequenceFillEvery.store(everyBars, std::memory_order_release);
    m_sequenceFillDensity.store(std::clamp(density, 0, 100), std::memory_order_release);
}
void SamplerAudioEngine::startRoll(int slot, double beats, bool quantize) noexcept {
    if (slot < 0 || slot >= kSlots || !std::isfinite(beats)) return;
    m_rollBeats.store(static_cast<float>(std::clamp(beats, 1.0 / 16, 4.0)), std::memory_order_release);
    m_rollQuantize.store(quantize, std::memory_order_release);
    m_rollSlot.store(slot, std::memory_order_release);
}
void SamplerAudioEngine::stopRoll() noexcept { m_rollSlot.store(-1, std::memory_order_release); }
void SamplerAudioEngine::setSequencerRoll(int steps) noexcept {
    if (steps == 0 || steps == 1 || steps == 2 || steps == 4 || steps == 8)
        m_sequenceRoll.store(steps, std::memory_order_release);
}
int SamplerAudioEngine::fillVelocity(std::int64_t bar, int stepInBeat, int track, int density, int trackPeak) noexcept {
    if (density <= 0 || trackPeak <= 0 || stepInBeat < 0 || stepInBeat > 3) return 0;
    // splitmix64: stable across runs so a fill sounds the same when replayed.
    auto h = static_cast<std::uint64_t>(bar) * 0x9E3779B97F4A7C15ull
        ^ static_cast<std::uint64_t>(stepInBeat * 8 + track + 1) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    h ^= h >> 31;
    // Builds towards the downbeat: the last sixteenth fires at full density.
    const double ramp = 0.4 + 0.2 * stepInBeat;
    const double chance = density / 100.0 * ramp;
    if (static_cast<double>(h % 10000) / 10000.0 >= chance) return 0;
    return std::clamp(static_cast<int>(std::lround(trackPeak * (0.55 + 0.15 * stepInBeat))), 1, 127);
}
void SamplerAudioEngine::setSequencerBank(int bank) noexcept {
    if (bank >= 0 && bank < 4) m_sequenceBank.store(bank, std::memory_order_release);
}
void SamplerAudioEngine::setSequencerEnabled(bool enabled) noexcept {
    m_sequencerEnabled.store(enabled, std::memory_order_release);
}
void SamplerAudioEngine::setSequencerSwing(float swing) noexcept {
    if (std::isfinite(swing)) m_sequencerSwing.store(std::clamp(swing, 0.0f, 0.5f), std::memory_order_release);
}
TimeStretchRealtimeStats SamplerAudioEngine::realtimeStats() const noexcept {
    TimeStretchRealtimeStats result;
    for (const auto& v : m_voices) {
        const auto stats = v->stretch.realtimeStats();
        result.prepareCallsFromAudioThread += stats.prepareCallsFromAudioThread;
        result.resetCallsFromAudioThread += stats.resetCallsFromAudioThread;
        result.prewarmCallsFromAudioThread += stats.prewarmCallsFromAudioThread;
        result.bufferGrowthsFromAudioThread += stats.bufferGrowthsFromAudioThread;
        result.blockingLockAttempts += stats.blockingLockAttempts;
        result.keylockSeedsOnAudioThread += stats.keylockSeedsOnAudioThread;
        result.keylockSeeds += stats.keylockSeeds;
    }
    return result;
}
void SamplerAudioEngine::setGain(float gain) noexcept { if (std::isfinite(gain)) m_gain.store(std::clamp(gain, 0.0f, 1.5f)); }
void SamplerAudioEngine::publishClock(const SamplerBeatClock& c) noexcept {
    if (!std::isfinite(c.bpm) || c.bpm < 20 || c.bpm > 400 || !std::isfinite(c.beat) || !std::isfinite(c.timestamp)) return;
    m_clockSequence.fetch_add(1, std::memory_order_acq_rel);
    m_clockBpm.store(c.bpm); m_clockBeat.store(c.beat); m_clockTime.store(c.timestamp); m_clockGeneration.store(c.generation);
    m_clockSequence.fetch_add(1, std::memory_order_release);
}
SamplerBeatClock SamplerAudioEngine::clockSnapshot() noexcept {
    const auto before = m_clockSequence.load(std::memory_order_acquire);
    if (!(before & 1)) {
        SamplerBeatClock c {m_clockBpm.load(), m_clockBeat.load(), m_clockTime.load(), m_clockGeneration.load()};
        if (before == m_clockSequence.load(std::memory_order_acquire)) m_lastClock = c;
    }
    return m_lastClock;
}
void SamplerAudioEngine::retire(Voice& v) noexcept {
    if (v.slot >= 0) {
        m_states[v.slot].store(m_samples[v.slot] ? Ready : Empty);
        m_playback[v.slot].publish(m_samples[v.slot] ? Ready : Empty, m_generations[v.slot].load(), 0,
            m_samples[v.slot] ? m_samples[v.slot]->pcm.getNumSamples() / m_samples[v.slot]->sampleRate : 0, 0);
    }
    v.tail = v.last; v.tailRemaining = std::max(1, static_cast<int>(m_rate * 0.005));
    v.source.sample.store(nullptr); v.source.generation.fetch_add(1);
    v.stretch.setInputPlaybackActive(false);
    v.slot = -1; v.pending = false; v.sequenced = false; v.envelope = 0;
}
void SamplerAudioEngine::start(int slot, int quantize, double beat, const SamplerBeatClock& clock,
                               bool sequenced, double scheduledBeat, float velocity,
                               const SamplerStartOptions& options) noexcept {
    auto* sample = m_samples[slot].get();
    if (!sample) return;
    Voice* voice = nullptr;
    bool retiredExisting = false;
    if (!options.overlap) for (auto& v : m_voices) if (v->slot == slot) {
        if ((sample->loop || v->pending) && !v->stopping) {
            if (!sequenced) { v->stopping = true; return; }
            retire(*v);
            voice = v.get();
            retiredExisting = true;
            break;
        }
        voice = v.get(); break;
    }
    if (!voice) for (auto& v : m_voices) if (v->slot < 0) { voice = v.get(); break; }
    if (!voice) for (auto& v : m_voices) {
        if (!m_samples[v->slot]->loop && (!voice || v->order < voice->order)) voice = v.get();
    }
    if (!voice) {
        m_states[slot].store(Busy);
        m_playback[slot].publish(Busy, m_generations[slot].load(), 0,
            sample->pcm.getNumSamples() / sample->sampleRate, 0);
        return;
    }
    if (!retiredExisting) retire(*voice);
    voice->slot = slot; voice->stopping = false; voice->order = ++m_order;
    voice->sequenced = sequenced;
    voice->velocity = velocity;
    voice->pitchRatio = sample->sync ? 1.0 : std::clamp(options.pitchRatio, 0.25, 4.0);
    voice->gateRemaining = options.gateBeats > 0
        ? std::max<std::int64_t>(1, std::llround(options.gateBeats * 60 / std::max(20.0, clock.bpm) * m_rate)) : -1;
    voice->svf = {}; voice->crushHeld = {}; voice->crushCount = 0; voice->ringPhase = 0;
    voice->decayGain = 1;
    voice->quantize = quantize;
    voice->targetBeat = sequenced ? scheduledBeat
        : quantize > 0 ? std::ceil((beat + 1e-8) / quantize) * quantize : beat;
    voice->pending = quantize > 0 || (sequenced && scheduledBeat > beat + 1e-8);
    voice->clockGeneration = clock.generation;
    voice->source.position.store(0); voice->source.sample.store(sample);
    const double ratio = (sample->sync && sample->bpm > 0 ? std::clamp(clock.bpm / sample->bpm, 0.25, 4.0) : 1)
        * voice->pitchRatio;
    voice->source.timeline.reset(0, ratio);
    voice->stretch.setTrackGeneration(voice->source.generation.load());
    voice->stretch.setTempoRatio(ratio); voice->stretch.setPitchLockEnabled(sample->sync);
    voice->stretch.notifyTransportDiscontinuity();
    voice->stretch.setInputPlaybackActive(!voice->pending);
    m_states[slot].store(voice->pending ? Pending : Playing);
    publishVoice(*voice, beat);
}
void SamplerAudioEngine::render(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cueBuffer, int samples, double startTime) noexcept {
    ReadGuard guard(*this);
    if (!guard.valid || !m_prepared) return;
    int offset = 0;
    while (offset < samples) {
        const double time = startTime + offset / m_rate;
        const auto clock = clockSnapshot();
        const double beat = clock.beat + (time - clock.timestamp) * clock.bpm / 60;
        const double nextBeat = (std::floor(beat * 4 + 1e-8) + 1) * 0.25;
        const int untilStep = static_cast<int>(std::max(1.0,
            std::ceil((nextBeat - beat) * 60 / clock.bpm * m_rate - 1e-7)));
        const bool enabled = m_sequencerEnabled.load(std::memory_order_acquire);
        const int count = enabled ? std::min(samples - offset, untilStep) : samples - offset;
        renderBlock(program, cueBuffer, count, time, offset, clock, enabled);
        offset += count;
    }
}
void SamplerAudioEngine::processBus(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cueBuffer,
                                    int samples, int outputOffset, float gain, float previousGain,
                                    float cueTarget, float previousCueGain) noexcept {
    // One filter and one level lane for the whole sampler, driven by the motion sequence or the knobs.
    const float smooth = 1.0f - std::exp(-1.0f / static_cast<float>(std::max(1.0, m_rate * 0.012)));
    const float centre = m_motionSmoothed[0];
    const bool filterOn = std::abs(centre - 0.5f) > 0.02f;
    float a1 = 0, a2 = 0, a3 = 0, k = 1.1f;
    const bool highPass = centre > 0.5f;
    if (filterOn) {
        const float amount = std::min(1.0f, std::abs(centre - 0.5f) * 2.0f);
        const float cutoff = highPass ? 20.0f * std::pow(250.0f, amount) : 20000.0f * std::pow(0.005f, amount);
        const float g = std::tan(3.14159265f * std::min(cutoff, static_cast<float>(m_rate) * 0.45f) / static_cast<float>(m_rate));
        a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
    } else {
        m_filterState1 = {}; m_filterState2 = {};
    }
    for (int i = 0; i < samples; ++i) {
        for (int p = 0; p < kMotionParams; ++p) m_motionSmoothed[p] += (m_motionTarget[p] - m_motionSmoothed[p]) * smooth;
        const float masterGain = previousGain + (gain - previousGain) * static_cast<float>(i + 1) / samples;
        const float cueGain = previousCueGain + (cueTarget - previousCueGain) * static_cast<float>(i + 1) / samples;
        const float level = std::clamp(m_motionSmoothed[2], 0.0f, 1.0f);
        for (int ch = 0; ch < 2; ++ch) {
            float x = (ch == 0 ? m_busLeft : m_busRight)[static_cast<std::size_t>(i)];
            if (filterOn) {
                const float v3 = x - m_filterState2[ch];
                const float v1 = a1 * m_filterState1[ch] + a2 * v3;
                const float v2 = m_filterState2[ch] + a2 * m_filterState1[ch] + a3 * v3;
                m_filterState1[ch] = 2 * v1 - m_filterState1[ch];
                m_filterState2[ch] = 2 * v2 - m_filterState2[ch];
                x = highPass ? x - k * v1 - v2 : v2;
                if (!std::isfinite(x)) { x = 0; m_filterState1[ch] = m_filterState2[ch] = 0; }
            }
            x *= level;
            program.addSample(ch, outputOffset + i, x * masterGain);
            cueBuffer.addSample(ch, outputOffset + i, x * cueGain);
        }
    }
    for (int p = 0; p < kMotionParams; ++p) m_motionShownValue[p].store(m_motionSmoothed[p], std::memory_order_relaxed);
}
void SamplerAudioEngine::renderBlock(juce::AudioBuffer<float>& program, juce::AudioBuffer<float>& cueBuffer,
                                     int samples, double startTime, int outputOffset,
                                     const SamplerBeatClock& clock, bool sequencerEnabled) noexcept {
    const double beat = clock.beat + (startTime - clock.timestamp) * clock.bpm / 60;
    const auto currentStep = static_cast<std::int64_t>(std::floor(beat * 4 + 1e-8));
    // Motion targets: the knob rules while it is touched or when the bank has no motion recorded for it.
    for (int p = 0; p < kMotionParams; ++p) {
        bool hasLane = false;
        if (sequencerEnabled && !m_motionTouched[p].load(std::memory_order_acquire))
            for (int i = 0; i < kSequenceSteps && !hasLane; ++i)
                hasLane = m_motion[sequencerBank()][p][i].load(std::memory_order_relaxed) != 255;
        if (!hasLane) m_motionTarget[p] = m_motionKnob[p].load(std::memory_order_acquire);
    }
    if (sequencerEnabled && !m_sequenceWasEnabled) {
        m_sequenceOriginStep = static_cast<std::int64_t>(std::ceil(beat * 4 - 1e-8));
        m_lastSequenceStep = m_sequenceOriginStep - 1;
        m_activeSequenceBank.store(m_sequenceBank.load(std::memory_order_acquire), std::memory_order_release);
        m_activeSequenceLength = m_sequenceLengths[sequencerBank()].load(std::memory_order_acquire);
        m_sequenceClockGeneration = clock.generation;
        m_sequencerStep.store(0, std::memory_order_relaxed);
        m_sequenceElapsed = 0;
        m_rollAnchorElapsed = -1;
        m_sequenceWasEnabled = true;
        m_sequenceRunning.store(true, std::memory_order_release);
    } else if (!sequencerEnabled && m_sequenceWasEnabled) {
        for (auto& voice : m_voices) {
            const auto* sample = voice->source.sample.load();
            if (voice->sequenced && (voice->pending || (sample && sample->loop)))
                voice->stopping = true;
        }
        m_sequenceWasEnabled = false;
        m_sequenceRunning.store(false, std::memory_order_release);
        m_sequenceFillActive.store(false, std::memory_order_relaxed);
    }
    if (sequencerEnabled) {
        if (m_sequenceClockGeneration != clock.generation || currentStep < m_lastSequenceStep
            || currentStep > m_lastSequenceStep + 1) {
            // Preserve the local playhead through master/Link beat-position jumps.
            m_sequenceOriginStep = currentStep - sequencerStep();
            m_lastSequenceStep = currentStep;
            m_sequenceClockGeneration = clock.generation;
        }
        const float swing = m_sequencerSwing.load(std::memory_order_relaxed);
        const auto firstStep = std::max(m_lastSequenceStep + 1, currentStep);
        for (auto step = firstStep; step <= currentStep; ++step) {
            if (step < m_sequenceOriginStep) continue;
            if (step - m_sequenceOriginStep >= m_activeSequenceLength) {
                const int nextBank = m_sequenceBank.load(std::memory_order_acquire);
                if (nextBank != sequencerBank()) {
                    for (auto& voice : m_voices) {
                        const auto* sample = voice->source.sample.load();
                        if (voice->sequenced && (voice->pending || (sample && sample->loop)))
                            voice->stopping = true;
                    }
                }
                m_sequenceOriginStep = step;
                m_activeSequenceBank.store(nextBank, std::memory_order_release);
                m_activeSequenceLength = m_sequenceLengths[nextBank].load(std::memory_order_acquire);
            }
            const int patternStep = static_cast<int>(step - m_sequenceOriginStep);
            m_sequencerStep.store(patternStep, std::memory_order_relaxed);
            const double scheduledBeat = step * 0.25 + ((patternStep & 1) ? swing * 0.25 : 0.0);
            const int sequenceBank = sequencerBank();
            const auto tracks = m_sequenceTracks[sequenceBank].load(std::memory_order_acquire);
            const int muted = tracks & 255, solo = tracks >> 8;
            const std::int64_t elapsed = m_sequenceElapsed++;
            const int roll = m_sequenceRoll.load(std::memory_order_acquire);
            int lookupStep = patternStep;
            if (roll > 0) {
                if (m_rollAnchorElapsed < 0) { m_rollAnchorElapsed = elapsed; m_rollAnchorStep = patternStep; }
                lookupStep = static_cast<int>((m_rollAnchorStep + (elapsed - m_rollAnchorElapsed) % roll)
                    % m_activeSequenceLength);
            } else {
                m_rollAnchorElapsed = -1;
            }
            const int fillEvery = m_sequenceFillEvery.load(std::memory_order_acquire);
            const std::int64_t bar = elapsed / 16;
            const int stepInBeat = static_cast<int>(elapsed % 16) - 12;
            const bool fill = roll == 0 && fillEvery > 0 && stepInBeat >= 0 && (bar + 1) % fillEvery == 0;
            m_sequenceFillActive.store(fill, std::memory_order_relaxed);
            const int density = fill ? m_sequenceFillDensity.load(std::memory_order_acquire) : 0;
            for (int p = 0; p < kMotionParams; ++p) {
                if (m_motionTouched[p].load(std::memory_order_acquire)) {
                    if (m_motionRecording.load(std::memory_order_acquire))
                        m_motion[sequenceBank][p][patternStep].store(static_cast<std::uint8_t>(
                            std::lround(m_motionKnob[p].load(std::memory_order_acquire) * 254)), std::memory_order_release);
                } else {
                    const int recorded = m_motion[sequenceBank][p][lookupStep].load(std::memory_order_acquire);
                    if (recorded != 255) m_motionTarget[p] = static_cast<float>(recorded) / 254.0f;
                }
            }
            for (int track = 0; track < 8; ++track) {
                const int slot = sequenceBank * 8 + track;
                if ((muted & (1 << track)) || (solo && !(solo & (1 << track))) || !m_samples[slot]) continue;
                int velocity = m_sequenceVelocities[slot][lookupStep].load(std::memory_order_acquire);
                const bool fromPattern = velocity != 0;
                if (!velocity && density > 0 && !m_samples[slot]->loop) {
                    int peak = 0;
                    for (int i = 0; i < m_activeSequenceLength; ++i)
                        peak = std::max(peak, static_cast<int>(m_sequenceVelocities[slot][i].load(std::memory_order_relaxed)));
                    velocity = fillVelocity(bar, stepInBeat, track, density, peak);
                }
                if (!velocity) continue;
                StepLock lock;
                if (fromPattern) lock = unpackLock(m_sequenceLocks[slot][lookupStep].load(std::memory_order_acquire));
                if (lock.probability < 100 && nextRandom() * 100.0f >= static_cast<float>(lock.probability)) continue;
                SamplerStartOptions options;
                options.pitchRatio = std::exp2(lock.pitch / 12.0);
                const int hits = m_samples[slot]->loop ? 1 : lock.ratchet;
                const double hitLength = 0.25 / hits;
                const double lockedGate = lock.gate > 0 ? lock.gate * 0.0625 : 0.0;
                options.gateBeats = hits > 1 ? (lockedGate > 0 ? std::min(lockedGate, hitLength) : hitLength * 0.85) : lockedGate;
                for (int hit = 0; hit < hits; ++hit) {
                    options.overlap = hit > 0;
                    start(slot, 0, beat, clock, true, scheduledBeat + hit * hitLength, velocity / 127.0f, options);
                }
            }
        }
        m_lastSequenceStep = std::max(m_lastSequenceStep, currentStep);
        const auto tracks = m_sequenceTracks[sequencerBank()].load(std::memory_order_acquire);
        const int muted = tracks & 255, solo = tracks >> 8;
        for (auto& voice : m_voices) {
            if (!voice->sequenced || voice->slot / 8 != sequencerBank()) continue;
            const int bit = 1 << (voice->slot % 8);
            if ((muted & bit) || (solo && !(solo & bit))) voice->stopping = true;
        }
    }
    {   // Sample roll: strike the pad again on every grid point of the roll length that falls in this block.
        const int rollSlot = m_rollSlot.load(std::memory_order_acquire);
        if (rollSlot < 0 || !m_samples[rollSlot]) {
            m_rollNext = -1;
            m_rollRunningSlot = -1;
        } else {
            const double period = m_rollBeats.load(std::memory_order_acquire);
            const double blockBeats = samples * clock.bpm / 60.0 / std::max(1.0, m_rate);
            if (m_rollNext < 0 || m_rollRunningSlot != rollSlot) {
                m_rollRunningSlot = rollSlot;
                m_rollNext = m_rollQuantize.load(std::memory_order_acquire)
                    ? std::ceil(beat / period - 1e-8) * period : beat;
            }
            if (m_rollNext < beat - period) m_rollNext = std::ceil(beat / period - 1e-8) * period;   // fell behind (clock jump)
            if (m_rollNext < beat + blockBeats) {
                SamplerStartOptions options;
                options.gateBeats = m_samples[rollSlot]->loop ? 0.0 : period * 0.92;
                options.overlap = false;
                start(rollSlot, 0, beat, clock, true, std::max(m_rollNext, beat), 1.0f, options);
                m_rollNext += period;
            }
        }
    }
    if (m_panic.exchange(false)) {
        m_read.store(m_write.load(std::memory_order_acquire));
        for (auto& v : m_voices) v->stopping = true;
    }
    auto read = m_read.load(std::memory_order_relaxed);
    const auto write = m_write.load(std::memory_order_acquire);
    for (; read != write; ++read) {
        const auto c = m_commands[read % m_commands.size()];
        if (c.stop) { for (auto& v : m_voices) if (c.slot < 0 || v->slot == c.slot) v->stopping = true; }
        else if (c.generation == m_generations[c.slot].load(std::memory_order_acquire)) start(c.slot, c.quantize, beat, clock);
    }
    m_read.store(read, std::memory_order_release);
    const float gain = m_gain.load(std::memory_order_relaxed);
    const float step = 1.0f / std::max(1.0, m_rate * 0.005);
    const float cueTarget = m_cue.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
    const float previousCueGain = m_smoothedCueGain;
    // Accumulate pre-fader sampler signal in scratch output, then apply one
    // shared gain ramp so it is independent of the number of active voices.
    const float previousGain = m_smoothedGain;
    if (static_cast<std::size_t>(samples) > m_busLeft.size()) return;
    std::fill_n(m_busLeft.begin(), samples, 0.0f);
    std::fill_n(m_busRight.begin(), samples, 0.0f);
    std::fill_n(m_sendLeft.begin(), samples, 0.0f);
    std::fill_n(m_sendRight.begin(), samples, 0.0f);
    for (auto& owned : m_voices) {
        auto& v = *owned;
        if (v.slot < 0 && v.tailRemaining <= 0) continue;
        int offset = 0;
        const auto* sample = v.source.sample.load();
        if (v.slot >= 0 && v.pending) {
            if (v.stopping) { retire(v); sample = nullptr; }
            else {
                if (clock.generation != v.clockGeneration) {
                    if (v.sequenced) {
                        const auto nextStep = static_cast<std::int64_t>(std::floor(beat * 4 + 1e-8)) + 1;
                        const float swing = m_sequencerSwing.load(std::memory_order_relaxed);
                        v.targetBeat = nextStep * 0.25 + (((sequencerStep() + 1) & 1) ? swing * 0.25 : 0.0);
                    } else {
                        v.targetBeat = std::ceil((beat + 1e-8) / v.quantize) * v.quantize;
                    }
                    v.clockGeneration = clock.generation;
                }
                offset = static_cast<int>(std::clamp(std::ceil((v.targetBeat - beat) * 60 / clock.bpm * m_rate), 0.0, static_cast<double>(samples)));
                if (offset < samples) {
                    v.pending = false; v.stretch.setInputPlaybackActive(true); m_states[v.slot].store(Playing);
                }
            }
        }
        const int count = v.slot >= 0 && !v.pending ? samples - offset : 0;
        if (!count && v.tailRemaining <= 0) { publishVoice(v, beat + samples / m_rate * clock.bpm / 60); continue; }
        if (count && sample) {
            double ratio = sample->sync && sample->bpm > 0 ? std::clamp(clock.bpm / sample->bpm, 0.25, 4.0) : 1;
            if (!sample->sync)
                ratio = std::clamp(ratio * v.pitchRatio * std::exp2((m_motionSmoothed[1] - 0.5) * 2.0)
                                   * std::exp2(m_part[v.slot].pitch.load(std::memory_order_relaxed) / 12.0), 0.125, 8.0);
            if (sample->sync && sample->loop && !v.pending && offset == 0) {
                const double sourceBeat = v.source.position.load() / sample->sampleRate * sample->bpm / 60;
                const double error = std::remainder(beat - v.targetBeat - sourceBeat, 1.0);
                // Follow phase gradually; a new master never seeks a playing
                // sample or resets its pitch-preserving pipeline.
                ratio *= 1 + std::clamp(error * 0.1, -0.03, 0.03);
            }
            // Smooth clock/phase corrections before the vocoder sees them;
            // the ramp also applies when a new master supplies a different BPM.
            v.source.timeline.setTarget(ratio, std::max(count, static_cast<int>(m_rate * 0.025)));
            v.source.timeline.ensure(count + v.stretch.readAheadHorizon());
            v.stretch.setTempoRatio(ratio);
            v.stretch.getNextAudioBlock({&v.scratch, 0, count});
            if (!sample->loop && v.source.position.load() >= sample->pcm.getNumSamples()) v.stopping = true;
        }
        // The knobs of this pad, read once per block.
        float partLevel = 1, panLeft = 1, panRight = 1, decayStep = 1, fxAmount = 0, riseStep = step;
        float g = 0, k = 2, a1 = 0, a2 = 0, a3 = 0;
        bool lowPass = false, highPass = false, bandPass = false;
        int fx = SamplerPartSound::FxOff, crushHold = 1;
        float driveGain = 1, driveNorm = 1, crushStep = 32768.0f, ringStep = 0;
        if (v.slot >= 0 && sample) {
            const auto& part = m_part[v.slot];
            partLevel = part.level.load(std::memory_order_relaxed);
            const float pan = std::clamp(part.pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
            const float angle = (pan + 1.0f) * 0.78539816f;
            panLeft = 1.41421356f * std::cos(angle); panRight = 1.41421356f * std::sin(angle);
            const float knob = std::clamp(part.filter.load(std::memory_order_relaxed), 0.0f, 1.0f);
            const int type = part.filterType.load(std::memory_order_relaxed);
            const float cutoff = 20.0f * std::pow(1000.0f, knob);                  // 20 Hz .. 20 kHz
            if (type == SamplerPartSound::HighPass) highPass = knob > 0.015f;
            else if (type == SamplerPartSound::BandPass) bandPass = true;
            else lowPass = knob < 0.985f;
            const float attack = std::clamp(part.attack.load(std::memory_order_relaxed), 0.0f, 1.0f);
            riseStep = 1.0f / std::max(1.0f, static_cast<float>(m_rate) * 0.005f * std::pow(200.0f, attack));
            if (lowPass || highPass || bandPass) {
                // State variable filter (TPT): stable up to high resonance, the same maths for both slopes.
                const float reso = std::clamp(part.reso.load(std::memory_order_relaxed), 0.0f, 1.0f);
                g = std::tan(3.14159265f * std::min(cutoff, 0.45f * static_cast<float>(m_rate)) / static_cast<float>(m_rate));
                k = 1.41421356f - 1.34f * reso;
                a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
            }
            const float decay = std::clamp(part.decay.load(std::memory_order_relaxed), 0.0f, 1.0f);
            if (decay < 0.995f && !sample->loop) {   // 30 ms up to 9 s time constant
                const float tau = 0.03f * std::pow(300.0f, decay);
                decayStep = std::exp(-1.0f / (tau * static_cast<float>(m_rate)));
            }
            fx = part.fx.load(std::memory_order_relaxed);
            fxAmount = std::clamp(part.fxAmount.load(std::memory_order_relaxed), 0.0f, 1.0f);
            if (fxAmount <= 0.001f) fx = SamplerPartSound::FxOff;
            driveGain = 1.0f + fxAmount * 18.0f;
            driveNorm = 0.25f / std::tanh(driveGain * 0.25f);
            crushStep = std::exp2(15.0f - fxAmount * 12.0f);                  // 16 bit down to 4 bit
            crushHold = 1 + static_cast<int>(fxAmount * 24.0f);               // sample rate divider
            ringStep = 6.2831853f * 60.0f * std::pow(25.0f, fxAmount) / static_cast<float>(m_rate);
        }
        for (int i = 0; i < samples; ++i) {
            std::array<float, 2> value {};
            if (v.tailRemaining > 0) {
                const float tailGain = v.tailRemaining / std::max(1.0, m_rate * 0.005);
                for (int ch = 0; ch < 2; ++ch) value[ch] = v.tail[ch] * tailGain;
                --v.tailRemaining;
            }
            if (count && i >= offset && v.slot >= 0 && sample) {
                if (v.gateRemaining > 0 && --v.gateRemaining == 0) v.stopping = true;
                v.envelope = std::clamp(v.envelope + (v.stopping ? -step : riseStep), 0.0f, 1.0f);
                v.decayGain *= decayStep;
                if (decayStep < 1.0f && v.decayGain < 0.002f) v.stopping = true;
                const float amount = v.envelope * sample->gain * v.velocity * partLevel * v.decayGain;
                const float ring = fx == SamplerPartSound::FxRing ? static_cast<float>(std::sin(v.ringPhase)) : 0.0f;
                if (fx == SamplerPartSound::FxRing) v.ringPhase = std::fmod(v.ringPhase + ringStep, 6.28318530718);
                if (fx == SamplerPartSound::FxCrush) v.crushCount = (v.crushCount + 1) % crushHold;
                for (int ch = 0; ch < 2; ++ch) {
                    float x = v.scratch.getSample(ch, i - offset);
                    if (lowPass || highPass || bandPass) {
                        auto& st = v.svf[ch];
                        const float v3 = x - st[1];
                        const float v1 = a1 * st[0] + a2 * v3;
                        const float v2 = st[1] + a2 * st[0] + a3 * v3;
                        st[0] = 2.0f * v1 - st[0]; st[1] = 2.0f * v2 - st[1];
                        x = lowPass ? v2 : bandPass ? k * v1 : x - k * v1 - v2;
                    }
                    switch (fx) {
                    case SamplerPartSound::FxDrive: x = std::tanh(x * driveGain) * driveNorm; break;
                    case SamplerPartSound::FxCrush:
                        if (v.crushCount == 0) v.crushHeld[ch] = std::round(x * crushStep) / crushStep;
                        x = v.crushHeld[ch];
                        break;
                    case SamplerPartSound::FxRing: x = x * (1.0f - fxAmount) + x * ring * fxAmount; break;
                    default: break;
                    }
                    const float shaped = x * amount * (ch == 0 ? panLeft : panRight);
                    value[ch] += shaped;
                    if (fx == SamplerPartSound::FxDelay)
                        (ch == 0 ? m_sendLeft : m_sendRight)[static_cast<std::size_t>(i)] += shaped * fxAmount;
                }
            }
            for (int ch = 0; ch < 2; ++ch) {
                const float finite = std::isfinite(value[ch]) ? value[ch] : 0;
                (ch == 0 ? m_busLeft : m_busRight)[static_cast<std::size_t>(i)] += finite;
                v.last[ch] = finite;
            }
        }
        if (v.slot >= 0 && v.stopping && v.envelope <= 0) retire(v);
        publishVoice(v, beat + samples / m_rate * clock.bpm / 60);
    }
    // The shared echo of the DELAY effect: a dotted eighth that bounces between left and right.
    if (!m_delayLeft.empty()) {
        const std::size_t size = m_delayLeft.size();
        const double bpm = clock.bpm >= 20 ? clock.bpm : 120.0;
        const std::size_t delay = std::clamp<std::size_t>(
            static_cast<std::size_t>(60.0 / bpm * 0.75 * m_rate), 1, size - 2);
        for (int i = 0; i < samples; ++i) {
            const std::size_t read = (m_delayWrite + size - delay) % size;
            const float echoLeft = m_delayLeft[read], echoRight = m_delayRight[read];
            m_delayLeft[m_delayWrite] = std::clamp(m_sendLeft[static_cast<std::size_t>(i)] + echoRight * 0.5f, -4.0f, 4.0f);
            m_delayRight[m_delayWrite] = std::clamp(m_sendRight[static_cast<std::size_t>(i)] + echoLeft * 0.5f, -4.0f, 4.0f);
            m_busLeft[static_cast<std::size_t>(i)] += echoLeft;
            m_busRight[static_cast<std::size_t>(i)] += echoRight;
            m_delayWrite = (m_delayWrite + 1) % size;
        }
    }
    processBus(program, cueBuffer, samples, outputOffset, gain, previousGain, cueTarget, previousCueGain);
    renderPreview(cueBuffer, samples, outputOffset);
    m_smoothedGain = gain;
    m_smoothedCueGain = cueTarget;
}
