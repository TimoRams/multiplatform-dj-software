#pragma once
#include "audio/formats/AudioFormats.h"
#include <QList>
#include <QThread>
#include <algorithm>
#include <array>
#include <cmath>

namespace brockdj::player {
inline constexpr int framesPerSecond = 150;
struct Peak {
    float full = 0;
    float low = 0;
    float mid = 0;
    float high = 0;

    void merge(const Peak& other)
    {
        full = std::max(full, other.full);
        low = std::max(low, other.low);
        mid = std::max(mid, other.mid);
        high = std::max(high, other.high);
    }
};

inline QList<Peak> readWaveform(juce::AudioFormatReader& reader, QThread* owner = nullptr)
{
    const auto channels = int(std::min(reader.numChannels, 2u));
    const auto length = reader.lengthInSamples;
    const auto sampleRate = reader.sampleRate;
    QList<Peak> frames(qsizetype(std::ceil(length * framesPerSecond / sampleRate)));
    constexpr int blockSize = 8192;
    juce::AudioBuffer<float> buffer(channels, blockSize);
    const auto lowAlpha = float(1 - std::exp(-2 * juce::MathConstants<double>::pi * 200 / sampleRate));
    const auto highAlpha = float(1 - std::exp(-2 * juce::MathConstants<double>::pi * 2500 / sampleRate));
    std::array<float, 2> low{}, high{};
    for (qint64 start = 0; start < length; start += blockSize) {
        if (owner && owner->isInterruptionRequested())
            return {};
        const auto count = int(std::min<qint64>(blockSize, length - start));
        if (!reader.read(&buffer, 0, count, start, true, channels == 2))
            return {};
        for (int sample = 0; sample < count; ++sample) {
            auto& frame = frames[qsizetype((start + sample) * framesPerSecond / sampleRate)];
            for (int channel = 0; channel < channels; ++channel) {
                const float value = buffer.getSample(channel, sample);
                low[channel] += lowAlpha * (value - low[channel]);
                high[channel] += highAlpha * (value - high[channel]);
                frame.merge({std::abs(value), std::abs(low[channel]), std::abs(high[channel] - low[channel]),
                             std::abs(value - high[channel])});
            }
        }
    }
    return frames;
}

} // namespace brockdj::player
