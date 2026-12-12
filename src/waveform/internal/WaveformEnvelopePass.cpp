#include "WaveformEnvelopePass.h"
#include "waveform/WaveformAnalyzer.h"
#include <QDebug>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <thread>
#include <vector>

namespace {

// Raw (un-normalized) band envelope state at the end of one waveform bin.
struct RawBin {
    float minimum = 0.0f;
    float maximum = 0.0f;
    float peak = 0.0f;
    float rms = 0.0f;
    float bass = 0.0f;
    float mid = 0.0f;
    float treble = 0.0f;
};

// Peak mipmap entry: signed min/max of the mono downmix over a sub-bin.
struct RawPeak { float minRaw = 0.0f; float maxRaw = 0.0f; };

// Two-pole Butterworth sections at 180 Hz and 3 kHz. The mid band
// cascades the low high-pass and upper low-pass; the high band uses the
// upper high-pass directly. These are measurements, not a resynthesis bank.
struct Biquad {
    float b0, b1, b2, a1, a2;

    static Biquad butterworth(double sampleRate, double cutoff, bool highPass)
    {
        const double omega = 2.0 * juce::MathConstants<double>::pi
            * std::min(cutoff / sampleRate, 0.45);
        const double cosine = std::cos(omega);
        const double inverse = 1.0 / (1.0 + std::sin(omega) / std::sqrt(2.0));
        const auto edge = static_cast<float>(
            (1.0 + (highPass ? cosine : -cosine)) * 0.5 * inverse);
        return {edge, (highPass ? -2.0f : 2.0f) * edge, edge,
                static_cast<float>(-2.0 * cosine * inverse),
                static_cast<float>(2.0 * inverse - 1.0)};
    }

    struct Delay {
        float first = 0.0f;
        float second = 0.0f;
    };

    float process(float input, Delay& delay) const noexcept
    {
        const float output = b0 * input + delay.first;
        delay.first = b1 * input - a1 * output + delay.second;
        delay.second = b2 * input - a2 * output;
        return output;
    }
};

struct BandCoefficients {
    Biquad bass, midHighPass, midLowPass, treble;

    static BandCoefficients forSampleRate(double rate)
    {
        return {Biquad::butterworth(rate, 180.0, false),
                Biquad::butterworth(rate, 180.0, true),
                Biquad::butterworth(rate, 3000.0, false),
                Biquad::butterworth(rate, 3000.0, true)};
    }
};

struct FiltState {
    struct Channel {
        Biquad::Delay bass, midHighPass, midLowPass, treble;
    };
    std::array<Channel, 8> channels{};
};

// Sequential block window over a decoder.
//
// The pass used to issue one AudioFormatReader::read() per waveform bin. At
// 1200 bins/s that is ~1200 decoder entries per second of audio — over half a
// million for a seven-minute track — each re-entering the reader's seek and
// reservoir bookkeeping to hand back roughly forty samples. One 64k-sample
// block now serves about 1600 bins.
class DecodeWindow final
{
public:
    static constexpr int kCapacitySamples = 1 << 16;

    DecodeWindow(juce::AudioFormatReader& reader, juce::int64 totalSamples,
                 int capacity = kCapacitySamples)
        : m_reader(reader)
        , m_totalSamples(totalSamples)
        , m_buffer(std::max(1, static_cast<int>(reader.numChannels)),
                   capacity)
    {
    }

    // Makes [start, start + length) resident and returns its offset inside the
    // window, or -1 when the range cannot be served.
    int acquire(juce::int64 start, int length)
    {
        if (start < 0 || length <= 0 || length > m_buffer.getNumSamples())
            return -1;
        if (start < m_start || start + length > m_start + m_length) {
            const int toRead = static_cast<int>(std::min<juce::int64>(
                m_buffer.getNumSamples(),
                std::max<juce::int64>(length, m_totalSamples - start)));
            // Both channels are decoded on purpose: the per-channel maximum
            // taken below is only meaningful when the channels differ. Reading
            // with useReaderRightChan = false makes JUCE duplicate the left
            // channel, which hid right-panned material from the waveform and
            // made the filter bank run twice over identical samples.
            if (!m_reader.read(&m_buffer, 0, toRead, start, true, true))
                return -1;
            m_start = start;
            m_length = toRead;
        }
        return static_cast<int>(start - m_start);
    }

    const float* channel(int index) const
    { return m_buffer.getReadPointer(index); }

private:
    juce::AudioFormatReader& m_reader;
    juce::int64 m_totalSamples = 0;
    juce::AudioBuffer<float> m_buffer;
    juce::int64 m_start = 0;
    int m_length = 0;
};

// Advances the filter bank across one bin and returns its envelope state.
// `peaks`, when non-null, receives `peakRatio` signed min/max sub-bins for the
// peak mipmap. Returns false when the bin's samples could not be decoded.
bool processBin(const BandCoefficients& c,
                FiltState& filt,
                DecodeWindow& window,
                int numCh,
                juce::int64 binStart,
                int numSamples,
                RawBin& out,
                RawPeak* peaks,
                int peakRatio,
                int warmupSamples = 0)
{
    const int offset = window.acquire(binStart, numSamples);
    if (offset < 0)
        return false;

    std::array<const float*, 8> channels{};
    const int channelCount = std::min<int>(numCh, static_cast<int>(channels.size()));
    for (int ch = 0; ch < channelCount; ++ch)
        channels[static_cast<std::size_t>(ch)] = window.channel(ch) + offset;

    if (peaks != nullptr) {
        for (int pb = 0; pb < peakRatio; ++pb)
            peaks[pb] = RawPeak{};
    }
    std::array<bool, 8> peakSeen{};

    double overallSquares = 0.0;
    double bassSquares = 0.0;
    double midSquares = 0.0;
    double trebleSquares = 0.0;
    bool sampleSeen = false;
    float minimum = 0.0f;
    float maximum = 0.0f;

    for (int s = 0; s < numSamples; ++s) {
        float bestBass = 0.0f, bestMid = 0.0f, bestTreble = 0.0f;
        float signedPeak = 0.0f;
        float overall = 0.0f;

        for (int ch = 0; ch < channelCount; ++ch) {
            const auto ci = static_cast<std::size_t>(ch);
            const float in = channels[ci][s];
            if (std::abs(in) > std::abs(signedPeak))
                signedPeak = in;
            overall = std::max(overall, std::abs(in));

            auto& channel = filt.channels[ci];
            const float low = c.bass.process(in, channel.bass);
            const float aboveBass = c.midHighPass.process(in, channel.midHighPass);
            const float mid = c.midLowPass.process(aboveBass, channel.midLowPass);
            const float high = c.treble.process(in, channel.treble);
            bestBass = std::max(bestBass, std::abs(low));
            bestMid = std::max(bestMid, std::abs(mid));
            bestTreble = std::max(bestTreble, std::abs(high));
        }

        if (s < warmupSamples)
            continue;
        const float mono = signedPeak;
        if (!sampleSeen) {
            minimum = maximum = mono;
            sampleSeen = true;
        } else {
            minimum = std::min(minimum, mono);
            maximum = std::max(maximum, mono);
        }
        overallSquares += static_cast<double>(overall) * overall;
        bassSquares += static_cast<double>(bestBass) * bestBass;
        midSquares += static_cast<double>(bestMid) * bestMid;
        trebleSquares += static_cast<double>(bestTreble) * bestTreble;

        if (peaks != nullptr && peakRatio > 0) {
            const auto pb = static_cast<std::size_t>(std::min(
                peakRatio - 1, (s * peakRatio) / std::max(1, numSamples)));
            if (!peakSeen[pb]) {
                peaks[pb].minRaw = mono;
                peaks[pb].maxRaw = mono;
                peakSeen[pb] = true;
            } else {
                if (mono < peaks[pb].minRaw) peaks[pb].minRaw = mono;
                if (mono > peaks[pb].maxRaw) peaks[pb].maxRaw = mono;
            }
        }

    }

    const float inverseCount = 1.0f / static_cast<float>(std::max(1, numSamples - warmupSamples));
    out.minimum = minimum;
    out.maximum = maximum;
    out.peak = std::max(-minimum, maximum);
    out.rms = std::sqrt(static_cast<float>(overallSquares) * inverseCount);
    out.bass = std::sqrt(static_cast<float>(bassSquares) * inverseCount);
    out.mid = std::sqrt(static_cast<float>(midSquares) * inverseCount);
    out.treble = std::sqrt(static_cast<float>(trebleSquares) * inverseCount);
    return true;
}

} // namespace

QVector<TrackData::RgbWaveformFrame> waveform_internal::buildInstantOverview(
    juce::AudioFormatReader* reader, int maxBins)
{
    QVector<TrackData::RgbWaveformFrame> out;
    if (!reader || reader->lengthInSamples <= 0 || !(reader->sampleRate > 0.0) || maxBins <= 0)
        return out;

    const juce::int64 totalSamples = reader->lengthInSamples;
    const int numCh = static_cast<int>(std::max<unsigned int>(reader->numChannels, 1u));
    maxBins = std::clamp(maxBins, 64, TrackData::kProgressiveBins);
    out.resize(maxBins);

    // One bounded decoder window per bin. Warm up on preceding PCM and
    // measure only inside the represented interval. Stereo is never summed.
    const juce::ScopedNoDenormals noDenormals;
    const auto coefficients = BandCoefficients::forSampleRate(reader->sampleRate);
    const int warmup = std::max(1, static_cast<int>(reader->sampleRate * 0.007));
    const int measurement = std::max(1, static_cast<int>(reader->sampleRate * 0.006));
    const bool contiguous = totalSamples >= maxBins && totalSamples <= juce::int64(measurement) * maxBins;
    DecodeWindow window(*reader, totalSamples,
                        contiguous ? DecodeWindow::kCapacitySamples : warmup + measurement);
    FiltState state;
    for (int bin = 0; bin < maxBins; ++bin) {
        const auto begin = bin * totalSamples / maxBins;
        const auto end = (bin + 1) * totalSamples / maxBins;
        const auto length = static_cast<int>(std::min<juce::int64>(
            measurement, std::max<juce::int64>(1, end - begin)));
        const auto first = begin + std::max<juce::int64>(0, (end - begin - length) / 2);
        const auto prefix = contiguous ? 0 : static_cast<int>(std::min<juce::int64>(first, warmup));
        if (!contiguous)
            state = {};
        RawBin raw;
        if (!processBin(coefficients, state, window, numCh, first - prefix,
                        length + prefix, raw, nullptr, 0, prefix))
            continue;
        auto& frame = out[bin];
        frame.peak = std::clamp(raw.peak, 0.0f, 1.0f);
        frame.rms = std::clamp(raw.rms, 0.0f, 1.0f);
        frame.bass = std::clamp(raw.bass, 0.0f, 1.0f);
        frame.mid = std::clamp(raw.mid, 0.0f, 1.0f);
        frame.treble = std::clamp(raw.treble, 0.0f, 1.0f);
    }

    return out;
}


namespace waveform_internal {

bool runEnvelopePass(const EnvelopePassInput& input)
{
    auto* m_trackData = input.trackData;
    auto& reader = input.reader;
    auto& thread = input.thread;
    const int m_pointsPerSecond = input.pointsPerSecond;
    const juce::int64 totalSamples = input.totalSamples;
    const double sampleRate = input.sampleRate;
    const int numPoints = input.numPoints;

    auto threadShouldExit = [&]() { return thread.threadShouldExit(); };
    const auto cooperateWithRealtime = [&]() {
        // Analysis owns a separate decoder, but can still compete for CPU and
        // storage bandwidth exactly when a cold scratch window needs both.
        // During scratch or measured audio pressure, analysis is disposable.
        // A short sleep gives the callback, cache decoder and render thread real
        // scheduling headroom instead of immediately competing again after yield.
        while (!threadShouldExit() && input.backgroundWorkPaused
               && input.backgroundWorkPaused()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        if (!threadShouldExit() && input.realtimeInteractionActive
            && input.realtimeInteractionActive())
            juce::Thread::yield();
    };

    m_trackData->reportAnalysisProgress(0.02, true);

    // -------------------------------------------------------------------------
    const juce::ScopedNoDenormals noDenormals;
    const int numCh = static_cast<int>(reader.numChannels);
    const BandCoefficients coefficients =
        BandCoefficients::forSampleRate(sampleRate);

    // Peak mipmap: signed min/max per high-res bin (4× analysis rate).
    // Allows the renderer to show actual audio oscillations at high zoom.
    const int requestedPeakRatio = TrackData::PEAK_POINTS_PER_SECOND / m_pointsPerSecond;
    constexpr double kHighResolutionPeakMaxDurationSec = 10.0 * 60.0;
    const double trackDurationSec = static_cast<double>(totalSamples) / sampleRate;
    const int peakRatio = trackDurationSec <= kHighResolutionPeakMaxDurationSec
        ? std::clamp(requestedPeakRatio, 1, 8) : 0;
    const int numPeakPoints = numPoints * peakRatio;
    std::vector<RawPeak> rawPeakBuf;

    float globalMaxPeak   = 0.001f;

    const int spectralRatio = std::max(
        1, static_cast<int>(std::lround(
            static_cast<double>(m_pointsPerSecond)
            / TrackData::SPECTRAL_POINTS_PER_SECOND)));
    const int totalSpectralBins = (numPoints + spectralRatio - 1)
        / spectralRatio;
    m_trackData->initializeWaveformOverview(totalSpectralBins);

    // Progressive publication uses exactly the immutable store chunk size.
    // Smaller 128-bin messages used to expose a Loading source chunk eight
    // times before it became renderable, delaying first detail even though
    // analysis had already reached the playhead.
    constexpr int kChunk = static_cast<int>(WaveformLineStore::kChunkSize);
    const auto seekHintBin = [&input, m_pointsPerSecond, numPoints]() {
        const double hint = input.currentSeekHintSec
            ? input.currentSeekHintSec() : input.seekHintSec;
        return std::clamp(static_cast<int>(std::max(0.0, hint) * m_pointsPerSecond),
                          0, numPoints - 1);
    };
    const auto publishChunk = [&input, spectralRatio, totalSpectralBins](
                                       int firstBin,
                                       const QVector<TrackData::WaveformBin>& waveform,
                                       const QVector<TrackData::SpectralWaveformPoint>& spectral,
                                       WaveformNormalizationState state
                                           = WaveformNormalizationState::Final) {
        if (!input.retainLegacyWaveform && !waveform.isEmpty() && !spectral.isEmpty())
            input.trackData->writePreparedWaveformRange(firstBin, waveform, spectral);
        input.trackData->writeWaveformOverviewRange(
            firstBin / spectralRatio, spectral);
        if (input.publishChunk && (!waveform.isEmpty() || !spectral.isEmpty()))
            input.publishChunk(firstBin, input.numPoints, waveform,
                firstBin / spectralRatio, totalSpectralBins, spectral, state);
    };

    // Match the instant preview's full-scale amplitudes. Track-relative RMS
    // normalization and power expansion used to inflate quiet detail and clip
    // the strongest bands when the preview was replaced by analyzed data.
    auto shapeBin = [](float norm) -> float {
        return std::clamp(norm, 0.0f, 1.0f);
    };

    // Single conversion from raw band envelopes to a display frame. The
    // priority prologue and the full pass must agree exactly, otherwise a
    // region changes brightness when the pass overwrites a priority chunk.
    const auto makeGeometry = [&](const RawBin& raw) {
        TrackData::WaveformBin geometry;
        geometry.minimum = std::clamp(raw.minimum, -1.0f, 0.0f);
        geometry.maximum = std::clamp(raw.maximum, 0.0f, 1.0f);
        geometry.peak = shapeBin(raw.peak);
        geometry.rms = shapeBin(raw.rms);
        return geometry;
    };
    const auto makeSpectral = [&](const RawBin& raw) {
        TrackData::SpectralWaveformPoint spectral;
        spectral.peak = shapeBin(raw.peak);
        spectral.rms = shapeBin(raw.rms);
        spectral.bass = shapeBin(raw.bass);
        spectral.mid = shapeBin(raw.mid);
        spectral.treble = shapeBin(raw.treble);
        return spectral;
    };
    const auto downsampleSpectral = [spectralRatio](
        const QVector<TrackData::SpectralWaveformPoint>& source) {
        QVector<TrackData::SpectralWaveformPoint> result;
        result.reserve((source.size() + spectralRatio - 1) / spectralRatio);
        for (int begin = 0; begin < source.size(); begin += spectralRatio) {
            const int end = std::min(
                static_cast<int>(source.size()), begin + spectralRatio);
            TrackData::SpectralWaveformPoint point;
            double rmsSquares = 0.0;
            double bassSquares = 0.0;
            double midSquares = 0.0;
            double trebleSquares = 0.0;
            for (int index = begin; index < end; ++index) {
                const auto& value = source[index];
                point.peak = std::max(point.peak, value.peak);
                rmsSquares += value.rms * value.rms;
                bassSquares += value.bass * value.bass;
                midSquares += value.mid * value.mid;
                trebleSquares += value.treble * value.treble;
            }
            const float inverse = 1.0f / static_cast<float>(end - begin);
            point.rms = std::sqrt(static_cast<float>(rmsSquares) * inverse);
            point.bass = std::sqrt(static_cast<float>(bassSquares) * inverse);
            point.mid = std::sqrt(static_cast<float>(midSquares) * inverse);
            point.treble = std::sqrt(static_cast<float>(trebleSquares) * inverse);
            result.push_back(point);
        }
        return result;
    };

    // Sample range covered by one waveform bin. Exact integer-ratio
    // partitioning avoids cumulative timeline drift on long tracks.
    const auto binSampleRange = [&](int bin, juce::int64& start, int& length) {
        start = (static_cast<juce::int64>(bin) * totalSamples) / numPoints;
        juce::int64 end =
            (static_cast<juce::int64>(bin + 1) * totalSamples) / numPoints;
        if (end <= start)
            end = std::min(totalSamples, start + 1);
        length = static_cast<int>(std::max<juce::int64>(1, end - start));
    };

    // ─── Interactive chunks: playhead first, then deterministic expansion ──
    const int warmupBins = std::max(24, m_pointsPerSecond / 20); // 50 ms
    const auto demandSnapshot = [&input]() {
        return input.currentDemand
            ? input.currentDemand() : waveform::WaveformDemand{};
    };
    const int sourceChunkCount = (numPoints + kChunk - 1) / kChunk;
    std::vector<bool> priorityAnalyzed(
        static_cast<std::size_t>(sourceChunkCount), false);

    // The priority prologue finishes before the sequential pass starts and
    // uses a separate window so neither pass disturbs the other's filter state.
    DecodeWindow priorityWindow(reader, totalSamples);
    const auto processPriorityBin = [&](int bin, FiltState& filter,
                                        RawBin& raw) {
        juce::int64 binStart = 0;
        int length = 0;
        binSampleRange(bin, binStart, length);
        return processBin(coefficients, filter, priorityWindow, numCh,
                          binStart, length, raw, nullptr, 0);
    };

    const auto analyzePriorityChunk = [&](int chunkIndex) {
        if (chunkIndex < 0 || chunkIndex >= sourceChunkCount
            || priorityAnalyzed[static_cast<std::size_t>(chunkIndex)]
            || threadShouldExit()) {
            return;
        }
        const int begin = chunkIndex * kChunk;
        const int end = std::min(numPoints, begin + kChunk);
        FiltState filter;

        RawBin raw;
        for (int bin = std::max(0, begin - warmupBins);
             bin < begin && !threadShouldExit(); ++bin) {
            if ((bin & 0x1F) == 0)
                cooperateWithRealtime();
            if (!processPriorityBin(bin, filter, raw))
                return;
        }

        QVector<TrackData::WaveformBin> geometry;
        QVector<TrackData::SpectralWaveformPoint> fullRateSpectral;
        geometry.reserve(end - begin);
        fullRateSpectral.reserve(end - begin);
        for (int bin = begin; bin < end && !threadShouldExit(); ++bin) {
            if ((bin & 0x1F) == 0)
                cooperateWithRealtime();
            if (!processPriorityBin(bin, filter, raw))
                return;
            geometry.push_back(makeGeometry(raw));
            fullRateSpectral.push_back(makeSpectral(raw));
        }
        if (geometry.size() != end - begin)
            return;
        const auto spectral = downsampleSpectral(fullRateSpectral);
        if (input.retainLegacyWaveform) {
            m_trackData->writeWaveformRange(begin, geometry);
            m_trackData->writeSpectralWaveformRange(begin / spectralRatio, spectral);
        }
        publishChunk(begin, geometry, spectral);
        priorityAnalyzed[static_cast<std::size_t>(chunkIndex)] = true;
    };

    const auto analyzeDemand = [&](int centreBin,
                                   const waveform::WaveformDemand& demand) {
        const int current = std::clamp(centreBin / kChunk,
                                       0, sourceChunkCount - 1);
        analyzePriorityChunk(current);
        constexpr int kPreferredLookaheadChunks = 3;
        constexpr int kOppositeGuardChunks = 2;
        const bool scratching = demand.scratching
            || (input.realtimeInteractionActive
                && input.realtimeInteractionActive());
        if (scratching) {
            for (int distance = 1; distance <= kPreferredLookaheadChunks;
                 ++distance) {
                analyzePriorityChunk(current - distance);
                analyzePriorityChunk(current + distance);
            }
            return;
        }
        const int direction = demand.reverse ? -1 : 1;
        for (int distance = 1; distance <= kPreferredLookaheadChunks;
             ++distance) {
            analyzePriorityChunk(current + direction * distance);
        }
        for (int distance = 1; distance <= kOppositeGuardChunks; ++distance)
            analyzePriorityChunk(current - direction * distance);
    };

    // Publish the playhead window first. Short tracks keep the legacy vectors
    // for backward-compatible cache payloads. Long tracks build only canonical
    // immutable chunks and never allocate duration-sized legacy RGB arrays.
    // The legacy vectors are sized before the prologue runs: priority chunks
    // used to be dropped because the target vector was still empty.
    if (numPeakPoints > 0)
        rawPeakBuf.resize(static_cast<size_t>(numPeakPoints));
    if (input.retainLegacyWaveform) {
        m_trackData->preallocateSpectralWaveform(totalSpectralBins);
        m_trackData->preallocateWaveform(numPoints);
    }

    const int hintBin = seekHintBin();
    analyzeDemand(hintBin, demandSnapshot());
    if (threadShouldExit())
        return false;
    if (input.acquireBackgroundSlot && !input.acquireBackgroundSlot())
        return false;
    // ─────────────────────────────────────────────────────────────────────

    // ─── Sequential full-track pass ───────────────────────────────────────
    // Start from zero and carry filter state across every chunk. The prologue
    // above has its own warm-up/state and does not seed this full-track pass.
    // Chunk publication stays aligned with the immutable store.
    m_trackData->initializeWaveformOverview(totalSpectralBins);
    try {
        FiltState filter;

        DecodeWindow window(reader, totalSamples);
        RawBin raw;
        std::array<RawPeak, 8> peaks{};
        juce::int64 binStart = 0;
        int length = 0;

        QVector<TrackData::WaveformBin> binBatch;
        QVector<TrackData::SpectralWaveformPoint> fullRateSpectralBatch;
        binBatch.reserve(kChunk);
        fullRateSpectralBatch.reserve(kChunk);
        int batchStart = 0;
        int completedBins = 0;

        const auto flush = [&]() {
            if (binBatch.isEmpty())
                return;
            const auto spectralBatch = downsampleSpectral(fullRateSpectralBatch);
            if (input.retainLegacyWaveform) {
                m_trackData->writeWaveformRange(batchStart, binBatch);
                m_trackData->writeSpectralWaveformRange(
                    batchStart / spectralRatio, spectralBatch);
            }
            publishChunk(batchStart, binBatch, spectralBatch);
            m_trackData->reportAnalysisProgress(
                (static_cast<double>(completedBins)
                 / static_cast<double>(numPoints)) * 0.50, true);
            binBatch.clear();
            fullRateSpectralBatch.clear();
        };

        for (int bin = 0; bin < numPoints; ++bin) {
            if (threadShouldExit())
                return false;

            if ((bin & 0x1F) == 0)
                cooperateWithRealtime();

            // Yield occasionally without sleeping — keeps UI/audio responsive
            // without throttling analysis to "grandma speed".
            if ((bin & 0xFFF) == 0)
                juce::Thread::yield();

            binSampleRange(bin, binStart, length);
            if (!processBin(coefficients, filter, window, numCh, binStart,
                            length, raw,
                            peakRatio > 0 ? peaks.data() : nullptr,
                            peakRatio)) {
                return false;
            }

            if (peakRatio > 0) {
                const int peakBinBase = bin * peakRatio;
                for (int pb = 0; pb < peakRatio; ++pb) {
                    const auto& peak = peaks[static_cast<std::size_t>(pb)];
                    rawPeakBuf[static_cast<std::size_t>(peakBinBase + pb)] = peak;
                }
            }
            globalMaxPeak = std::max(
                globalMaxPeak,
                std::max({raw.bass, raw.mid, raw.treble}));

            if (binBatch.isEmpty())
                batchStart = bin;
            binBatch.append(makeGeometry(raw));
            fullRateSpectralBatch.append(makeSpectral(raw));
            ++completedBins;

            if (binBatch.size() >= kChunk)
                flush();
        }
        flush();
    } catch (const std::exception& e) {
        qWarning() << "[WaveformAnalyzer] Envelope pass failed:" << e.what();
        return false;
    }

    if (threadShouldExit()) return false;

    m_trackData->reportAnalysisProgress(0.52, true);

    if (!threadShouldExit()) {
        m_trackData->setGlobalMaxPeak(globalMaxPeak);
        if (!rawPeakBuf.empty()) {
            m_trackData->reportAnalysisProgress(0.58, true);
            constexpr float normScale = 127.0f;
            QVector<TrackData::PeakFrame> peakMip(static_cast<int>(rawPeakBuf.size()));
            const int peakTotal = static_cast<int>(rawPeakBuf.size());
            for (int i = 0; i < peakTotal; ++i) {
                if ((i & 0x1FFFF) == 0 && peakTotal > 0)
                    m_trackData->reportAnalysisProgress(
                        0.58 + (static_cast<double>(i) / static_cast<double>(peakTotal)) * 0.02, true);
                const auto& raw = rawPeakBuf[static_cast<size_t>(i)];
                peakMip[i].minSample = static_cast<qint8>(
                    std::clamp(static_cast<int>(raw.minRaw * normScale), -127, 127));
                peakMip[i].maxSample = static_cast<qint8>(
                    std::clamp(static_cast<int>(raw.maxRaw * normScale), -127, 127));
            }
            m_trackData->setPeakMipData(std::move(peakMip));
        }
    }

    m_trackData->reportAnalysisProgress(0.60, true);


    return !thread.threadShouldExit();
}

} // namespace waveform_internal

QVector<TrackData::RgbWaveformFrame> WaveformAnalyzer::buildInstantOverview(
    juce::AudioFormatReader* reader, int maxBins)
{
    return waveform_internal::buildInstantOverview(reader, maxBins);
}
