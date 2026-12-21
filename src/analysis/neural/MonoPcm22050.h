#pragma once

#include "audio/formats/AnalysisRead.h"
#include <QtGlobal>
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace analysis {

class MonoPcm22050 {
public:
    static constexpr int sampleRate = 22050;
    enum class Padding { Reflect, Edge };

    std::vector<float> read(juce::AudioFormatReader& reader, qint64 begin, int samples,
                            Padding padding, const std::function<bool()>& cooperate = {})
    {
        const double ratio = reader.sampleRate / sampleRate;
        if (!std::isfinite(ratio) || ratio < 0.01 || ratio > 64 || reader.numChannels == 0
            || reader.numChannels > 64 || samples <= 0)
            throw std::runtime_error("Unsupported analysis audio format");
        const auto length = static_cast<qint64>(std::llround(reader.lengthInSamples / ratio));
        if (length <= 0) throw std::runtime_error("Empty audio");
        const auto bounded = [length, padding](qint64 sample) {
            if (padding == Padding::Edge) return std::clamp(sample, qint64{0}, length - 1);
            if (length == 1) return qint64{0};
            const auto period = 2 * (length - 1);
            sample = (sample % period + period) % period;
            return std::min(sample, period - sample);
        };

        // Absolute coordinates keep overlapping analysis windows identical.
        prepareResampler(ratio);
        std::vector<float> pcm(samples);
        std::vector<std::vector<float>> channels(reader.numChannels);
        std::vector<float*> pointers(reader.numChannels);
        // Keep decoder memory bounded even for high-rate multichannel sources.
        // Overlapping reads retain the full FIR support at each block boundary.
        constexpr int blockSamples = 65'536;
        for (int block = 0; block < samples; block += blockSamples) {
            if (cooperate && !cooperate()) throw std::runtime_error("cancelled");
            const int end = std::min(samples, block + blockSamples);
            auto minSample = length - 1, maxSample = qint64{0};
            for (int i = block; i < end; ++i) {
                const auto index = bounded(begin + i);
                minSample = std::min(minSample, index);
                maxSample = std::max(maxSample, index);
            }
            const auto sourceStart = static_cast<qint64>(std::floor(minSample * ratio)) - radius;
            const auto sourceEnd = static_cast<qint64>(std::floor(maxSample * ratio)) + radius + 1;
            const auto sourceCount = static_cast<int>(sourceEnd - sourceStart);
            for (std::size_t channel = 0; channel < channels.size(); ++channel) {
                channels[channel].resize(sourceCount);
                pointers[channel] = channels[channel].data();
            }
            if (!brockdj::audio::readAnalysisBlock(reader, sourceStart, sourceCount, [&](int count) {
                    return reader.read(pointers.data(), static_cast<int>(pointers.size()), sourceStart, count);
                }))
                throw std::runtime_error("Cannot decode analysis audio at sample "
                                         + std::to_string(sourceStart));
            auto& mono = channels.front();
            if (channels.size() > 1) {
                for (int i = 0; i < sourceCount; ++i) {
                    double sum = 0.0;
                    for (const auto& channel : channels) sum += channel[i];
                    mono[i] = static_cast<float>(sum / channels.size());
                }
            }
            for (int i = block; i < end; ++i) {
                const double position = bounded(begin + i) * ratio;
                const auto center = static_cast<qint64>(position);
                if (radius == 0) {
                    pcm[i] = mono[center - sourceStart];
                } else {
                    const auto phase = std::lround((position - center) * phases);
                    const auto* kernel = kernels.data() + phase * (2 * radius + 1);
                    const auto* signal = mono.data() + center - sourceStart - radius;
                    float sum = 0.0f;
                    for (int j = 0; j < 2 * radius + 1; ++j) sum += signal[j] * kernel[j];
                    pcm[i] = sum;
                }
            }
        }
        return pcm;
    }

private:
    double kernelRatio = 0.0;
    int radius = 0;
    std::vector<float> kernels;
    static constexpr int phases = 512;

    void prepareResampler(double ratio)
    {
        if (ratio == kernelRatio) return;
        kernelRatio = ratio;
        const double cutoff = std::min(1.0, 1.0 / ratio) * 0.947;
        radius = ratio == 1.0 ? 0 : static_cast<int>(std::ceil(32.0 / cutoff));
        if (radius == 0) return;
        kernels.resize((phases + 1) * (2 * radius + 1));
        for (int phase = 0; phase <= phases; ++phase) {
            double sum = 0.0;
            auto* kernel = kernels.data() + phase * (2 * radius + 1);
            for (int j = -radius; j <= radius; ++j) {
                const double offset = j - double(phase) / phases;
                const double angle = std::numbers::pi * offset;
                const double sinc = std::abs(angle) < 1e-10 ? cutoff : std::sin(angle * cutoff) / angle;
                const double x = angle / radius;
                const double weight = std::abs(offset) <= radius
                    ? sinc * (0.42 + 0.5 * std::cos(x) + 0.08 * std::cos(2 * x)) : 0.0;
                kernel[j + radius] = static_cast<float>(weight);
                sum += weight;
            }
            for (int j = 0; j < 2 * radius + 1; ++j) kernel[j] /= static_cast<float>(sum);
        }
    }

};

} // namespace analysis
