#include "audio/AudioBusMixer.h"

#include <algorithm>
#include <cmath>

void AudioOutputRouter::write(const juce::AudioBuffer<float>& masterTap,
                              const juce::AudioBuffer<float>& headphones,
                              const AudioParameters& parameters,
                              juce::AudioBuffer<float>& hardwareOutput,
                              int outputStart,
                              int samples, const juce::AudioBuffer<float>* boothTap) const noexcept
{
    // Booth follows the post-limiter Master Tap. Its separate level is hardware-only.
    writeStereo(masterTap, hardwareOutput, outputStart, samples,
                parameters.masterFirstChannel);
    writeStereo(boothTap ? *boothTap : masterTap, hardwareOutput, outputStart, samples,
                parameters.boothFirstChannel);
    writeStereo(headphones, hardwareOutput, outputStart, samples,
                parameters.headphonesFirstChannel);
}

void AudioOutputRouter::writeStereo(const juce::AudioBuffer<float>& source,
                                    juce::AudioBuffer<float>& destination,
                                    int destinationStart,
                                    int samples,
                                    int firstPhysicalChannel) noexcept
{
    if (firstPhysicalChannel < 1 || source.getNumChannels() < 1
        || source.getNumSamples() < samples)
        return;
    const int left = firstPhysicalChannel - 1;
    const int right = left + 1;
    if (right >= destination.getNumChannels() || destinationStart < 0
        || destinationStart + samples > destination.getNumSamples())
        return; // Missing/unavailable bus is silent. There is no fallback route.

    const float* sourceL = source.getReadPointer(0);
    const float* sourceR = source.getReadPointer(std::min(1, source.getNumChannels() - 1));
    float* destinationL = destination.getWritePointer(left, destinationStart);
    float* destinationR = destination.getWritePointer(right, destinationStart);
    for (int sample = 0; sample < samples; ++sample) {
        destinationL[sample] = std::isfinite(sourceL[sample]) ? sourceL[sample] : 0.0f;
        destinationR[sample] = std::isfinite(sourceR[sample]) ? sourceR[sample] : 0.0f;
    }
}

void MasterMixer::prepare(double sampleRate, int maximumBlockSize)
{
    m_sampleRate = std::max(1.0, sampleRate);
    const auto split = [this](double hz) {
        return static_cast<float>(-std::expm1(-juce::MathConstants<double>::twoPi * hz / m_sampleRate));
    };
    m_bassSplit = split(180.0);
    m_filterSplit = split(950.0);
    m_masterFx.prepare(m_sampleRate, maximumBlockSize, 2);
    m_rmx.prepare(m_sampleRate, maximumBlockSize);
    m_rmxBus.setSize(2, std::max(maximumBlockSize, 8192), false, true, false);
    m_rmxBus.clear();
    m_limiter.prepare(m_sampleRate, maximumBlockSize, 2);
    reset();
}

void MasterMixer::reset() noexcept
{
    m_crossfaderGain.fill(1.0f);
    m_inputGain.fill(1.0f);
    m_transitionFilters = {};
    for (auto& gain : m_publishedCrossfaderGain)
        gain.store(1.0f, std::memory_order_release);
    m_masterGain = 1.0f;
    m_meter = {};
    m_limiter.reset();
}

float MasterMixer::crossfaderTarget(float position,
                                    CrossfaderAssignment assignment,
                                    CrossfaderCurve curve) noexcept
{
    if (assignment == CrossfaderAssignment::Thru)
        return 1.0f;

    const float t = std::clamp((position + 1.0f) * 0.5f, 0.0f, 1.0f);
    const float side = assignment == CrossfaderAssignment::A ? 1.0f - t : t;
    switch (curve) {
    case CrossfaderCurve::ConstantPower:
        return std::sin(side * juce::MathConstants<float>::halfPi);
    case CrossfaderCurve::Smooth:
        return side * side * (3.0f - 2.0f * side);
    case CrossfaderCurve::Scratch:
        return side >= 0.08f ? 1.0f : 0.0f;
    }
    return side;
}

void MasterMixer::mixPrograms(
    const std::array<const juce::AudioBuffer<float>*, kDeckCount>& programs,
    const std::array<const juce::AudioBuffer<float>*, kDeckCount>& tailReturns,
    const AudioParameters& parameters,
    juce::AudioBuffer<float>& master,
    int samples) noexcept
{
    master.clear(0, 0, samples);
    master.clear(1, 0, samples);
    if (samples <= 0)
        return;
    const bool busFits = samples <= m_rmxBus.getNumSamples();
    if (busFits) { m_rmxBus.clear(0, 0, samples); m_rmxBus.clear(1, 0, samples); }
    const int routedDecks = busFits && m_rmx.enabled() ? m_rmx.deckMask() : 0;

    const float smoothStep = 1.0f / static_cast<float>(
        std::max(1, static_cast<int>(m_sampleRate * 0.005)));
    for (std::size_t deck = 0; deck < programs.size(); ++deck) {
        const auto* program = programs[deck];
        const auto* tail = tailReturns[deck];
        const bool hasProgram = program && program->getNumChannels() > 0
            && program->getNumSamples() >= samples;
        const bool hasTail = tail && tail->getNumChannels() > 0
            && tail->getNumSamples() >= samples;

        const auto assignment = parameters.crossfaderAssignments[deck];
        const auto effect = parameters.crossfaderEffect;
        const bool effectEnabled = effect != CrossfaderEffect::Off
            && parameters.crossfaderEffectAmount > 0.0f
            && parameters.crossfaderCurve != CrossfaderCurve::Scratch;
        const float target = crossfaderTarget(parameters.crossfaderPosition, assignment,
                                             parameters.crossfaderCurve);
        const float position = std::clamp(parameters.crossfaderPosition, -1.0f, 1.0f);
        const float side = assignment == CrossfaderAssignment::A
            ? (1.0f - position) * 0.5f : (1.0f + position) * 0.5f;
        float cutTarget = 0.0f;
        float split = m_bassSplit;
        if (assignment != CrossfaderAssignment::Thru) {
            if (effectEnabled) {
                const bool filter = effect == CrossfaderEffect::Filter;
                split = filter ? m_filterSplit : m_bassSplit;
                const float cut = std::min((1.0f - side) * (filter ? 1.45f : 1.0f), 1.0f);
                cutTarget = cut * cut * (3.0f - 2.0f * cut)
                    * parameters.crossfaderEffectAmount * (filter ? 1.0f : 0.9f);
            } else if (deck < parameters.automixBassCuts.size()) {
                // Queue Automix keeps its planned bass exchange without writing manual EQ.
                cutTarget = parameters.automixBassCuts[deck];
            }
        }
        const float startGain = m_crossfaderGain[deck];
        const bool fastCut = parameters.crossfaderCurve == CrossfaderCurve::Scratch;
        const float* sourceL = hasProgram ? program->getReadPointer(0) : nullptr;
        const float* sourceR = hasProgram
            ? program->getReadPointer(std::min(1, program->getNumChannels() - 1)) : nullptr;
        const float* tailL = hasTail ? tail->getReadPointer(0) : nullptr;
        const float* tailR = hasTail
            ? tail->getReadPointer(std::min(1, tail->getNumChannels() - 1)) : nullptr;
        const bool routed = (routedDecks >> deck) & 1;
        float* masterL = routed ? m_rmxBus.getWritePointer(0) : master.getWritePointer(0);
        float* masterR = routed ? m_rmxBus.getWritePointer(1) : master.getWritePointer(1);
        float gain = fastCut ? target : startGain;
        const float inputTarget = parameters.deckInputSuppressed[deck] ? 0.0f : 1.0f;
        float inputGain = m_inputGain[deck];
        auto& filter = m_transitionFilters[deck];
        const bool processEffect = hasProgram && (cutTarget > 0.0f || filter.cut > 0.0f);
        const float filterStep = smoothStep * 0.25f;
        if (!processEffect)
            filter = {};
        else if (filter.coefficient == 0.0f)
            filter = {0.0f, split, sourceL[0], sourceR[0]};
        for (int sample = 0; sample < samples; ++sample) {
            if (!fastCut)
                gain = std::clamp(target, gain - smoothStep, gain + smoothStep);
            inputGain = std::clamp(inputTarget, inputGain - smoothStep, inputGain + smoothStep);
            float left = sourceL ? sourceL[sample] : 0.0f;
            float right = sourceR ? sourceR[sample] : 0.0f;
            if (processEffect) {
                filter.cut = std::clamp(cutTarget, filter.cut - filterStep, filter.cut + filterStep);
                filter.coefficient = std::clamp(split, filter.coefficient - filterStep,
                                               filter.coefficient + filterStep);
                filter.lowL += filter.coefficient * (left - filter.lowL);
                filter.lowR += filter.coefficient * (right - filter.lowR);
                left -= filter.cut * filter.lowL;
                right -= filter.cut * filter.lowR;
            }
            left += tailL ? tailL[sample] : 0.0f;
            right += tailR ? tailR[sample] : 0.0f;
            masterL[sample] += left * gain * inputGain;
            masterR[sample] += right * gain * inputGain;
        }
        m_inputGain[deck] = inputGain;
        m_crossfaderGain[deck] = gain;
        m_publishedCrossfaderGain[deck].store(gain, std::memory_order_release);
    }
}

void MasterMixer::finalize(const AudioParameters& parameters,
                           juce::AudioBuffer<float>& master,
                           int samples,
                           juce::AudioBuffer<float>* preMasterGainTap) noexcept
{
    const auto requestedFx = static_cast<EffectType>(parameters.masterFxType);
    if (m_masterFx.getRequestedEffectType() != requestedFx)
        m_masterFx.setEffectType(requestedFx);
    m_masterFx.setBandMask(parameters.masterFxBandMask);
    m_masterFx.setQuantizeEnabled(parameters.masterFxQuantize);
    m_masterFx.setBeatSyncPosition(parameters.masterFxBeatPosition, parameters.masterFxBeatDuration);
    m_masterFx.setAmount(parameters.masterFxAmount);
    m_masterFx.setExternalDelayTime(parameters.masterFxExternalDelaySeconds, parameters.masterFxFalling);
    m_masterFx.setPrimaryParam(parameters.masterFxPrimaryParameter);
    m_masterFx.process(master, 0, samples);
    if (m_rmx.enabled() && master.getNumChannels() >= 2 && samples <= m_rmxBus.getNumSamples()) {
        float* busL = m_rmxBus.getWritePointer(0);
        float* busR = m_rmxBus.getWritePointer(1);
        m_rmx.process(busL, busR, samples);
        master.addFrom(0, 0, m_rmxBus, 0, 0, samples);
        master.addFrom(1, 0, m_rmxBus, 1, 0, samples);
        m_rmxBus.clear(0, 0, samples);
        m_rmxBus.clear(1, 0, samples);
    }
    // Fold after stereo master FX, before cue tap, metering and protection.
    // Both meters and the recording/output tap must describe the audible mix.
    if (parameters.masterMono) {
        auto* left = master.getWritePointer(0);
        auto* right = master.getWritePointer(1);
        for (int i = 0; i < samples; ++i) left[i] = right[i] = (left[i] + right[i]) * 0.5f;
    }

    // MASTER CUE monitors the canonical mix (including Master FX), but it is
    // electrically upstream of the hardware MASTER LEVEL control. Preserve
    // that exact tap before applying output gain and the master limiter.
    if (preMasterGainTap
        && preMasterGainTap != &master
        && preMasterGainTap->getNumChannels() >= 2
        && preMasterGainTap->getNumSamples() >= samples) {
        preMasterGainTap->copyFrom(0, 0, master, 0, 0, samples);
        preMasterGainTap->copyFrom(1, 0, master, 1, 0, samples);
    }

    const float targetGain = std::clamp(parameters.masterGain, 0.0f, 1.5f);
    const float gainStep = 1.0f / static_cast<float>(
        std::max(1, static_cast<int>(m_sampleRate * 0.010)));
    float* masterL = master.getWritePointer(0);
    float* masterR = master.getWritePointer(1);
    for (int sample = 0; sample < samples; ++sample) {
        m_masterGain = std::clamp(targetGain,
                                  m_masterGain - gainStep,
                                  m_masterGain + gainStep);
        masterL[sample] *= m_masterGain;
        masterR[sample] *= m_masterGain;
    }

    m_meter.preLimiterPeakL = master.getMagnitude(0, 0, samples);
    m_meter.preLimiterPeakR = master.getMagnitude(1, 0, samples);

    m_limiter.setEnabled(parameters.limiterEnabled);
    float* channels[2] { master.getWritePointer(0), master.getWritePointer(1) };
    m_meter.minimumGainReduction = m_limiter.processBlock(channels, 2, 0, samples);
    m_meter.finalPeakL = master.getMagnitude(0, 0, samples);
    m_meter.finalPeakR = master.getMagnitude(1, 0, samples);
}

void HeadphoneBus::prepare(double sampleRate, int maximumBlockSize)
{
    m_limiter.prepare(std::max(1.0, sampleRate), maximumBlockSize, 2);
    m_limiter.setThreshold(0.90f);
    m_limiter.setCeiling(1.0f);
    m_limiter.setSaturationAmount(0.0f);
    m_limiter.setEnabled(true);
    m_sampleRate = std::max(1.0, sampleRate);
    m_gain = 1.0f;
    m_deckGain.fill(0.0f);
    m_masterTapGain = 0.0f;
}

void HeadphoneBus::mix(
    const std::array<const juce::AudioBuffer<float>*, kDeckCount>& pfl,
    const juce::AudioBuffer<float>& masterTap,
    const AudioParameters& parameters,
    juce::AudioBuffer<float>& output,
    int samples,
    const juce::AudioBuffer<float>* preview) noexcept
{
    output.clear(0, 0, samples);
    output.clear(1, 0, samples);

    const float mix = std::clamp(parameters.headphoneMix, 0.0f, 1.0f);
    const float cueGain = std::cos(mix * juce::MathConstants<float>::halfPi);
    const float masterGain = parameters.masterCueEnabled
        ? std::sin(mix * juce::MathConstants<float>::halfPi) : 0.0f;

    // Every contribution slews toward its target over ~5 ms instead of stepping
    // at the block boundary. Pressing a channel CUE button, switching MASTER CUE
    // or sweeping the CUE MIX knob otherwise puts a discontinuity straight into
    // the headphone feed, which is heard as a click.
    const float step = 1.0f / static_cast<float>(
        std::max(1, static_cast<int>(m_sampleRate * 0.005)));

    float* outputL = output.getWritePointer(0);
    float* outputR = output.getWritePointer(1);

    const auto addSlewed = [&](const float* sourceL, const float* sourceR,
                               float target, float& gainState, bool masterSignal = false) noexcept {
        float gain = gainState;
        for (int sample = 0; sample < samples; ++sample) {
            gain = std::clamp(target, gain - step, gain + step);
            if (parameters.splitCue) {
                const float mono = (sourceL[sample] + sourceR[sample]) * 0.5f * gain;
                (masterSignal ? outputR : outputL)[sample] += mono;
            } else {
                outputL[sample] += sourceL[sample] * gain;
                outputR[sample] += sourceR[sample] * gain;
            }
        }
        gainState = gain;
    };

    for (std::size_t deck = 0; deck < pfl.size(); ++deck) {
        const auto* source = pfl[deck];
        if (!source || source->getNumChannels() < 1 || source->getNumSamples() < samples) {
            // No usable audio this block — there is nothing to fade out through,
            // so the next block has to start from silence.
            m_deckGain[deck] = 0.0f;
            continue;
        }

        const float target = parameters.pflEnabled[deck]
            && !parameters.deckInputSuppressed[deck] ? cueGain : 0.0f;
        if (target <= 0.0f && m_deckGain[deck] <= 0.0f)
            continue;

        const int right = std::min(1, source->getNumChannels() - 1);
        addSlewed(source->getReadPointer(0), source->getReadPointer(right),
                  target, m_deckGain[deck]);
    }

    if (masterTap.getNumChannels() >= 2 && masterTap.getNumSamples() >= samples) {
        if (masterGain > 0.0f || m_masterTapGain > 0.0f)
            addSlewed(masterTap.getReadPointer(0), masterTap.getReadPointer(1),
                      masterGain, m_masterTapGain, true);
    } else {
        m_masterTapGain = 0.0f;
    }

    if (preview && preview->getNumChannels() >= 2 && preview->getNumSamples() >= samples) {
        const auto* left = preview->getReadPointer(0);
        const auto* right = preview->getReadPointer(1);
        for (int i = 0; i < samples; ++i) {
            if (parameters.splitCue) outputL[i] += (left[i] + right[i]) * 0.5f;
            else { outputL[i] += left[i]; outputR[i] += right[i]; }
        }
    }
    const float targetGain = std::clamp(parameters.headphoneGain, 0.0f, 2.0f);
    output.applyGainRamp(0, 0, samples, m_gain, targetGain);
    output.applyGainRamp(1, 0, samples, m_gain, targetGain);
    m_gain = targetGain;

    float* channels[2] { output.getWritePointer(0), output.getWritePointer(1) };
    m_limiter.processBlock(channels, 2, 0, samples);
}
