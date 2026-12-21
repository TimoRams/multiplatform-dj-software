#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>

namespace brockdj::audio {

// JUCE MP3Reader can advertise a padded frame count and then return false
// after writing the decoded prefix and zeroing the unavailable suffix. Verify
// the prefix independently. Other formats and earlier decode errors stay fatal.
template<class Read>
bool readAnalysisBlock(juce::AudioFormatReader& reader, juce::int64 start, int count, Read read)
{
    if (read(count)) return true;
    constexpr int tail = 2 * 1152;
    const auto safeEnd = reader.lengthInSamples - tail;
    if (reader.getFormatName() != "MP3 file" || !reader.usesFloatingPointData
        || safeEnd <= 0 || start + count <= safeEnd)
        return false;
    return start >= safeEnd || read(static_cast<int>(safeEnd - start));
}

inline bool readAnalysisBuffer(juce::AudioFormatReader& reader, juce::AudioBuffer<float>& dest,
                               juce::int64 start, int count)
{
    const bool success = readAnalysisBlock(reader, start, count, [&](int length) {
        return reader.read(&dest, 0, length, start, true, true);
    });
    // The failed JUCE buffer overload returns before duplicating mono.
    if (success && reader.numChannels == 1 && dest.getNumChannels() == 2)
        dest.copyFrom(1, 0, dest, 0, 0, count);
    return success;
}

} // namespace brockdj::audio
