#include "audio/formats/AnalysisRead.h"
#include "FeatureAnalysis.h"
#include "PitchClassProfile.h"
#include "analysis/SongParts.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace analysis {
namespace {

void normalize(std::vector<float>& values)
{
    if (values.empty())
        return;

    // A single drop, clipping transient or decoder discontinuity must not
    // shrink the onset curve for the remaining track. Scale against a robust
    // high percentile and merely saturate the few louder frames.
    std::vector<float> ordered = values;
    const std::size_t percentileIndex = std::min(
        ordered.size() - 1,
        static_cast<std::size_t>(std::floor(
            static_cast<double>(ordered.size() - 1) * 0.98)));
    std::nth_element(ordered.begin(),
                     ordered.begin() + static_cast<std::ptrdiff_t>(percentileIndex),
                     ordered.end());
    const float scale = ordered[percentileIndex];
    if (scale <= 1.0e-8f)
        return;
    const float inv = 1.0f / scale;
    for (float& v : values)
        v = std::clamp(v * inv, 0.0f, 1.0f);
}

float positiveFlux(const std::vector<float>& current,
                   const std::vector<float>& previous,
                   int firstBin,
                   int lastBin)
{
    double sum = 0.0;
    for (int i = firstBin; i <= lastBin; ++i)
        sum += std::max(0.0f, current[static_cast<size_t>(i)] - previous[static_cast<size_t>(i)]);
    return static_cast<float>(sum);
}

// Sliding mono window over a decoder.
//
// Frames overlap 4:1 (2048-sample frame, 512-sample hop), so reading one frame
// per hop decoded every sample four times and re-ran the channel downmix four
// times with it. Analysis positions only ever move forward, so one large block
// serves many frames: a seven-minute track now costs ~340 reader calls and one
// decode of each sample instead of ~43k calls and four.
class MonoWindow final
{
public:
    static constexpr int kCapacitySamples = 1 << 16;

    MonoWindow(juce::AudioFormatReader& reader, juce::int64 totalSamples)
        : m_reader(reader)
        , m_totalSamples(totalSamples)
        , m_channels(std::max(1, static_cast<int>(reader.numChannels)))
        , m_buffer(m_channels, kCapacitySamples)
        , m_mono(static_cast<std::size_t>(kCapacitySamples), 0.0f)
    {
    }

    // Returns a pointer to `length` mono samples starting at `start`, or
    // nullptr when the range cannot be served.
    const float* acquire(juce::int64 start, int length)
    {
        if (start < 0 || length <= 0 || length > kCapacitySamples)
            return nullptr;
        if (start < m_start || start + length > m_start + m_length) {
            const int toRead = static_cast<int>(std::min<juce::int64>(
                kCapacitySamples,
                std::max<juce::int64>(length, m_totalSamples - start)));
            m_buffer.clear();
            if (!brockdj::audio::readAnalysisBuffer(m_reader, m_buffer, start, toRead))
                return nullptr;
            const float invChannels = 1.0f / static_cast<float>(m_channels);
            for (int s = 0; s < toRead; ++s) {
                float mono = 0.0f;
                for (int ch = 0; ch < m_channels; ++ch)
                    mono += m_buffer.getSample(ch, s);
                m_mono[static_cast<std::size_t>(s)] = mono * invChannels;
            }
            m_start = start;
            m_length = toRead;
        }
        return m_mono.data() + (start - m_start);
    }

private:
    juce::AudioFormatReader& m_reader;
    juce::int64 m_totalSamples = 0;
    int m_channels = 1;
    juce::AudioBuffer<float> m_buffer;
    std::vector<float> m_mono;
    juce::int64 m_start = 0;
    int m_length = 0;
};

} // namespace

AnalysisFeatureExtractor::AnalysisFeatureExtractor()
    : AnalysisFeatureExtractor(Options{})
{
}

AnalysisFeatureExtractor::AnalysisFeatureExtractor(Options options)
    : m_options(options)
{
    m_options.frameSize = std::max(512, m_options.frameSize);
    m_options.hopSize = std::clamp(m_options.hopSize, 128, m_options.frameSize);
}

AnalysisFeatures AnalysisFeatureExtractor::extract(juce::AudioFormatReader& reader,
                                                   juce::Thread* cancelThread,
                                                   const std::function<void(double)>& onProgress,
                                                   const std::function<bool()>& shouldPause) const
{
    AnalysisFeatures out;
    out.sampleRate = reader.sampleRate > 0.0 ? reader.sampleRate : 44100.0;
    out.frameSize = m_options.frameSize;
    out.hopSize = m_options.hopSize;
    out.durationSec = out.sampleRate > 0.0
        ? static_cast<double>(reader.lengthInSamples) / out.sampleRate
        : 0.0;

    const int channels = static_cast<int>(reader.numChannels);
    if (channels <= 0 || reader.lengthInSamples <= 0)
        return out;

    const int order = static_cast<int>(std::ceil(std::log2(static_cast<double>(out.frameSize))));
    juce::dsp::FFT fft(order);
    const int fftSize = 1 << order;
    const int bins = fftSize / 2;

    MonoWindow monoWindow(reader, reader.lengthInSamples);
    std::vector<float> window(static_cast<size_t>(fftSize), 0.0f);
    for (int i = 0; i < out.frameSize; ++i)
        window[static_cast<size_t>(i)] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * i / std::max(1, out.frameSize - 1));

    std::vector<float> fftData(static_cast<size_t>(fftSize * 2), 0.0f);
    std::vector<float> magnitudes(static_cast<size_t>(bins + 1), 0.0f);
    std::vector<float> previousMagnitudes(static_cast<size_t>(bins + 1), 0.0f);

    const auto binForHz = [&](double hz) {
        return std::clamp(static_cast<int>(std::round((hz * fftSize) / out.sampleRate)), 1, bins);
    };
    const int lowLo = binForHz(20.0);
    const int lowHi = binForHz(180.0);
    const int midLo = binForHz(180.0);
    const int midHi = binForHz(2200.0);
    const int highLo = binForHz(2200.0);
    const int highHi = binForHz(std::min(12000.0, out.sampleRate * 0.45));

    const juce::int64 analysisSamples = (m_options.maxDurationSec > 0.0 && out.sampleRate > 0.0)
        ? std::min(reader.lengthInSamples,
                   static_cast<juce::int64>(m_options.maxDurationSec * out.sampleRate))
        : reader.lengthInSamples;
    const juce::int64 lastStart = std::max<juce::int64>(0, analysisSamples - out.frameSize);
    juce::int64 hopCount = 0;
    juce::int64 nextHarmonicSample = 0;
    const auto harmonicInterval = std::max<juce::int64>(1, std::llround(out.sampleRate * 0.125));
    const juce::int64 totalHops = std::max<juce::int64>(1, (lastStart / out.hopSize) + 1);

    for (juce::int64 pos = 0; pos <= lastStart; pos += out.hopSize) {
        if (cancelThread != nullptr && cancelThread->threadShouldExit())
            break;
        if ((hopCount & 0x3F) == 0) {
            while (shouldPause && shouldPause()
                   && (cancelThread == nullptr || !cancelThread->threadShouldExit())) {
                juce::Thread::sleep(4);
            }
        }

        if (onProgress && (hopCount & 0x3F) == 0)
            onProgress(static_cast<double>(hopCount) / static_cast<double>(totalHops));
        ++hopCount;

        const float* frame = monoWindow.acquire(pos, out.frameSize);
        if (frame == nullptr)
            break;

        std::fill(fftData.begin(), fftData.end(), 0.0f);
        double sumSq = 0.0;
        for (int s = 0; s < out.frameSize; ++s) {
            const float mono = frame[s];
            sumSq += static_cast<double>(mono) * static_cast<double>(mono);
            fftData[static_cast<size_t>(s)] = mono * window[static_cast<size_t>(s)];
        }

        fft.performRealOnlyForwardTransform(fftData.data());
        for (int b = 1; b <= bins; ++b) {
            const float re = fftData[static_cast<size_t>(2 * b)];
            const float im = fftData[static_cast<size_t>(2 * b + 1)];
            // Log compression makes spectral flux respond to musical changes
            // instead of being dominated by the loudest kick in the file.
            magnitudes[static_cast<size_t>(b)] = std::log1p(
                std::sqrt(re * re + im * im));
        }

        auto bandEnergy = [&](int lo, int hi) {
            double sum = 0.0;
            for (int b = lo; b <= hi; ++b) {
                const float mag = magnitudes[static_cast<size_t>(b)];
                sum += static_cast<double>(mag) * static_cast<double>(mag);
            }
            return static_cast<float>(std::sqrt(sum / static_cast<double>(std::max(1, hi - lo + 1))));
        };

        const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(out.frameSize)));
        const float low = bandEnergy(lowLo, lowHi);
        const float mid = bandEnergy(midLo, midHi);
        const float high = bandEnergy(highLo, highHi);
        const float flux = positiveFlux(magnitudes, previousMagnitudes, 1, bins);
        const float lowFlux = positiveFlux(magnitudes, previousMagnitudes, lowLo, lowHi);

        out.rms.push_back(rms);
        out.lowEnergy.push_back(low);
        out.midEnergy.push_back(mid);
        out.highEnergy.push_back(high);
        out.spectralFlux.push_back(flux);
        out.lowSpectralFlux.push_back(lowFlux);
        if (pos >= nextHarmonicSample) {
            out.harmony.push_back({(pos + out.frameSize * 0.5) / out.sampleRate,
                detail::pitchClassProfile(magnitudes, out.sampleRate / fftSize, true)});
            nextHarmonicSample += harmonicInterval;
        }

        // Every bin from 1..bins is rewritten next iteration and bin 0 is never
        // written, so swapping is equivalent to the copy this used to make.
        std::swap(previousMagnitudes, magnitudes);
    }

    const size_t n = out.rms.size();
    out.energyNovelty.assign(n, 0.0f);
    out.transientStrength.assign(n, 0.0f);
    out.onsetStrength.assign(n, 0.0f);
    for (size_t i = 1; i < n; ++i) {
        out.energyNovelty[i] = std::max(0.0f, out.rms[i] - out.rms[i - 1]);
        out.transientStrength[i] = 0.55f * out.spectralFlux[i]
                                 + 0.30f * out.lowSpectralFlux[i]
                                 + 0.15f * out.energyNovelty[i];
    }

    normalize(out.rms);
    normalize(out.lowEnergy);
    normalize(out.midEnergy);
    normalize(out.highEnergy);
    normalize(out.spectralFlux);
    normalize(out.lowSpectralFlux);
    normalize(out.energyNovelty);
    normalize(out.transientStrength);

    for (size_t i = 0; i < n; ++i) {
        out.onsetStrength[i] = std::clamp(0.45f * out.spectralFlux[i]
                                        + 0.30f * out.lowSpectralFlux[i]
                                        + 0.15f * out.transientStrength[i]
                                        + 0.10f * out.energyNovelty[i],
                                        0.0f, 1.0f);
    }
    normalize(out.onsetStrength);

    return out;
}

} // namespace analysis

namespace {

constexpr size_t kBarsPerBlock = 4;
constexpr float kLowPassCutoffHz = 250.0f;
constexpr float kSignalFloorNorm = 0.06f;

float computeRms(const std::vector<float>& mono) {
    if (mono.empty())
        return 0.0f;

    double sumSq = 0.0;
    for (float s : mono)
        sumSq += static_cast<double>(s) * static_cast<double>(s);

    return static_cast<float>(std::sqrt(sumSq / static_cast<double>(mono.size())));
}

QString colorForLabel(const QString& label) {
    if (label == QStringLiteral("HighEnergy"))
        return QStringLiteral("#D8563F");
    if (label == QStringLiteral("MediumEnergy"))
        return QStringLiteral("#7E9A58");
    if (label == QStringLiteral("LowEnergy"))
        return QStringLiteral("#496C96");
    if (label == QStringLiteral("SilenceOrOutro"))
        return QStringLiteral("#555555");
    return QStringLiteral("#00000000");
}

} // namespace

std::vector<TrackSegment> PhraseAnalyzer::analyze(juce::AudioFormatReader& reader,
                                                  const std::vector<double>& beatTimestamps,
                                                  double durationSec) const
{
    std::vector<double> downbeats;
    for (size_t i = 0; i < beatTimestamps.size(); i += 4)
        downbeats.push_back(beatTimestamps[i]);
    auto blocks = buildBlocks(downbeats, durationSec);
    if (blocks.empty())
        return {};

    extractFeatures(reader, blocks);
    blocks = groupBlocks(blocks, downbeats.size() >= 2 ? kBarsPerBlock : 1);
    normalizeAndLabel(blocks);
    return classifyParts(blocks, durationSec);
}

std::vector<TrackSegment> PhraseAnalyzer::analyze(const analysis::AnalysisFeatures& features,
                                                  const std::vector<TrackData::BeatMarker>& beats,
                                                  double durationSec,
                                                  std::vector<double>* detectedPhrases) const
{
    if (detectedPhrases) detectedPhrases->clear();
    if (features.rms.empty())
        return {};

    std::vector<double> downbeats;
    for (const auto& beat : beats) {
        if (beat.isDownbeat)
            downbeats.push_back(beat.positionSec);
    }
    if (downbeats.empty()) {
        for (size_t i = 0; i < beats.size(); i += 4)
            downbeats.push_back(beats[i].positionSec);
    }
    auto blocks = buildBlocks(downbeats, durationSec);
    if (blocks.empty())
        return {};

    auto harmonicFrame = features.harmony.cbegin();
    for (auto& block : blocks) {
        for (; harmonicFrame != features.harmony.cend() && harmonicFrame->timeSec < block.endTime;
             ++harmonicFrame)
            for (size_t pitch = 0; pitch < block.harmony.size(); ++pitch)
                block.harmony[pitch] += harmonicFrame->pitchClasses[pitch];
        const size_t startFrame = features.secondsToFrame(block.startTime);
        const size_t endFrame = std::min(features.rms.size(), features.secondsToFrame(block.endTime));
        if (startFrame >= endFrame || endFrame > features.rms.size())
            continue;

        double rms = 0.0;
        double low = 0.0;
        double mid = 0.0, high = 0.0;
        for (size_t i = startFrame; i < endFrame; ++i) {
            rms += features.rms[i];
            if (i < features.lowEnergy.size())
                low += features.lowEnergy[i];
            if (i < features.midEnergy.size() && i < features.highEnergy.size()) {
                mid += features.midEnergy[i];
                high += features.highEnergy[i];
            }
        }
        const double inv = 1.0 / static_cast<double>(endFrame - startFrame);
        block.overallRms = static_cast<float>(rms * inv);
        block.lowBandRms = static_cast<float>(low * inv);
        block.midBand = static_cast<float>(mid * inv);
        block.highBand = static_cast<float>(high * inv);
    }

    blocks = groupBlocks(blocks, downbeats.size() >= 2 ? kBarsPerBlock : 1);
    if (detectedPhrases && downbeats.size() >= 2) {
        for (const auto& block : blocks)
            if (block.contentBoundary) detectedPhrases->push_back(block.startTime);
    }
    normalizeAndLabel(blocks);
    auto segments = classifyParts(blocks, durationSec);
    for (auto& segment : segments) {
        const size_t startFrame = features.secondsToFrame(segment.startTime);
        const size_t endFrame = std::min(features.rms.size(), features.secondsToFrame(segment.endTime) + 1);
        if (startFrame >= endFrame)
            continue;
        double energy = 0.0;
        for (size_t i = startFrame; i < endFrame; ++i)
            energy += features.rms[i];
        segment.confidence = static_cast<float>(std::clamp(energy / static_cast<double>(endFrame - startFrame), 0.0, 1.0));
    }
    return segments;
}


std::vector<PhraseAnalyzer::PhraseBlock> PhraseAnalyzer::buildBlocks(
    const std::vector<double>& downbeats, double durationSec) const
{
    std::vector<PhraseBlock> blocks;
    if (!std::isfinite(durationSec) || durationSec <= 0.02)
        return blocks;

    const auto append = [&blocks](double start, double end) {
        if (end - start <= 0.01)
            return;
        PhraseBlock block;
        block.startTime = static_cast<float>(start);
        block.endTime = static_cast<float>(end);
        blocks.push_back(block);
    };

    double start = 0.0;
    if (downbeats.size() >= 2) {
        for (size_t i = 1; i < downbeats.size(); ++i) {
            const double end = downbeats[i];
            if (std::isfinite(end) && end - start > 0.01 && durationSec - end > 0.01) {
                append(start, end);
                start = end;
            }
        }
    } else {
        constexpr double fallbackBlockSeconds = 8.0;
        for (double end = fallbackBlockSeconds; end < durationSec - 0.01; end += fallbackBlockSeconds) {
            append(start, end);
            start = end;
        }
    }
    append(start, durationSec);
    return blocks;
}

// Keep four-bar context for classification, but let a sustained change on any
// downbeat replace nearby coarse boundaries. A single fill has the old energy
// on both sides, so it cannot establish a new section by itself.
std::vector<PhraseAnalyzer::PhraseBlock> PhraseAnalyzer::groupBlocks(
    const std::vector<PhraseBlock>& bars, size_t blocksPerGroup) const
{
    float maxOverall = 0.0f;
    float maxLow = 0.0f;
    for (const auto& bar : bars) {
        maxOverall = std::max(maxOverall, bar.overallRms);
        maxLow = std::max(maxLow, bar.lowBandRms);
    }
    std::vector<bool> transition(bars.size(), false);
    std::vector<bool> arrangementBoundary(bars.size(), false);
    std::vector<float> harmonicNovelty(bars.size(), 0.0f);
    // A four-bar window on each side discounts chord changes inside a
    // repeating progression. Use two time blocks without a beatgrid.
    const size_t context = blocksPerGroup == 1 ? 2 : 4;
    using PitchProfile = std::array<float, 12>;
    std::vector<PitchProfile> normalizedHarmony(bars.size());
    std::vector<bool> voiced(bars.size());
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto& profile = bars[i].harmony;
        const float mass = std::accumulate(profile.begin(), profile.end(), 0.0f);
        voiced[i] = mass >= 2.0f && bars[i].overallRms >= 0.15f * maxOverall;
        if (voiced[i])
            for (size_t pitch = 0; pitch < profile.size(); ++pitch)
                normalizedHarmony[i][pitch] = profile[pitch] / mass;
    }
    const auto pitchDistance = [](const PitchProfile& a, const PitchProfile& b) {
        float distance = 0.0f;
        for (size_t pitch = 0; pitch < a.size(); ++pitch)
            distance += std::abs(a[pitch] - b[pitch]);
        return distance * 0.5f;
    };
    for (size_t i = context; i + context <= bars.size(); ++i) {
        if (!std::all_of(voiced.begin() + i - context, voiced.begin() + i + context,
                         [](bool value) { return value; }))
            continue;
        const auto distribution = [&](size_t start) {
            PitchProfile sum{};
            for (size_t bar = start; bar < start + context; ++bar)
                for (size_t pitch = 0; pitch < sum.size(); ++pitch)
                    sum[pitch] += normalizedHarmony[bar][pitch];
            return sum;
        };
        harmonicNovelty[i] = pitchDistance(distribution(i - context), distribution(i)) / context;

        // Order alone counts only when both patterns repeat. Compare all
        // rotations so a different starting chord is not a new progression.
        if (blocksPerGroup == 1 || i < 2 * context || i + 2 * context > bars.size()
            || !std::all_of(voiced.begin() + i - 2 * context, voiced.begin() + i + 2 * context,
                            [](bool value) { return value; }))
            continue;
        const auto sequenceDistance = [&](size_t left, size_t right, size_t rotation) {
            float distance = 0.0f;
            for (size_t bar = 0; bar < context; ++bar)
                distance += pitchDistance(normalizedHarmony[left + bar],
                    normalizedHarmony[right + (bar + rotation) % context]);
            return distance / context;
        };
        const float variation = std::max(sequenceDistance(i - 2 * context, i - context, 0),
                                         sequenceDistance(i, i + context, 0));
        if (variation > 0.22f)
            continue;
        float between = sequenceDistance(i - context, i, 0);
        for (size_t rotation = 1; rotation < context; ++rotation)
            between = std::min(between, sequenceDistance(i - context, i, rotation));
        harmonicNovelty[i] = std::max(harmonicNovelty[i], between - variation);
    }
    // A longer repeating progression can look like isolated chord changes
    // through the four-bar window. Compare two repeats on each side and
    // require the change to exceed the variation within both patterns.
    if (blocksPerGroup != 1) {
        for (const size_t period : {2, 8, 16, 32}) {
            if (bars.size() < 4*period) break;
            for (size_t i=2*period; i+2*period<=bars.size(); ++i) {
                const auto distance = [&](size_t a, size_t b, size_t shift) {
                    float sum = 0.f;
                    for (size_t j=0; j<period; ++j) {
                        const auto x = a+j, y = b+(j+shift)%period;
                        if (!voiced[x] || !voiced[y]) return 1.f;
                        sum += pitchDistance(normalizedHarmony[x], normalizedHarmony[y]);
                    }
                    return sum/period;
                };
                const auto drift = std::max(distance(i-2*period,i-period,0), distance(i,i+period,0));
                if (drift > .22f) continue;
                auto separation = distance(i-period,i,0);
                for (size_t shift=1; shift<period && separation-drift >= .35f; ++shift)
                    separation = std::min(separation, distance(i-period,i,shift));
                if (separation-drift >= .35f)
                    harmonicNovelty[i] = std::max(harmonicNovelty[i],separation-drift);
            }
        }
    }
    std::vector<bool> harmonicBoundary(bars.size(), false);
    for (size_t first = 2; first + 1 < bars.size();) {
        if (harmonicNovelty[first] < 0.35f) {
            ++first;
            continue;
        }
        size_t end = first + 1;
        while (end + 1 < bars.size() && harmonicNovelty[end] == harmonicNovelty[first])
            ++end;
        const auto from = harmonicNovelty.begin() + first - 2;
        const auto to = harmonicNovelty.begin() + std::min(bars.size(), end + 2);
        if (*std::max_element(from, to) <= harmonicNovelty[first])
            harmonicBoundary[first + (end - first - 1) / 2] = true;
        first = end;
    }
    const auto brightness = [](const PhraseBlock& bar) {
        return bar.highBand / std::max(1e-6f, bar.midBand + bar.highBand);
    };
    for (size_t i = 2; i + 1 < bars.size(); ++i) {
        const auto sustainedChange = [&](auto measure, float threshold) {
            const float a = measure(bars[i - 2]), b = measure(bars[i - 1]);
            const float c = measure(bars[i]), d = measure(bars[i + 1]);
            const float separation = std::max(std::min(c, d) - std::max(a, b),
                                              std::min(a, b) - std::max(c, d));
            const float variation = std::max(std::abs(a - b), std::abs(c - d));
            return separation > std::max(threshold, variation);
        };
        const bool audibleSpectrum = std::all_of(bars.begin() + i - 2, bars.begin() + i + 2,
            [maxOverall](const PhraseBlock& bar) {
                return bar.overallRms > 0.15f * maxOverall && bar.midBand + bar.highBand > 0.05f;
            });
        arrangementBoundary[i] = harmonicBoundary[i] || (audibleSpectrum && sustainedChange(brightness, 0.15f));
        transition[i] = arrangementBoundary[i]
            || sustainedChange([](const PhraseBlock& bar) { return bar.overallRms; }, 0.09f * maxOverall)
            || sustainedChange([](const PhraseBlock& bar) { return bar.lowBandRms; }, 0.09f * maxLow);
    }

    std::vector<PhraseBlock> blocks;
    size_t first = 0;
    double overall = 0.0, low = 0.0;
    for (size_t end = 1; end <= bars.size(); ++end) {
        const auto& bar = bars[end - 1];
        const double length = bar.endTime - bar.startTime;
        overall += bar.overallRms * length;
        low += bar.lowBandRms * length;
        if (end < bars.size() && !transition[end]) {
            if (end % blocksPerGroup != 0)
                continue;
            const auto from = end - blocksPerGroup / 2;
            const auto to = std::min(bars.size(), end + blocksPerGroup / 2 + 1);
            if (std::any_of(transition.begin() + from, transition.begin() + to,
                            [](bool detected) { return detected; }))
                continue;
        }
        PhraseBlock block;
        block.startTime = bars[first].startTime;
        block.endTime = bar.endTime;
        const double span = block.endTime - block.startTime;
        block.overallRms = static_cast<float>(overall / span);
        block.lowBandRms = static_cast<float>(low / span);
        block.arrangementBoundary = arrangementBoundary[first];
        block.contentBoundary = transition[first];
        blocks.push_back(block);
        first = end;
        overall = low = 0.0;
    }
    return blocks;
}

std::vector<TrackSegment> PhraseAnalyzer::classifyParts(
    std::vector<PhraseBlock>& blocks, double durationSec) const
{
    const auto parts = analysis::toSongParts(smoothAndMergeSegments(blocks, durationSec));
    std::vector<TrackSegment> result;
    auto block = blocks.cbegin();
    for (const auto& part : parts) {
        auto section = part;
        const auto useNeutralLabel = [](TrackSegment& segment) {
            segment.label = QStringLiteral("Section");
            segment.colorHex = QStringLiteral("#687786");
        };
        const auto first = result.size();
        for (; block != blocks.cend() && block->startTime < part.endTime; ++block) {
            if (block->arrangementBoundary && block->startTime > section.startTime
                && part.label != QStringLiteral("Silence")) {
                section.endTime = block->startTime;
                result.push_back(section);
                section.startTime = block->startTime;
            }
        }
        section.endTime = part.endTime;
        result.push_back(section);
        // An energy envelope alone cannot name every arrangement change inside it.
        if (result.size() > first + 1) {
            for (auto i = first; i < result.size(); ++i) {
                if ((i == first && part.label == QStringLiteral("Intro"))
                    || (i + 1 == result.size() && part.label == QStringLiteral("Outro")))
                    continue;
                useNeutralLabel(result[i]);
            }
        }
        for (auto i = first; i < result.size(); ++i) {
            auto& segment = result[i];
            if (segment.label != QStringLiteral("Silence")
                && segment.endTime - segment.startTime > brockdj::structure::kMaxBuildSec)
                useNeutralLabel(segment);
        }
    }
    return result;
}

void PhraseAnalyzer::extractFeatures(juce::AudioFormatReader& reader,
                                     std::vector<PhraseBlock>& blocks) const
{
    const double sampleRate = reader.sampleRate;
    const int channels = static_cast<int>(reader.numChannels);

    if (sampleRate <= 0.0 || channels <= 0)
        return;

    juce::IIRFilter lowPass;
    lowPass.setCoefficients(juce::IIRCoefficients::makeLowPass(sampleRate, kLowPassCutoffHz));

    for (auto& block : blocks) {
        const juce::int64 startSample = static_cast<juce::int64>(std::floor(block.startTime * sampleRate));
        const juce::int64 endSample = static_cast<juce::int64>(std::ceil(block.endTime * sampleRate));
        const juce::int64 sampleCount64 = std::max<juce::int64>(0, endSample - startSample);

        if (sampleCount64 <= 16 || startSample >= reader.lengthInSamples)
            continue;

        const int sampleCount = static_cast<int>(std::min<juce::int64>(sampleCount64, reader.lengthInSamples - startSample));
        juce::AudioBuffer<float> readBuf(channels, sampleCount);
        if (!brockdj::audio::readAnalysisBuffer(reader, readBuf, startSample, sampleCount))
            continue;

        std::vector<float> mono(static_cast<size_t>(sampleCount), 0.0f);
        const float invCh = 1.0f / static_cast<float>(channels);
        for (int s = 0; s < sampleCount; ++s) {
            float sum = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
                sum += readBuf.getSample(ch, s);
            mono[static_cast<size_t>(s)] = sum * invCh;
        }

        block.overallRms = computeRms(mono);

        lowPass.reset();
        for (int s = 0; s < sampleCount; ++s)
            mono[static_cast<size_t>(s)] = lowPass.processSingleSampleRaw(mono[static_cast<size_t>(s)]);

        block.lowBandRms = computeRms(mono);
    }
}

void PhraseAnalyzer::normalizeAndLabel(std::vector<PhraseBlock>& blocks) const
{
    if (blocks.empty())
        return;

    float maxLow = 0.0f;
    float maxOverall = 0.0f;
    for (const auto& block : blocks) {
        maxLow = std::max(maxLow, block.lowBandRms);
        maxOverall = std::max(maxOverall, block.overallRms);
    }

    maxLow = std::max(maxLow, 1e-6f);
    maxOverall = std::max(maxOverall, 1e-6f);

    for (auto& block : blocks) {
        block.lowBandNorm = std::clamp(block.lowBandRms / maxLow, 0.0f, 1.0f);
        block.overallNorm = std::clamp(block.overallRms / maxOverall, 0.0f, 1.0f);
        block.hasSignal = (block.overallNorm >= kSignalFloorNorm);
    }

    namespace st = brockdj::structure;
    std::vector<st::BlockEnergy> energies;
    energies.reserve(blocks.size());
    for (const auto& block : blocks)
        energies.push_back({block.overallNorm, block.lowBandNorm, block.hasSignal});
    const auto levels = st::assignLevels(energies);
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        switch (levels[i]) {
        case st::Level::Silence: blocks[i].label = QStringLiteral("SilenceOrOutro"); break;
        case st::Level::Low: blocks[i].label = QStringLiteral("LowEnergy"); break;
        case st::Level::Mid: blocks[i].label = QStringLiteral("MediumEnergy"); break;
        case st::Level::High: blocks[i].label = QStringLiteral("HighEnergy"); break;
        }
        blocks[i].colorHex = colorForLabel(blocks[i].label);
    }
}

std::vector<TrackSegment> PhraseAnalyzer::smoothAndMergeSegments(
    std::vector<PhraseBlock>& blocks, double durationSec) const
{
    // Rule 1: context-aware outlier filter on neutral energy states only.
    if (blocks.size() >= 3) {
        std::vector<QString> smoothedLabels;
        smoothedLabels.reserve(blocks.size());
        for (const auto& b : blocks)
            smoothedLabels.push_back(b.label);

        for (size_t i = 1; i + 1 < blocks.size(); ++i) {
            const auto contrast = [](const PhraseBlock& a, const PhraseBlock& b) {
                return std::max(std::abs(a.overallNorm - b.overallNorm),
                                std::abs(a.lowBandNorm - b.lowBandNorm));
            };
            if (blocks[i - 1].label == blocks[i + 1].label
                && blocks[i].label != blocks[i - 1].label
                && contrast(blocks[i], blocks[i - 1]) < 0.10f
                && contrast(blocks[i], blocks[i + 1]) < 0.10f)
                smoothedLabels[i] = blocks[i - 1].label;
        }

        for (size_t i = 0; i < blocks.size(); ++i) {
            blocks[i].label = smoothedLabels[i];
            blocks[i].colorHex = colorForLabel(blocks[i].label);
        }
    }

    struct MergedSeg {
        QString label;
        QString colorHex;
        float startTime = 0.0f;
        float endTime = 0.0f;
    };

    std::vector<MergedSeg> merged;
    if (!blocks.empty()) {
        MergedSeg cur;
        cur.label = blocks.front().label;
        cur.colorHex = blocks.front().colorHex;
        cur.startTime = blocks.front().startTime;
        cur.endTime = blocks.front().endTime;

        for (size_t i = 1; i < blocks.size(); ++i) {
            const auto& b = blocks[i];
            if (b.label == cur.label) {
                cur.endTime = b.endTime;
            } else {
                merged.push_back(cur);
                cur.label = b.label;
                cur.colorHex = b.colorHex;
                cur.startTime = b.startTime;
                cur.endTime = b.endTime;
            }
        }
        merged.push_back(cur);
    }

    std::vector<TrackSegment> segments;
    if (merged.empty())
        return segments;

    segments.reserve(merged.size());
    for (const auto& run : merged) {
        if (run.endTime <= run.startTime + 0.01f)
            continue;
        if (run.label == QStringLiteral("Unknown"))
            continue;
        const float confidence =
            (run.label == QStringLiteral("HighEnergy") || run.label == QStringLiteral("LowEnergy"))
                ? 0.78f
                : (run.label == QStringLiteral("MediumEnergy") ? 0.58f : 0.62f);
        segments.push_back({
            run.label,
            run.startTime,
            std::min(run.endTime, static_cast<float>(durationSec)),
            run.colorHex,
            confidence
        });
    }

    return segments;
}
