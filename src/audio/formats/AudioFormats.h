#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace brockdj::audio {

#if !JUCE_MAC && !JUCE_IOS
void registerM4aAudioFormat(juce::AudioFormatManager& manager);
#endif

inline void registerAudioFormats(juce::AudioFormatManager& manager)
{
    manager.registerBasicFormats();
#if !JUCE_MAC && !JUCE_IOS
    registerM4aAudioFormat(manager);
#endif
}

} // namespace brockdj::audio
