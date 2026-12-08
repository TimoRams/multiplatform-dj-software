#include "audio/TimeStretchProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
#include <cstdlib>
#include <vector>

namespace {
class ToneSource final : public juce::AudioSource {
public:
    void prepareToPlay(int, double rate) override { sampleRate = rate; }
    void releaseResources() override {}
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
        ++renderCalls;
        if (!playing) {
            for (int channel = 0; channel < info.buffer->getNumChannels(); ++channel)
                for (int sample = 0; sample < info.numSamples; ++sample)
                    info.buffer->setSample(channel, info.startSample + sample, pausedValue);
            return;
        }
        for (int i=0;i<info.numSamples;++i) {
            const float value=static_cast<float>(0.2*std::sin(phase));
            phase += 2.0*juce::MathConstants<double>::pi*frequency/sampleRate;
            for(int ch=0;ch<info.buffer->getNumChannels();++ch)
                info.buffer->setSample(ch,info.startSample+i,value * (ch == 0 ? 1.0f : rightGain));
        }
    }
    [[nodiscard]] std::uint64_t getRenderCalls() const noexcept { return renderCalls; }
    bool playing = true;
    float pausedValue = 0.0f;
    double frequency = 220.0;
    float rightGain = 1.0f;
private:
    double sampleRate=48000.0, phase=0.0;
    std::uint64_t renderCalls=0;
};
class TransientSource final : public juce::AudioSource, public TimeStretchReadAheadSource {
public:
    void prepareToPlay(int, double) override { position = 0; }
    void releaseResources() override {}
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
        for (int sample = 0; sample < info.numSamples; ++sample, ++position) {
            const float value = position % 12000 == 3000 ? 0.8f : 0.0f;
            for (int channel = 0; channel < info.buffer->getNumChannels(); ++channel)
                info.buffer->setSample(channel, info.startSample + sample, value);
        }
    }
    bool readAhead(int offset, juce::AudioBuffer<float>& destination, int count) noexcept override {
        const auto start = static_cast<std::int64_t>(position) + offset;
        for (int sample = 0; sample < count; ++sample) {
            const auto index = start + sample;
            const float value = index >= 0 && index % 12000 == 3000 ? 0.8f : 0.0f;
            for (int channel = 0; channel < destination.getNumChannels(); ++channel)
                destination.setSample(channel, sample, value);
        }
        return true;
    }
private:
    std::uint64_t position = 0;
};

class PositionedSource final : public juce::AudioSource, public TimeStretchReadAheadSource {
public:
    void prepareToPlay(int, double rate) override { sampleRate = rate; }
    void releaseResources() override {}
    float valueAt(std::int64_t sample) const noexcept {
        if (sample < 0)
            return 0.0f;
        if (pulses)
            return sample % 6784 == 4736 ? 0.8f : 0.0f;
        return ramp ? 0.1f + static_cast<float>(sample) * 0.00001f
                    : static_cast<float>(0.2 * std::sin(sample * 220.0
                                      * juce::MathConstants<double>::twoPi / sampleRate));
    }
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
        for (int sample = 0; sample < info.numSamples; ++sample) {
            const float value = playing ? valueAt(position++) : 0.0f;
            for (int channel = 0; channel < info.buffer->getNumChannels(); ++channel)
                info.buffer->setSample(channel, info.startSample + sample, value);
        }
    }
    bool readAhead(int offset, juce::AudioBuffer<float>& destination, int count) noexcept override {
        for (int sample = 0; sample < count; ++sample)
            for (int channel = 0; channel < destination.getNumChannels(); ++channel)
                destination.setSample(channel, sample, valueAt(position + offset + sample));
        return true;
    }
    double readAheadPosition() noexcept override { return position / sampleRate; }
    std::int64_t position = 0;
    bool playing = true;
    bool ramp = false;
    bool pulses = false;
private:
    double sampleRate = 48'000.0;
};
bool require(bool value,const char* message){if(!value)std::cerr<<"FAIL: "<<message<<'\n';return value;}
bool finite(const juce::AudioBuffer<float>& b){for(int ch=0;ch<b.getNumChannels();++ch)for(int i=0;i<b.getNumSamples();++i)if(!std::isfinite(b.getSample(ch,i)))return false;return true;}
bool waitForGeneration(TimeStretchProcessor& source,std::uint64_t oldGeneration){
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    juce::AudioBuffer<float> b(2,256);
    while(std::chrono::steady_clock::now()<until){source.getNextAudioBlock({&b,0,256});if(source.activeConfigurationGeneration()>oldGeneration)return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    return false;
}

bool checkKeylockToneQuality()
{
    bool ok = true;
    constexpr int blockSize = 128;
    for (const double sampleRate : {44100.0, 48000.0, 96000.0})
    for (const double frequency : {55.0, 220.0, 1000.0, 10000.0}) {
        ToneSource tone;
        tone.rightGain = -0.5f;
        tone.frequency = frequency * 0.8;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.setTempoRatio(0.8);
        source.setPitchLockEnabled(true);
        source.prepareToPlay(blockSize, sampleRate);
        juce::AudioBuffer<float> block(2, blockSize);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (source.getLatencySamples() == 0 && std::chrono::steady_clock::now() < until) {
            source.getNextAudioBlock({&block, 0, blockSize});
            std::this_thread::sleep_for(std::chrono::duration<double>(blockSize / sampleRate));
        }
        ok &= require(source.getLatencySamples() > 0, "Signalsmith engages for quality measurement");
        const auto seeds = source.realtimeStats().keylockSeeds;
        // Reuse the live pipeline to exercise pitch updates in both directions.
        for (const double tempo : {0.8, 0.9, 1.0, 1.1, 1.2, 0.8}) {
            tone.frequency = frequency * tempo;
            source.setTempoRatio(tempo);
            const int settleSamples = 3 * source.getLatencySamples() + blockSize;
            for (int i = 0; i < settleSamples; i += blockSize)
                source.getNextAudioBlock({&block, 0, blockSize});
            double energy = 0.0;
            double stereoError = 0.0;
            int crossings = 0;
            double firstCrossing = 0.0, lastCrossing = 0.0;
            float previous = block.getSample(0, blockSize - 1);
            const int measuredSamples = static_cast<int>(sampleRate);
            std::vector<float> output;
            output.reserve(measuredSamples);
            const double expectedStep = 2.0 * juce::MathConstants<double>::pi * frequency / sampleRate;
            for (int offset = 0; offset < measuredSamples; offset += blockSize) {
                const int count = std::min(blockSize, measuredSamples - offset);
                source.getNextAudioBlock({&block, 0, count});
                for (int i = 0; i < count; ++i) {
                    const double value = block.getSample(0, i);
                    if (previous < 0.0f && value >= 0.0) {
                        // Sine interpolation avoids the substantial timing bias
                        // of a straight-line crossing near Nyquist.
                        const double crossingPhase = std::atan2(
                            value * std::sin(expectedStep), value * std::cos(expectedStep) - previous);
                        lastCrossing = offset + i - crossingPhase / expectedStep;
                        if (crossings++ == 0)
                            firstCrossing = lastCrossing;
                    }
                    previous = static_cast<float>(value);
                    output.push_back(static_cast<float>(value));
                    energy += value * value;
                    const double error = block.getSample(1, i) - tone.rightGain * value;
                    stereoError += error * error;
                }
            }
            energy /= measuredSamples;
            if (!require(crossings > 2, "quality measurement contains a sustained audible tone")) {
                ok = false;
                continue;
            }
            const double measuredHz = (crossings - 1) * sampleRate / (lastCrossing - firstCrossing);
            double sinProjection = 0.0, cosProjection = 0.0;
            double ss = 0.0, cc = 0.0, sc = 0.0;
            for (int i = 0; i < measuredSamples; ++i) {
                const double phase = 2.0 * juce::MathConstants<double>::pi * measuredHz * i / sampleRate;
                const double s = std::sin(phase), c = std::cos(phase);
                sinProjection += output[i] * s;
                cosProjection += output[i] * c;
                ss += s * s;
                cc += c * c;
                sc += s * c;
            }
            const double determinant = ss * cc - sc * sc;
            const double a = (sinProjection * cc - cosProjection * sc) / determinant;
            const double b = (cosProjection * ss - sinProjection * sc) / determinant;
            const double coherentEnergy = (a * sinProjection + b * cosProjection) / measuredSamples;
            const double gainDb = 10.0 * std::log10(std::max(1.0e-20, energy) / 0.02);
            const double residualDb = 10.0 * std::log10(std::max(1.0e-20, energy - coherentEnergy)
                                                       / std::max(1.0e-20, energy));
            const double pitchCents = 1200.0 * std::log2(measuredHz / frequency);
            // Regression limits, not a perceptual transparency guarantee. The
            // spectral peak mapper is less pitch-accurate for deep bass.
            const double pitchLimitCents = frequency < 100.0 ? 25.0 : 10.0;
            const bool quality = std::isfinite(gainDb) && std::isfinite(residualDb)
                && std::abs(gainDb) < 0.5 && residualDb < -40.0
                && std::isfinite(pitchCents) && std::abs(pitchCents) < pitchLimitCents;
            if (!quality || std::getenv("BROCKDJ_TIME_STRETCH_BENCHMARK"))
                std::cout << "keylock rate=" << sampleRate << " tone-hz=" << frequency
                          << " tempo=" << tempo << " gain-db=" << gainDb
                          << " residual-db=" << residualDb << " pitch-cents=" << pitchCents
                          << " stereo-error=" << stereoError / measuredSamples << '\n';
            ok &= require(quality, "Signalsmith preserves tone level and spectral purity across +/-20%");
            ok &= require(stereoError / measuredSamples < 1.0e-9,
                          "Signalsmith preserves stereo polarity and channel balance");
        }
        ok &= require(source.realtimeStats().keylockSeeds == seeds,
                      "tempo sweeps do not reseed the quality measurement pipeline");
    }
    return ok;
}

bool checkKeyShiftTonalitySwitch()
{
    ToneSource tone;
    tone.frequency = 10000.0;
    auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
    auto& source = *sourceStorage;
    source.setKeySemitoneOffset(12.0 * std::log2(1.2));
    source.setPitchLockEnabled(true);
    source.prepareToPlay(128, 48000.0);
    juce::AudioBuffer<float> block(2, 128);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (source.getLatencySamples() == 0 && std::chrono::steady_clock::now() < until) {
        source.getNextAudioBlock({&block, 0, 128});
        std::this_thread::sleep_for(std::chrono::duration<double>(128.0 / 48000.0));
    }
    bool ok = require(source.getLatencySamples() > 0, "Key Shift engages its pipeline");
    const auto seeds = source.realtimeStats().keylockSeeds;
    // At unity tempo the pitch factor stays identical across these toggles.
    // The frequency map must still change, without reseeding or rebuilding.
    for (const bool locked : {true, false, true}) {
        source.setPitchLockEnabled(locked);
        for (int i = 0; i < 3 * source.getLatencySamples() + 128; i += 128)
            source.getNextAudioBlock({&block, 0, 128});
        int crossings = 0;
        float previous = block.getSample(0, 127);
        for (int offset = 0; offset < 48000; offset += 128) {
            const int count = std::min(128, 48000 - offset);
            source.getNextAudioBlock({&block, 0, count});
            for (int i = 0; i < count; ++i) {
                const float value = block.getSample(0, i);
                crossings += previous < 0.0f && value >= 0.0f;
                previous = value;
            }
        }
        const double expectedHz = locked ? 12000.0
            : 10000.0 + 0.2 * TimeStretchProcessor::kKeyShiftTonalityLimitHz / std::sqrt(1.2);
        ok &= require(std::abs(crossings - expectedHz) < 5.0,
                      "keylock/Key Shift toggles update tonality even at an unchanged pitch factor");
    }
    ok &= require(source.realtimeStats().keylockSeeds == seeds,
                  "Key Shift tonality toggles preserve the running spectral state");
    return ok;
}
}

bool checkStreamingSeedCatchup()
{
    bool ok = true;
    for (const bool discontinuity : {false, true}) {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        std::atomic<bool> gate { false };
        source.prepareToPlay(128, 48'000.0);
        juce::AudioBuffer<float> block(2, 128);
        for (int i = 0; i < 128; ++i)
            source.getNextAudioBlock({&block, 0, 128});
        source.setSeedPreparationGateForTesting(&gate);
        source.setTempoRatio(0.8);
        source.setPitchLockEnabled(true);
        source.getNextAudioBlock({&block, 0, 128});
        const auto startedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (source.realtimeStats().seedJobsStarted == 0
               && std::chrono::steady_clock::now() < startedDeadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ok &= require(source.realtimeStats().seedJobsStarted == 1,
                      "streaming seed fixture holds a worker-owned seed");
        if (discontinuity)
            source.notifyTransportDiscontinuity();
        // Overflow both bridge slots while the worker is held, without losing
        // the direct stream or making the audio callback wait.
        for (int i = 0; i < 128; ++i) {
            source.getNextAudioBlock({&block, 0, 128});
            ok &= require(finite(block) && block.getRMSLevel(0, 0, 128) > 0.07f,
                          "full bridge slots preserve the complete audible direct stream");
        }
        const auto waitForJob = [&](std::uint64_t count) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (source.realtimeStats().seedJobsCompleted < count
                   && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return require(source.realtimeStats().seedJobsCompleted >= count,
                           "streaming seed worker finishes outside the audio callback");
        };
        gate.store(true, std::memory_order_release);
        ok &= waitForJob(1);
        source.getNextAudioBlock({&block, 0, 128});
        if (discontinuity)
            ok &= require(source.getLatencySamples() == 0
                              && source.realtimeStats().discardedSeedResults == 1,
                          "queued bridge stamps cannot validate a pre-discontinuity seed");
        ok &= waitForJob(2);
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(source.getLatencySamples() > 0 && finite(block)
                          && block.getRMSLevel(0, 0, 128) > 0.07f,
                      "streaming keylock catches up after slot overflow or transport change");
        const auto stats = source.realtimeStats();
        ok &= require(stats.prepareCallsFromAudioThread + stats.resetCallsFromAudioThread
                          + stats.prewarmCallsFromAudioThread + stats.bufferGrowthsFromAudioThread
                          + stats.blockingLockAttempts + stats.keylockSeedsOnAudioThread == 0,
                      "streaming bridge catch-up stays entirely off the audio callback");
    }
    return ok;
}

static_assert(noexcept(std::declval<TimeStretchProcessor&>().getNextAudioBlock(
    std::declval<const juce::AudioSourceChannelInfo&>())));

int main(){
    if (std::getenv("BROCKDJ_STREAMING_SEED_ONLY"))
        return checkStreamingSeedCatchup() ? 0 : 1;
    bool ok = true;
    {
        std::atomic<bool> gate { false };
        PositionedSource input;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&input);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48'000.0);
        source.setSeedPreparationGateForTesting(&gate);
        source.setTempoRatio(0.8);
        source.setPitchLockEnabled(true);
        juce::AudioBuffer<float> block(2, 128);
        for (int iteration = 0; iteration < 64; ++iteration) {
            const auto start = input.position;
            source.getNextAudioBlock({&block, 0, 128});
            for (int sample = 0; sample < 128; ++sample)
                ok &= require(block.getSample(0, sample) == input.valueAt(start + sample),
                              "blocked seed worker leaves the complete direct stream intact");
            ok &= require(source.getLatencySamples() == 0, "callback never waits for delayed worker");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ok &= require(source.realtimeStats().seedJobsStarted == 1
                       && source.realtimeStats().seedJobsCompleted == 0,
                       "delayed-worker test holds an actual in-flight seed");
        gate.store(true, std::memory_order_release);
        float previous = block.getSample(0, 127);
        float maximumTransitionStep = 0.0f;
        for (int iteration = 0; iteration < 200 && source.getLatencySamples() == 0; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            for (int sample = 0; sample < 128; ++sample) {
                maximumTransitionStep = std::max(maximumTransitionStep,
                    std::abs(block.getSample(0, sample) - previous));
                previous = block.getSample(0, sample);
            }
            ok &= require(block.getRMSLevel(0, 0, 128) > 0.04f,
                           "delayed-worker catch-up has no silent hole");
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(source.getLatencySamples() > 0, "keylock catches up after delayed worker release");
        for (int iteration = 0; iteration < 32; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            for (int sample = 0; sample < 128; ++sample) {
                maximumTransitionStep = std::max(maximumTransitionStep,
                    std::abs(block.getSample(0, sample) - previous));
                previous = block.getSample(0, sample);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(maximumTransitionStep < 0.035f, "delayed-worker handoff remains click-free");
        ok &= require(source.realtimeStats().keylockSeedsOnAudioThread == 0,
                       "delayed preparation stays off the callback");
        std::cout << "delayed-worker: direct-stream intact, keylock recovered\n";
    }
    {
        std::atomic<bool> gate { false };
        PositionedSource input;
        input.ramp = true;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&input);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48'000.0);
        source.setSeedPreparationGateForTesting(&gate);
        source.setTempoRatio(0.8);
        source.setPitchLockEnabled(true);
        juce::AudioBuffer<float> block(2, 128);
        source.getNextAudioBlock({&block, 0, 128});
        for (int attempt = 0; attempt < 1000 && source.realtimeStats().seedJobsStarted == 0; ++attempt)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ok &= require(source.realtimeStats().seedJobsStarted == 1, "seek test captures a worker-owned seed");
        const auto before = source.positionStamp();
        input.position = 10'000;
        source.notifyInputDiscontinuity();
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(source.positionStamp().seekGeneration > before.seekGeneration,
                       "seek advances the preparation generation");
        gate.store(true, std::memory_order_release);
        for (int attempt = 0; attempt < 1000 && source.realtimeStats().seedJobsCompleted == 0; ++attempt)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ok &= require(source.realtimeStats().seedJobsCompleted == 1,
                       "old worker result is ready before stale-result assertion");
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(source.getLatencySamples() == 0 && source.realtimeStats().discardedSeedResults == 1,
                       "ready result from before seek is discarded");
        for (int sample = 0; sample < 128; ++sample)
            ok &= require(block.getSample(0, sample) == input.valueAt(10'128 + sample),
                           "stale result never replays samples from before seek");
        for (int attempt = 0; attempt < 200 && source.getLatencySamples() == 0; ++attempt) {
            source.getNextAudioBlock({&block, 0, 128});
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(source.getLatencySamples() > 0, "fresh post-seek preparation engages");
        std::cout << "stale-seek-result: rejected=" << source.realtimeStats().discardedSeedResults << '\n';
    }
    {
        PositionedSource input;
        input.pulses = true;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&input);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48'000.0);
        source.setTempoRatio(0.8);
        source.setPitchLockEnabled(true);
        juce::AudioBuffer<float> block(2, 128);
        int checkedBlocks = 0;
        int activeBlocks = 0;
        int checkedTransients = 0;
        for (int cycle = 0; cycle < 12; ++cycle) {
            input.playing = false;
            source.setInputPlaybackActive(false);
            const auto pausedPosition = input.position;
            for (int pause = 0; pause < 1 + cycle % 8; ++pause) {
                source.getNextAudioBlock({&block, 0, 128});
                ok &= require(input.position == pausedPosition, "pause never consumes track samples");
            }
            input.playing = true;
            source.setInputPlaybackActive(true);
            const int playBlocks = cycle % 3 == 0 ? 1 : cycle % 3 == 1 ? 4 : 48;
            const auto expectedTransient = input.position + 4096;
            float peak = 0.0f;
            std::int64_t peakPosition = -1;
            int unexpectedSamples = 0;
            for (int play = 0; play < playBlocks; ++play) {
                const auto start = input.position;
                source.getNextAudioBlock({&block, 0, 128});
                ok &= require(input.position == start + 128, "resume advances each track interval exactly once");
                if (play >= 3) {
                    ++checkedBlocks;
                    activeBlocks += source.getLatencySamples() > 0;
                }
                if (playBlocks == 48) {
                    for (int sample = 0; sample < 128; ++sample) {
                        const float value = std::abs(block.getSample(0, sample));
                        if (value > peak) {
                            peak = value;
                            peakPosition = start + sample;
                        }
                        unexpectedSamples += value > 0.02f
                            && std::abs(start + sample - expectedTransient) > 240;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
            if (playBlocks == 48) {
                std::cout << "pause-transient cycle=" << cycle
                          << " offset=" << peakPosition - expectedTransient
                          << " unexpected-samples=" << unexpectedSamples << '\n';
                ok &= require(peak > 0.01f && std::abs(peakPosition - expectedTransient) <= 1,
                               "pause/resume neither skips nor repeats the track transient");
                ok &= require(unexpectedSamples == 0, "pause/resume emits no stale extra transient");
                ++checkedTransients;
            }
        }
        ok &= require(checkedBlocks > 100 && activeBlocks > 50, "pause-spam exercises active stretched output");
        ok &= require(checkedTransients == 4, "pause-spam checks four independent resumed transients");
        std::cout << "play-pause-spam: checked=" << checkedBlocks << " active=" << activeBlocks << '\n';
    }
    if (std::getenv("BROCKDJ_REQUIRE_KEYLOCK_ALIGNMENT") != nullptr) {
        TransientSource input;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&input);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setTempoRatio(0.8);
        juce::AudioBuffer<float> block(2, 128);
        std::vector<float> rendered;
        rendered.reserve(49152);
        for (int iteration = 0; iteration < 384; ++iteration) {
            if (iteration == 64)
                source.setPitchLockEnabled(true);
            source.getNextAudioBlock({&block, 0, 128});
            rendered.insert(rendered.end(), block.getReadPointer(0), block.getReadPointer(0) + 128);
            std::this_thread::sleep_for(std::chrono::duration<double>(128.0 / 48000.0));
        }
        ok &= require(source.getLatencySamples() > 0, "alignment test engaged keylock");
        for (const int expected : {27000, 39000}) {
            int strongest = expected - 3000;
            for (int sample = expected - 3000; sample <= expected + 3000; ++sample)
                if (std::abs(rendered[static_cast<std::size_t>(sample)])
                    > std::abs(rendered[static_cast<std::size_t>(strongest)]))
                    strongest = sample;
            std::cerr << "keylock transient offset=" << strongest - expected << " samples\n";
            ok &= require(std::abs(strongest - expected) <= 1,
                          "keylock transients remain aligned within one sample");
        }
    }
    for (const auto backend : {TimeStretchBackend::Signalsmith, TimeStretchBackend::RubberBand}) {
        ToneSource referenceTone;
        ToneSource lockedTone;
        auto referenceStorage = std::make_unique<TimeStretchProcessor>(&referenceTone);
        auto lockedStorage = std::make_unique<TimeStretchProcessor>(&lockedTone);
        auto& reference = *referenceStorage;
        auto& locked = *lockedStorage;
        locked.setBackend(backend);
        reference.prepareToPlay(128, 48000.0);
        locked.prepareToPlay(128, 48000.0);
        juce::AudioBuffer<float> expected(2, 128), actual(2, 128);
        for (int iteration = 0; iteration < 160; ++iteration) {
            locked.setPitchLockEnabled(iteration >= 16 && iteration < 128);
            reference.getNextAudioBlock({&expected, 0, 128});
            locked.getNextAudioBlock({&actual, 0, 128});
            for (int sample = 0; sample < 128; ++sample)
                ok &= require(expected.getSample(0, sample) == actual.getSample(0, sample),
                              "unity-tempo keylock toggles preserve every sample");
            ok &= require(locked.getLatencySamples() == 0,
                          "unity-tempo keylock adds no latency");
        }
        ok &= require(locked.realtimeStats().keylockSeeds == 0,
                      "unity-tempo keylock does not seed a stretcher");
    }
    {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setPitchLockEnabled(true);
        source.setTempoRatio(0.8);
        juce::AudioBuffer<float> block(2, 128);
        for (int iteration = 0; iteration < 200 && source.getLatencySamples() == 0; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(source.getLatencySamples() > 0, "keylock engages before discontinuity");
        source.notifyInputDiscontinuity();
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(source.getLatencySamples() == 0,
                      "a seek immediately stops emitting the old stretched stream");
        for (int iteration = 0; iteration < 8; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            ok &= require(source.getLatencySamples() == 0,
                          "a seek waits for fresh input before reseeding");
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
    }
    {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setPitchLockEnabled(true);
        source.setTempoRatio(0.8);
        juce::AudioBuffer<float> block(2, 128);
        for (int iteration = 0; iteration < 200 && source.getLatencySamples() == 0; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(source.getLatencySamples() > 0, "keylock engages before scratch");
        tone.playing = false;
        tone.pausedValue = 0.8f;
        source.setInputPlaybackActive(false);
        source.enterScratchBypass();
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(block.getSample(0, 127) > 0.2f,
                      "scratch input remains audible when leaving keylock while paused");
    }
    {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setPitchLockEnabled(true);
        source.setTempoRatio(0.8);
        juce::AudioBuffer<float> block(2, 128);
        bool engaged = false;
        for (int iteration = 0; iteration < 200 && !engaged; ++iteration) {
            source.getNextAudioBlock({&block, 0, 128});
            engaged = source.getLatencySamples() > 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(engaged, "keylock engages before pause transition");
        const float lastSample = block.getSample(0, 127);
        tone.playing = false;
        tone.pausedValue = 0.8f;
        source.setInputPlaybackActive(false);
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(std::abs(block.getSample(0, 0) - lastSample) < 0.01f,
                      "pausing keylock fades from the audible output");
        tone.pausedValue = 0.0f;
        source.getNextAudioBlock({&block, 0, 128});
        ok &= require(std::abs(block.getSample(0, 127)) < 0.01f,
                      "pausing keylock fades to silence without leaking the direct path");
    }
    ok &= checkKeylockToneQuality();
    ok &= checkKeyShiftTonalitySwitch();
    for (const auto backend : {TimeStretchBackend::Signalsmith, TimeStretchBackend::RubberBand}) {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.setBackend(backend);
        source.prepareToPlay(128, 48000.0);
        source.setPitchLockEnabled(true);
        source.setTempoRatio(0.8);
        juce::AudioBuffer<float> block(2, 128);
        for (const int pauseBlocks : {160, 1, 4}) {
            tone.playing = false;
            source.setInputPlaybackActive(false);
            for (int i = 0; i < pauseBlocks; ++i)
                source.getNextAudioBlock({&block, 0, 128});
            tone.playing = true;
            source.setInputPlaybackActive(true);
            bool engaged = false;
            float minimumRms = 1.0f;
            float windowEnergy = 0.0f;
            for (int i = 0; i < 140; ++i) {
                source.getNextAudioBlock({&block, 0, 128});
                engaged |= source.getLatencySamples() > 0;
                if (i >= 4) {
                    const float rms = block.getRMSLevel(0, 0, 128);
                    windowEnergy += rms * rms;
                    if (i % 4 == 3) {
                        minimumRms = std::min(minimumRms, std::sqrt(windowEnergy / 4.0f));
                        windowEnergy = 0.0f;
                    }
                }
                std::this_thread::sleep_for(std::chrono::duration<double>(128.0 / 48000.0));
            }
            if (minimumRms < 0.04f)
                std::cerr << "resume backend=" << static_cast<int>(backend)
                          << " minimum-rms=" << minimumRms << '\n';
            ok &= require(engaged, "keylock returns after play/pause");
            ok &= require(minimumRms >= 0.04f, "keylock resume does not replay paused silence");
        }
    }
    for (const auto backend : {TimeStretchBackend::Signalsmith, TimeStretchBackend::RubberBand})
    for (const double rate : {44100.0, 48000.0, 96000.0})
    for (const int samples : {64, 128, 512, 2048}) {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.setBackend(backend);
        source.prepareToPlay(samples, rate);
        source.setTempoRatio(0.92);
        juce::AudioBuffer<float> block(2, samples + 16);
        constexpr int start = 7;
        for (int i = 0; i < 32; ++i)
            source.getNextAudioBlock({&block, start, samples});
        float previous = block.getSample(0, start + samples - 1);
        source.setPitchLockEnabled(true);
        int lockedSamples = 0;
        float maximumEnableStep = 0.0f;
        int maximumStepSample = 0;
        int renderedSamples = 0;
        // The worker needs wall-clock time to seed regardless of device buffer size.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        const auto blockPeriod = std::chrono::duration<double>(samples / rate);
        while (std::chrono::steady_clock::now() < deadline) {
            source.getNextAudioBlock({&block, start, samples});
            for (int sample = start; sample < start + samples; ++sample) {
                const float value = block.getSample(0, sample);
                if (std::abs(value - previous) > maximumEnableStep) {
                    maximumEnableStep = std::abs(value - previous);
                    maximumStepSample = renderedSamples + sample - start;
                }
                previous = value;
            }
            renderedSamples += samples;
            const int latency = source.getLatencySamples();
            lockedSamples = latency > 0 ? lockedSamples + samples : 0;
            if (lockedSamples >= latency + 2 * samples)
                break;
            std::this_thread::sleep_for(blockPeriod);
        }
        if (maximumEnableStep >= 0.025f)
            std::cerr << "transition backend=" << static_cast<int>(backend)
                      << " rate=" << rate << " block=" << samples
                      << " maximum-step=" << maximumEnableStep
                      << " sample=" << maximumStepSample << '\n';
        ok &= require(maximumEnableStep < 0.025f, "enabling keylock has no waveform step");
        const int latency = source.getLatencySamples();
        const bool engaged = latency > 0 && lockedSamples >= latency + 2 * samples;
        if (!engaged) {
            const auto stats = source.realtimeStats();
            std::cerr << "incomplete keylock transition backend=" << static_cast<int>(backend)
                      << " rate=" << rate << " block=" << samples
                      << " locked-samples=" << lockedSamples << " latency=" << latency
                      << " jobs-started=" << stats.seedJobsStarted
                      << " jobs-completed=" << stats.seedJobsCompleted
                      << " worst-seed-us=" << stats.worstKeylockSeedMicros << '\n';
        }
        ok &= require(engaged, "both backends engage keylock at all device buffer sizes");
        for (int i = 0; i < 32; ++i)
            source.getNextAudioBlock({&block, start, samples});
        previous = block.getSample(0, start + samples - 1);
        source.setPitchLockEnabled(false);
        for (int i = 0; i < 4; ++i) {
            source.getNextAudioBlock({&block, start, samples});
            for (int sample = start; sample < start + samples; ++sample) {
                const float value = block.getSample(0, sample);
                ok &= require(std::abs(value - previous) < 0.025f,
                              "disabling keylock has no waveform step, including fade boundaries");
                previous = value;
            }
        }
        ok &= require(source.realtimeStats().keylockSeedsOnAudioThread == 0,
                      "keylock transitions never seed on the device callback");
    }
    {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setTempoRatio(0.9);
        juce::AudioBuffer<float> block(2, 128);
        for (int i = 0; i < 120; ++i) {
            source.setPitchLockEnabled(i % 3 != 0);
            source.setBackend(i % 2 == 0 ? TimeStretchBackend::Signalsmith
                                        : TimeStretchBackend::RubberBand);
            if (i % 11 == 0)
                source.setTrackGeneration(100 + i);
            source.getNextAudioBlock({&block, 0, 128});
            ok &= require(finite(block), "concurrent seeds and backend changes remain finite");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        source.setPitchLockEnabled(true);
        source.setBackend(TimeStretchBackend::Signalsmith);
        bool recovered = false;
        for (int i = 0; i < 500; ++i) {
            source.getNextAudioBlock({&block, 0, 128});
            if (source.activeBackend() == TimeStretchBackend::Signalsmith
                && source.getLatencySamples() > 0) {
                recovered = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        ok &= require(recovered, "rapid backend/keylock/track changes recover without a stuck bridge");
        ok &= require(source.realtimeStats().keylockSeedsOnAudioThread == 0,
                      "rapid transitions do not reset a stretcher in the callback");
    }
    {
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(128, 48000.0);
        source.setTempoRatio(0.92);
        juce::AudioBuffer<float> block(2, 128);
        for (int i = 0; i < 64; ++i)
            source.getNextAudioBlock({&block, 0, 128});
        source.setPitchLockEnabled(true);
        // Deliberately advance faster than a device, so the snapshot falls
        // behind even if the seed worker runs promptly.
        for (int i = 0; i < 32; ++i)
            source.getNextAudioBlock({&block, 0, 128});
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        bool engaged = false;
        float previous = block.getSample(0, 127);
        float maximumStep = 0.0f;
        for (int i = 0; i < 160; ++i) {
            source.getNextAudioBlock({&block, 0, 128});
            engaged |= source.getLatencySamples() > 0;
            for (int sample = 0; sample < 128; ++sample) {
                const float value = block.getSample(0, sample);
                maximumStep = std::max(maximumStep, std::abs(value - previous));
                previous = value;
            }
            std::this_thread::sleep_for(std::chrono::duration<double>(128.0 / 48000.0));
        }
        ok &= require(engaged, "a delayed seed catches up and eventually engages");
        ok &= require(maximumStep < 0.025f, "worker catch-up leaves no missing-input waveform splice");
        const auto seeds = source.realtimeStats().keylockSeeds;
        for (int i = 0; i < 64; ++i) {
            source.setTempoRatio(0.92 + 0.0001 * std::sin(i * 0.1));
            source.getNextAudioBlock({&block, 0, 128});
        }
        ok &= require(source.realtimeStats().keylockSeeds == seeds,
                      "continuous beatmatch rate corrections never reseed keylock");
    }
    {   // A loaded but paused deck still passes through this processor. It must
        // pull the silent router once, not spend FFT work filling a keylock
        // pipeline with silence on every callback.
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(512, 48000.0);
        source.setPitchLockEnabled(true);
        source.setTempoRatio(0.8);
        source.setInputPlaybackActive(false);
        juce::AudioBuffer<float> paused(2, 512);
        const auto callsBefore = tone.getRenderCalls();
        source.getNextAudioBlock({&paused, 0, paused.getNumSamples()});
        ok &= require(tone.getRenderCalls() == callsBefore + 1,
                      "paused keylock pulls its input only once");
        ok &= require(source.getLatencySamples() == 0,
                      "paused keylock bypasses the stretcher");
        source.setInputPlaybackActive(true);
    }
    { ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(512, 48000.0);
        source.setPitchLockEnabled(true);
        juce::AudioBuffer<float> settle(2,256);
        source.getNextAudioBlock({&settle,0,256});
        ok &= require(source.activeBackend() == TimeStretchBackend::Signalsmith,
                      "Signalsmith is active by default");
        const auto keylockGeneration = source.activeConfigurationGeneration();
        source.setPitchLockEnabled(false);
        source.getNextAudioBlock({&settle,0,256});
        source.setPitchLockEnabled(true);
        source.getNextAudioBlock({&settle,0,256});
        ok &= require(source.activeConfigurationGeneration() == keylockGeneration,
                      "toggling keylock never rebuilds a pipeline");
        const auto signalsmithGeneration = source.activeConfigurationGeneration();
        source.setBackend(TimeStretchBackend::RubberBand);
        ok &= require(waitForGeneration(source, signalsmithGeneration),
                      "Rubber Band backend switches through prepared pipeline");
        ok &= require(source.activeBackend() == TimeStretchBackend::RubberBand,
                      "Rubber Band becomes active after switching");
        source.setBackend(TimeStretchBackend::Signalsmith);
        ok &= require(waitForGeneration(source, source.activeConfigurationGeneration()),
                      "Signalsmith backend switches back through prepared pipeline");
        ok &= require(source.activeBackend() == TimeStretchBackend::Signalsmith,
                      "Signalsmith becomes active after switching back");
    }
    for(double rate:{44100.0,48000.0,96000.0,192000.0}){
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(8192,rate);
        for(int size:{64,128,256,512,1024,2048,4096,8192}){juce::AudioBuffer<float>b(2,size);source.getNextAudioBlock({&b,0,size});ok&=require(finite(b),"bypass finite");}
        { juce::AudioBuffer<float> mono(1,512); source.getNextAudioBlock({&mono,0,512}); ok&=require(finite(mono),"mono output finite"); }
        auto generation=source.activeConfigurationGeneration();
        source.setPitchLockEnabled(true); source.setTempoRatio(0.7);
        juce::AudioBuffer<float>b(2,8192);source.getNextAudioBlock({&b,0,8192});ok&=require(finite(b),"stretched finite");
        ok&=require(source.activeConfigurationGeneration()==generation,
                    "enabling keylock uses the standby pipeline instead of rebuilding");
        generation=source.activeConfigurationGeneration();
        const auto switchesBeforeNudge=source.realtimeStats().successfulPipelineSwitches;
        for(int i=0;i<300;++i){
            source.setTempoRatio(0.94+0.12*(i%2));
            juce::AudioBuffer<float> nudgeBlock(2,(i%2)==0?64:8192);
            source.getNextAudioBlock({&nudgeBlock,0,nudgeBlock.getNumSamples()});
            ok&=require(finite(nudgeBlock),"keylock nudge output finite");
        }
        source.setTempoRatio(1.0);
        source.getNextAudioBlock({&b,0,8192});
        ok&=require(source.activeConfigurationGeneration()==generation,
                    "keylock nudge does not rebuild a pipeline");
        ok&=require(source.realtimeStats().successfulPipelineSwitches==switchesBeforeNudge,
                    "keylock nudge does not switch a pipeline");
        const auto preScratchGeneration=source.activeConfigurationGeneration();
        const auto switchesBeforeScratch=source.realtimeStats().successfulPipelineSwitches;
        source.setTempoRatio(0.98);
        source.enterScratchBypass();
        for(int i=0;i<16;++i){source.getNextAudioBlock({&b,0,8192});std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        source.enterScratchBypass();
        for(int i=0;i<16;++i){source.getNextAudioBlock({&b,0,8192});std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        ok&=require(source.activeConfigurationGeneration()==preScratchGeneration
                        && source.realtimeStats().successfulPipelineSwitches==switchesBeforeScratch,
                    "scratching keeps the keylock pipeline instead of rebuilding it");
        source.endScratchBypass();source.getNextAudioBlock({&b,0,8192});
        ok&=require(finite(b),"scratch transition finite");
        ok&=require(source.activeConfigurationGeneration()==preScratchGeneration,
                    "scratch release resumes keylock without waiting for a rebuild");
        // All buffers bridge while the worker seeds. Keylock has to return
        // without waiting on a pipeline rebuild or seeding in the callback.
        int scratchReleaseBlocks = 0;
        const auto blockPeriod = std::chrono::nanoseconds(
            static_cast<long long>(1.0e9 * b.getNumSamples() / rate));
        auto nextReleaseBlock = std::chrono::steady_clock::now();
        while (source.getLatencySamples() == 0 && scratchReleaseBlocks < 64) {
            // Give the seed worker the time a real device grants between
            // callbacks; a free-running loop measures scheduler luck instead.
            nextReleaseBlock += blockPeriod;
            std::this_thread::sleep_until(nextReleaseBlock);
            source.getNextAudioBlock({&b,0,8192});
            ++scratchReleaseBlocks;
        }
        if (source.getLatencySamples() == 0) {
            const auto diagnostics = source.realtimeStats();
            std::cerr << "scratch-release rate=" << rate << " blocks=" << scratchReleaseBlocks
                      << " generation=" << source.activeConfigurationGeneration()
                      << " seeds=" << diagnostics.keylockSeeds
                      << " jobs-started=" << diagnostics.seedJobsStarted
                      << " jobs-completed=" << diagnostics.seedJobsCompleted
                      << " worst-seed-us=" << diagnostics.worstKeylockSeedMicros
                      << " discarded=" << diagnostics.discardedSeedResults << '\n';
        }
        ok&=require(source.getLatencySamples()>0,
                    "scratch release restores keylock after a bounded bridge");
        auto stats=source.realtimeStats();
        ok&=require(stats.prepareCallsFromAudioThread==0,"no prepare in callback");
        ok&=require(stats.resetCallsFromAudioThread==0,"no reset in callback");
        ok&=require(stats.prewarmCallsFromAudioThread==0,"no prewarm in callback");
        ok&=require(stats.bufferGrowthsFromAudioThread==0,"no buffer growth in callback");
        ok&=require(stats.blockingLockAttempts==0,"no callback locks");
        source.releaseResources();
    }
    {   // Turning keylock on must not punch a hole in the output. A freshly
        // built stretcher runs silent for its own latency — over 30 ms — unless
        // it is handed the audio that was just playing as pre-roll, and that
        // dropout is audible as a click on every toggle.
        ToneSource tone;
        auto sourceStorage = std::make_unique<TimeStretchProcessor>(&tone);
        auto& source = *sourceStorage;
        source.prepareToPlay(512,48000.0);
        juce::AudioBuffer<float> warm(2,512);
        for(int i=0;i<8;++i) source.getNextAudioBlock({&warm,0,512});
        const auto generation=source.activeConfigurationGeneration();
        source.setPitchLockEnabled(true); source.setTempoRatio(0.9);
        // Render across the whole transition. Whichever path the processor
        // spends bridging on the direct path while the worker seeds, the output
        // has to stay continuous.
        juce::AudioBuffer<float> b(2,256);
        int blocks=0,latencyWindow=0;
        double transitionSquares=0.0; int transitionCount=0;
        while(latencyWindow==0&&blocks<256){
            source.getNextAudioBlock({&b,0,256}); ++blocks;
            ok&=require(finite(b),"keylock transition output finite");
            latencyWindow=source.getLatencySamples();
            for(int i=0;i<256;++i){
                const float value=b.getSample(0,i);
                transitionSquares+=static_cast<double>(value)*value; ++transitionCount;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(6000));
        }
        ok&=require(source.activeConfigurationGeneration()==generation,
                    "keylock engages on the standby pipeline for the gap check");
        ok&=require(latencyWindow>0,"keylock reports a latency to check against");
        ok&=require(source.realtimeStats().keylockSeeds>0,
                    "engaging keylock seeds the stretcher from output history");
        // Everything up to and including the switch-over block, which is where
        // the dropout used to sit.
        ok&=require(std::sqrt(transitionSquares/transitionCount)>0.07,
                    "the keylock transition never goes quiet");
        // Only the stretcher's own latency window matters after that: it is
        // exactly the stretch that used to come out silent, and it is short
        // enough that later real audio cannot average the hole away.
        double sumOfSquares=0.0; int counted=0; float peak=0.0f;
        while(counted<latencyWindow){
            source.getNextAudioBlock({&b,0,256});
            ok&=require(finite(b),"keylock enable output finite");
            for(int i=0;i<256&&counted<latencyWindow;++i){
                const float value=b.getSample(0,i);
                sumOfSquares+=static_cast<double>(value)*value; ++counted;
                peak=std::max(peak,std::abs(value));
            }
        }
        // The tone sits at 0.2 amplitude, so continuous audio lands near 0.141
        // RMS. Half of that leaves room for the crossfade and the stretcher's
        // ripple; an unseeded pipeline reports 0 here.
        const double rms=std::sqrt(sumOfSquares/counted);
        ok&=require(rms>0.07,"enabling keylock does not silence the output");
        ok&=require(peak<1.0f,"enabling keylock does not overshoot");
    }
    std::mt19937 rng(0xB40CD5u); ToneSource tone;
    auto stressStorage = std::make_unique<TimeStretchProcessor>(&tone);
    auto& stress = *stressStorage;
    stress.prepareToPlay(8192,48000);
    for(int i=0;i<1000;++i){if(i%7==0)stress.setPitchLockEnabled((i/7)%2);stress.setTempoRatio(0.25+(rng()%700)/100.0);if(i%31==0)stress.enterScratchBypass();if(i%31==2)stress.endScratchBypass();const int sizes[]={64,128,256,512,1024,2048,4096,8192};juce::AudioBuffer<float>b(2,sizes[rng()%8]);stress.getNextAudioBlock({&b,0,b.getNumSamples()});ok&=require(finite(b),"stress finite");}
    const auto stats=stress.realtimeStats();ok&=require(stats.prepareCallsFromAudioThread+stats.resetCallsFromAudioThread+stats.prewarmCallsFromAudioThread+stats.bufferGrowthsFromAudioThread+stats.blockingLockAttempts==0,"all realtime counters zero");
    if(std::getenv("BROCKDJ_TIME_STRETCH_BENCHMARK")){
        for (const int blockSize : {64, 128, 512})
        for (const double tempo : {0.8, 1.2}) {
            std::array<ToneSource, 4> tones;
            std::array<std::unique_ptr<TimeStretchProcessor>, 4> decks;
            juce::AudioBuffer<float> output(2, blockSize);
            for (int i = 0; i < 4; ++i) {
                tones[i].frequency = (110.0 + 55.0 * i) * tempo;
                decks[i] = std::make_unique<TimeStretchProcessor>(&tones[i]);
                decks[i]->setTempoRatio(tempo);
                decks[i]->setPitchLockEnabled(true);
                decks[i]->prepareToPlay(blockSize, 48000.0);
            }
            const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(blockSize / 48000.0));
            auto deadline = std::chrono::steady_clock::now();
            const auto render = [&] {
                deadline += period;
                std::this_thread::sleep_until(deadline);
                const auto start = std::chrono::steady_clock::now();
                for (auto& deck : decks)
                    deck->getNextAudioBlock({&output, 0, blockSize});
                return std::chrono::duration<double, std::micro>(
                    std::chrono::steady_clock::now() - start).count();
            };
            const auto until = deadline + std::chrono::seconds(5);
            bool engaged = false;
            while (!engaged && std::chrono::steady_clock::now() < until) {
                render();
                engaged = std::all_of(decks.begin(), decks.end(),
                    [](const auto& deck) { return deck->getLatencySamples() > 0; });
            }
            ok &= require(engaged, "four-deck benchmark actually renders through Signalsmith");
            double total = 0.0, worst = 0.0;
            constexpr int measuredBlocks = 200;
            for (int i = 0; i < measuredBlocks; ++i) {
                const double micros = render();
                total += micros;
                worst = std::max(worst, micros);
            }
            std::cout << "keylock four-deck block=" << blockSize << " tempo=" << tempo
                      << " latency-samples=" << decks[0]->getLatencySamples()
                      << " budget-us=" << (1.0e6 * blockSize / 48000.0)
                      << " mean-us=" << total / measuredBlocks << " worst-us=" << worst << '\n';
        }
        juce::AudioBuffer<float>b(2,512);double total=0.0,worst=0.0;
        for(int i=0;i<1000;++i){const auto start=std::chrono::steady_clock::now();stress.getNextAudioBlock({&b,0,512});const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();total+=us;worst=std::max(worst,us);}
        std::cout<<"time-stretch 512-block mean-us="<<total/1000.0<<" worst-us="<<worst<<'\n';
        // Isolate the scratch-release transition, which is the block that seeds
        // the stretcher and therefore the worst realistic callback in a set.
        // Pace it like a real device: the seed budget is expressed in audio
        // time, so a free-running loop would burn through it instantly.
        for (int blockSize : {128, 512}) {
            ToneSource benchTone;
            auto benchStorage = std::make_unique<TimeStretchProcessor>(&benchTone);
            auto& bench = *benchStorage;
            bench.prepareToPlay(blockSize, 48000.0);
            bench.setPitchLockEnabled(true); bench.setTempoRatio(0.92);
            juce::AudioBuffer<float> rb(2, blockSize);
            const auto blockPeriod = std::chrono::nanoseconds(
                static_cast<long long>(1.0e9 * blockSize / 48000.0));
            const int settle = std::max(2, 48000 / blockSize / 20);
            auto deadline = std::chrono::steady_clock::now();
            double worstRelease = 0.0;
            const auto render = [&](bool measure) {
                deadline += blockPeriod;
                std::this_thread::sleep_until(deadline);
                const auto start = std::chrono::steady_clock::now();
                bench.getNextAudioBlock({&rb, 0, blockSize});
                if (measure)
                    worstRelease = std::max(worstRelease, std::chrono::duration<double, std::micro>(
                        std::chrono::steady_clock::now() - start).count());
            };
            for (int i = 0; i < 20; ++i) {
                for (int w = 0; w < settle; ++w) render(false);
                bench.enterScratchBypass();
                for (int w = 0; w < settle; ++w) render(false);
                bench.endScratchBypass();
                // Follow the whole transition, not just its first block: the
                // switch-over can land several callbacks after the release.
                for (int w = 0; w < settle; ++w) render(true);
            }
            const auto benchStats = bench.realtimeStats();
            std::cout << "keylock scratch-release block=" << blockSize
                      << " budget-us=" << (1.0e6 * blockSize / 48000.0)
                      << " worst-us=" << worstRelease
                      << " seeds=" << benchStats.keylockSeeds
                      << " inline=" << benchStats.keylockSeedsOnAudioThread
                      << " bridge-blocks=" << benchStats.keylockSeedBridgeBlocks
                      << " worst-seed-us=" << benchStats.worstKeylockSeedMicros
                      << " rebuilds=" << benchStats.successfulPipelineSwitches << '\n';
            bench.releaseResources();
        }
    }
    return ok?0:1;
}
