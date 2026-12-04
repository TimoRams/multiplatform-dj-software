#pragma once

#include "fx/FxProcessor.h"
#include "stems/StemFxSend.h"

#include <algorithm>

class SelectiveColorFx final : public brockdj::stems::StemFxSend
{
public:
    static constexpr unsigned allParts = 0x0f;

    void prepare(double rate, int blockSize)
    {
        const int capacity = std::max(8192, blockSize);
        selected.setSize(2, capacity);
        m_processed.setSize(2, capacity);
        m_fx.prepareSoundColor(rate, capacity, 2);
        m_fx.setAmount(1.0f);
        m_step = 1.0f / static_cast<float>(std::max(1.0, rate * 0.015));
        m_tailFrames = static_cast<int>(rate * 3);
        m_weights = {};
        m_inactiveFrames = 0;
    }

    // Both sends and the full-mix path use the same callback-boundary mask.
    void setMask(unsigned mask) noexcept { m_mask = mask & allParts; }
    void setType(EffectType type) { m_fx.setEffectType(type); }
    void setKnob(float knob) { m_fx.setSCKnobValue(knob); }
    void setParameter(float parameter) { m_fx.setSCParamValue(parameter); }

    bool begin(int frames) noexcept override
    {
        const unsigned mask = m_mask;
        if (mask == allParts || frames > selected.getNumSamples() || frames <= 0) {
            m_weights = {};
            m_inactiveFrames = 0;
            return false;
        }
        m_fx.applyPendingCommandAtBlockBoundary();
        if (!FxProcessor::isColorFxType(m_fx.getEffectType()) || m_fx.soundColorAtRest()) {
            m_weights = {};
            m_inactiveFrames = 0;
            return false;
        }
        m_target = mask;
        hasSelection = false;
        selected.clear(0, frames);
        return true;
    }

    const Weights& advance() noexcept override
    {
        for (std::size_t part = 0; part < m_weights.size(); ++part) {
            const float target = (m_target & (1u << part)) ? 1.0f : 0.0f;
            m_weights[part] += std::clamp(target - m_weights[part], -m_step, m_step);
        }
        return m_weights;
    }

    void add(juce::AudioBuffer<float>& mix, int offset, int frames) noexcept override
    {
        if (m_target == 0 && !hasSelection) {
            m_inactiveFrames = 0;
            return;
        }
        // Echo and space can return audio after the selected input dries up.
        // Noise must never fabricate a send while the requested stems are missing.
        if (hasSelection)
            m_inactiveFrames = 1;
        else if (m_inactiveFrames == 0 || (m_fx.getEffectType() != EffectType::SoundColorDubEcho
                                          && m_fx.getEffectType() != EffectType::SoundColorSpace))
            return;
        else if (m_inactiveFrames >= m_tailFrames)
            return;
        else
            m_inactiveFrames += frames;

        for (int ch = 0; ch < 2; ++ch)
            m_processed.copyFrom(ch, 0, selected, ch, 0, frames);
        m_fx.process(m_processed, 0, frames);
        // Keep the original summed mix, including the model residual.
        // Only the difference between the selected dry and processed samples is added.
        float returnPeak = 0.0f;
        for (int ch = 0; ch < std::min(2, mix.getNumChannels()); ++ch) {
            const auto* dry = selected.getReadPointer(ch);
            const auto* wet = m_processed.getReadPointer(ch);
            auto* output = mix.getWritePointer(ch, offset);
            for (int i = 0; i < frames; ++i) {
                const float returned = wet[i] - dry[i];
                output[i] += returned;
                returnPeak = std::max(returnPeak, std::abs(returned));
            }
        }
        if (returnPeak > 0.00001f)
            m_inactiveFrames = 1;
    }

private:
    FxProcessor m_fx;
    juce::AudioBuffer<float> m_processed;
    unsigned m_mask = allParts;
    unsigned m_target = 0;
    Weights m_weights {};
    float m_step = 1.0f / 720.0f;
    int m_inactiveFrames = 0;
    int m_tailFrames = 0;
};
