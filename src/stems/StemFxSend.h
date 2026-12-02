#pragma once

#include <array>
#include <juce_audio_basics/juce_audio_basics.h>

namespace brockdj::stems {

// Realtime handoff for a stereo effect send. The source and effect return
// share the exact same decoded samples and transport path.
class StemFxSend
{
public:
    using Weights = std::array<float, 4>;
    virtual ~StemFxSend() = default;
    virtual bool begin(int frames) noexcept = 0;
    virtual const Weights& advance() noexcept = 0;
    virtual void add(juce::AudioBuffer<float>& mix, int offset, int frames) noexcept = 0;

    juce::AudioBuffer<float> selected;
    bool hasSelection = false;
};

} // namespace brockdj::stems
