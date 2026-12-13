#include "analysis/internal/AnalysisWorkingData.h"
#include "waveform/WaveformAnalyzer.h"
#include "waveform/internal/WaveformEnvelopePass.h"

#include <QCoreApplication>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kPointsPerSecond = 1200;
constexpr int kSeconds = 2;

class TestThread final : public juce::Thread
{
public:
    TestThread() : juce::Thread("neutral-waveform-test") {}
    void run() override {}
};

class TestReader final : public juce::AudioFormatReader
{
public:
    explicit TestReader(std::unique_ptr<juce::AudioFormatReader> source)
        : juce::AudioFormatReader(nullptr, "test"), m_source(std::move(source))
    {
        sampleRate = m_source->sampleRate;
        lengthInSamples = m_source->lengthInSamples;
        numChannels = m_source->numChannels;
        bitsPerSample = m_source->bitsPerSample;
        usesFloatingPointData = m_source->usesFloatingPointData;
    }

    bool readSamples(int* const* channels, int count, int offset,
                     juce::int64 start, int samples) override
    {
        if (failReads)
            return false;
        std::vector<int*> destinations(static_cast<std::size_t>(count));
        for (int ch = 0; ch < count; ++ch)
            destinations[static_cast<std::size_t>(ch)] =
                channels[ch] ? channels[ch] + offset : nullptr;
        return m_source->read(destinations.data(), count, start, samples, false);
    }

    bool failReads = false;

private:
    std::unique_ptr<juce::AudioFormatReader> m_source;
};

enum class StopAt { None, Before, Priority, Gate, FullTrack, Paused, ReadFailure };

struct Analysis {
    QVector<TrackData::RgbWaveformFrame> instant;
    QVector<TrackData::WaveformBin> geometry;
    QVector<TrackData::SpectralWaveformPoint> spectral;
    QVector<TrackData::SpectralWaveformPoint> overview;
    QVector<TrackData::WaveformBin> progressiveGeometry;
    QVector<TrackData::SpectralWaveformPoint> progressiveSpectral;
    QVector<TrackData::PeakFrame> peaks;
    QVector<int> priorityChunks;
    QVector<int> sequentialChunks;
    float globalMaxPeak = 0.0f;
    bool completed = false;
    bool acquiredSlot = false;
    bool validChunks = true;
};

bool require(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool writeFixture(const QString& path,
                  const std::function<float(int, double)>& sample,
                  float rightPolarity = 1.0f,
                  double sampleRate = kSampleRate,
                  const std::function<float(int, double)>& rightSample = {})
{
    juce::WavAudioFormat format;
    auto stream = std::make_unique<juce::FileOutputStream>(
        juce::File(path.toStdString()));
    if (!stream->openedOk())
        return false;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        format.createWriterFor(stream.release(), sampleRate, 2, 24, {}, 0));
    if (!writer)
        return false;

    constexpr int blockSize = 1024;
    juce::AudioBuffer<float> block(2, blockSize);
    const int totalSamples = static_cast<int>(sampleRate) * kSeconds;
    for (int first = 0; first < totalSamples; first += blockSize) {
        const int count = std::min(blockSize, totalSamples - first);
        for (int local = 0; local < count; ++local) {
            const int index = first + local;
            const float value = sample(
                index, static_cast<double>(index) / sampleRate);
            block.setSample(0, local, value);
            block.setSample(1, local, rightSample ? rightSample(index, index / sampleRate) : value * rightPolarity);
        }
        if (!writer->writeFromAudioSampleBuffer(block, 0, count))
            return false;
    }
    return true;
}

Analysis analyze(const QString& path, double seekHint = 0.0,
                 StopAt stopAt = StopAt::None,
                 waveform::WaveformDemand demand = {})
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(
        format.createReaderFor(
            new juce::FileInputStream(juce::File(path.toStdString())), true));
    if (!reader)
        return {};
    auto controlledReader = std::make_unique<TestReader>(std::move(reader));
    reader = std::move(controlledReader);
    auto& testReader = static_cast<TestReader&>(*reader);

    analysis::AnalysisWorkingData working;
    auto instant = WaveformAnalyzer::buildInstantOverview(reader.get(), TrackData::kOverviewBins);
    working.setOverviewWaveformData(QVector<TrackData::RgbWaveformFrame>(instant));
    const int totalPoints = static_cast<int>(
        (reader->lengthInSamples / reader->sampleRate) * kPointsPerSecond);
    working.setTotalExpected(totalPoints);
    working.reserve(totalPoints);
    const int totalSpectralPoints = kSeconds
        * TrackData::SPECTRAL_POINTS_PER_SECOND;
    QVector<TrackData::WaveformBin> progressiveGeometry(totalPoints);
    QVector<TrackData::SpectralWaveformPoint> progressiveSpectral(
        totalSpectralPoints);
    TestThread thread;
    Analysis result;
    result.instant = std::move(instant);
    if (stopAt == StopAt::Before)
        thread.signalThreadShouldExit();
    const waveform_internal::EnvelopePassInput input{
        *reader,
        &working,
        thread,
        kPointsPerSecond,
        0.0,
        [seekHint] { return seekHint; },
        [demand] { return demand; },
        [demand] { return demand.scratching; },
        [&] {
            if (result.acquiredSlot && stopAt == StopAt::Paused) {
                thread.signalThreadShouldExit();
                return true;
            }
            return false;
        },
        [&] {
            if (stopAt == StopAt::Gate)
                return false;
            result.acquiredSlot = true;
            testReader.failReads = stopAt == StopAt::ReadFailure;
            return true;
        },
        reader->lengthInSamples,
        reader->sampleRate,
        totalPoints,
        true,
        [&](int firstGeometry, int geometryTotal, QVector<TrackData::WaveformBin> geometry,
            int firstSpectral, int spectralTotal,
            QVector<TrackData::SpectralWaveformPoint> spectral,
            WaveformNormalizationState normalization) {
            constexpr int chunkSize = static_cast<int>(WaveformLineStore::kChunkSize);
            constexpr int spectralRatio = kPointsPerSecond
                / TrackData::SPECTRAL_POINTS_PER_SECOND;
            result.validChunks &= geometryTotal == totalPoints
                && spectralTotal == totalSpectralPoints
                && firstGeometry % chunkSize == 0
                && geometry.size() == std::min(chunkSize, totalPoints - firstGeometry)
                && firstSpectral == firstGeometry / spectralRatio
                && spectral.size() == (geometry.size() + spectralRatio - 1) / spectralRatio
                && normalization == WaveformNormalizationState::Final;
            (result.acquiredSlot ? result.sequentialChunks : result.priorityChunks)
                .push_back(firstGeometry);
            std::copy(geometry.cbegin(), geometry.cend(),
                      progressiveGeometry.begin() + firstGeometry);
            std::copy(spectral.cbegin(), spectral.cend(),
                      progressiveSpectral.begin() + firstSpectral);
            if ((!result.acquiredSlot && stopAt == StopAt::Priority)
                || (result.acquiredSlot && stopAt == StopAt::FullTrack))
                thread.signalThreadShouldExit();
        }
    };
    result.completed = waveform_internal::runEnvelopePass(input);
    result.geometry = working.getWaveformData();
    result.spectral = working.getSpectralWaveformData();
    result.overview = working.getOverviewWaveformData();
    result.progressiveGeometry = std::move(progressiveGeometry);
    result.progressiveSpectral = std::move(progressiveSpectral);
    result.peaks = working.getPeakMipData();
    result.globalMaxPeak = working.getGlobalMaxPeak();
    return result;
}

TrackData::SpectralWaveformPoint meanSpectrum(
    const QVector<TrackData::SpectralWaveformPoint>& points)
{
    TrackData::SpectralWaveformPoint result;
    if (points.isEmpty())
        return result;
    for (const auto& point : points) {
        result.peak += point.peak;
        result.rms += point.rms;
        result.bass += point.bass;
        result.mid += point.mid;
        result.treble += point.treble;
    }
    const float inverse = 1.0f / static_cast<float>(points.size());
    result.peak *= inverse;
    result.rms *= inverse;
    result.bass *= inverse;
    result.mid *= inverse;
    result.treble *= inverse;
    return result;
}

bool finite(const Analysis& analysis)
{
    for (const auto& point : analysis.geometry) {
        if (!std::isfinite(point.minimum) || !std::isfinite(point.maximum)
            || !std::isfinite(point.peak) || !std::isfinite(point.rms))
            return false;
    }
    for (const auto& point : analysis.spectral) {
        if (!std::isfinite(point.peak) || !std::isfinite(point.rms)
            || !std::isfinite(point.bass) || !std::isfinite(point.mid)
            || !std::isfinite(point.treble))
            return false;
    }
    return true;
}

bool constantNumerics(const QString& path, const Analysis& analysis)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(
        new juce::FileInputStream(juce::File(path.toStdString())), true));
    juce::AudioBuffer<float> sample(2, 1);
    if (!reader || !reader->read(&sample, 0, 1, 0, true, true))
        return false;
    const float value = sample.getSample(0, 0);
    const auto close = [](float actual, float expected) {
        return std::abs(actual - expected) < 1.0e-6f;
    };
    for (const auto& geometry : analysis.geometry) {
        if (!close(geometry.minimum, value) || !close(geometry.maximum, value)
            || !close(geometry.peak, value) || !close(geometry.rms, value))
            return false;
    }
    const auto& steady = analysis.spectral.constLast();
    if (!close(steady.peak, value) || !close(steady.rms, value)
        || std::abs(steady.bass - value) > 2.0e-5f
        || steady.mid > 2.0e-5f || steady.treble > 2.0e-5f) {
        std::cerr << "DC value " << value << ", bands " << steady.bass << ' ' << steady.mid
                  << ' ' << steady.treble << ", peak/RMS " << steady.peak << ' ' << steady.rms << '\n';
        return false;
    }
    const auto expectedPeak = static_cast<qint8>(value * 127.0f);
    return analysis.globalMaxPeak >= value * 0.99f && analysis.globalMaxPeak < value * 1.2f
        && analysis.peaks.size() == kSeconds * TrackData::PEAK_POINTS_PER_SECOND
        && std::all_of(analysis.peaks.cbegin(), analysis.peaks.cend(),
            [expectedPeak](const auto& peak) {
                return peak.minSample == expectedPeak && peak.maxSample == expectedPeak;
            });
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir(QStringLiteral("./neutral-waveform-analysis-XXXXXX"));
    if (!require(dir.isValid(), "temporary fixture directory unavailable"))
        return 1;

    const auto sine = [](double frequency, float amplitude) {
        return [frequency, amplitude](int, double time) {
            return amplitude * static_cast<float>(
                std::sin(2.0 * juce::MathConstants<double>::pi
                         * frequency * time));
        };
    };

    const QString silencePath = dir.filePath("silence.wav");
    const QString bassPath = dir.filePath("bass.wav");
    const QString quietBassPath = dir.filePath("quiet-bass.wav");
    const QString midPath = dir.filePath("mid.wav");
    const QString highPath = dir.filePath("high.wav");
    const QString sweepPath = dir.filePath("sweep.wav");
    const QString dynamicsPath = dir.filePath("dynamics.wav");
    const QString transientPath = dir.filePath("transient.wav");
    const QString weakHighPath = dir.filePath("weak-high.wav");
    const QString antiphasePath = dir.filePath("antiphase.wav");
    const QString constantPath = dir.filePath("constant.wav");

    bool ok = true;
    ok &= writeFixture(silencePath, [](int, double) { return 0.0f; });
    ok &= writeFixture(bassPath, sine(80.0, 0.65f));
    ok &= writeFixture(quietBassPath, sine(80.0, 0.065f));
    ok &= writeFixture(midPath, sine(1000.0, 0.65f));
    ok &= writeFixture(highPath, sine(9000.0, 0.65f));
    ok &= writeFixture(sweepPath, [](int, double time) {
        const double frequency = 50.0 + 9950.0 * (time / kSeconds);
        return 0.6f * static_cast<float>(std::sin(
            2.0 * juce::MathConstants<double>::pi * frequency * time));
    });
    ok &= writeFixture(dynamicsPath, [](int, double time) {
        const float amplitude = time < 1.0 ? 0.08f : 0.75f;
        return amplitude * static_cast<float>(std::sin(
            2.0 * juce::MathConstants<double>::pi * 440.0 * time));
    });
    ok &= writeFixture(transientPath, [](int index, double time) {
        if (index == static_cast<int>(kSampleRate))
            return 1.0f;
        return 0.2f * static_cast<float>(std::sin(
            2.0 * juce::MathConstants<double>::pi * 440.0 * time));
    });
    ok &= writeFixture(weakHighPath, [](int, double time) {
        return 0.65f * static_cast<float>(std::sin(
                   2.0 * juce::MathConstants<double>::pi * 80.0 * time))
            + 0.025f * static_cast<float>(std::sin(
                   2.0 * juce::MathConstants<double>::pi * 9000.0 * time));
    });
    ok &= writeFixture(antiphasePath, sine(440.0, 0.65f), -1.0f);
    ok &= writeFixture(constantPath, [](int, double) { return 0.01f; });
    if (!ok)
        return 1;

    const Analysis silence = analyze(silencePath);
    const Analysis bass = analyze(bassPath);
    const Analysis quietBass = analyze(quietBassPath);
    const Analysis mid = analyze(midPath);
    const Analysis high = analyze(highPath);
    const Analysis sweep = analyze(sweepPath);
    const Analysis dynamics = analyze(dynamicsPath);
    const Analysis transient = analyze(transientPath);
    const Analysis weakHigh = analyze(weakHighPath);
    const Analysis antiphase = analyze(antiphasePath);
    const Analysis constant = analyze(constantPath, 1.0);
    const Analysis soughtBass = analyze(bassPath, 1.0);
    waveform::WaveformDemand reverseDemand;
    reverseDemand.reverse = true;
    const Analysis reverseBass = analyze(bassPath, 1.0, StopAt::None, reverseDemand);
    waveform::WaveformDemand scratchDemand;
    scratchDemand.scratching = true;
    const Analysis scratchBass = analyze(bassPath, 1.0, StopAt::None, scratchDemand);

    constexpr int chunkSize = static_cast<int>(WaveformLineStore::kChunkSize);
    QVector<int> expectedChunks;
    for (int first = 0; first < kSeconds * kPointsPerSecond; first += chunkSize)
        expectedChunks.push_back(first);
    ok &= require(bass.completed && bass.acquiredSlot && bass.validChunks
                      && bass.priorityChunks == expectedChunks
                      && bass.sequentialChunks == expectedChunks,
                  "priority/sequential chunk boundaries or publication changed");
    ok &= require(soughtBass.completed && soughtBass.validChunks
                      && !soughtBass.priorityChunks.isEmpty()
                      && soughtBass.priorityChunks.front()
                          == (kPointsPerSecond / chunkSize) * chunkSize
                      && soughtBass.sequentialChunks == expectedChunks
                      && soughtBass.geometry == bass.geometry
                      && soughtBass.spectral == bass.spectral
                      && soughtBass.peaks.size() == bass.peaks.size()
                      && std::equal(soughtBass.peaks.cbegin(), soughtBass.peaks.cend(),
                          bass.peaks.cbegin(), [](const auto& left, const auto& right) {
                              return left.minSample == right.minSample
                                  && left.maxSample == right.maxSample;
                          })
                      && soughtBass.globalMaxPeak == bass.globalMaxPeak,
                  "seek prologue changed full-track numerics or priority order");
    ok &= require(constant.completed && constantNumerics(constantPath, constant),
                  "continuous filter state, normalization or peak numerics changed");
    const QVector<int> reverseChunks{chunkSize, 0, 2 * chunkSize};
    ok &= require(reverseBass.completed && scratchBass.completed
                      && reverseBass.validChunks && scratchBass.validChunks
                      && reverseBass.priorityChunks == reverseChunks
                      && scratchBass.priorityChunks == reverseChunks
                      && reverseBass.geometry == bass.geometry
                      && reverseBass.spectral == bass.spectral
                      && scratchBass.geometry == bass.geometry
                      && scratchBass.spectral == bass.spectral,
                  "reverse/scratch demand changed priority order or final numerics");
    for (const auto stopAt : {StopAt::Before, StopAt::Priority, StopAt::Gate,
                             StopAt::FullTrack, StopAt::Paused, StopAt::ReadFailure}) {
        const Analysis stopped = analyze(bassPath, 0.0, stopAt);
        ok &= require(!stopped.completed && stopped.peaks.isEmpty()
                          && stopped.validChunks,
                      "cancelled/failed pass finalized peaks or reported success");
        if (stopAt == StopAt::Before)
            ok &= require(stopped.priorityChunks.isEmpty() && !stopped.acquiredSlot,
                          "pre-cancelled pass published chunks or acquired the gate");
        if (stopAt == StopAt::Priority)
            ok &= require(stopped.priorityChunks.size() == 1 && !stopped.acquiredSlot,
                          "prologue cancellation continued publishing or acquired the gate");
        if (stopAt == StopAt::FullTrack)
            ok &= require(stopped.sequentialChunks.size() == 1,
                          "full-track cancellation continued publishing chunks");
        else
            ok &= require(stopped.sequentialChunks.isEmpty(),
                          "blocked/cancelled/failed pass published sequential chunks");
    }

    ok &= require(!bass.geometry.isEmpty() && !bass.spectral.isEmpty(),
                  "neutral analysis produced no data");
    ok &= require(bass.geometry.size() == kSeconds * kPointsPerSecond,
                  "geometry resolution changed");
    ok &= require(bass.spectral.size()
                      == kSeconds * TrackData::SPECTRAL_POINTS_PER_SECOND,
                  "spectral data is not stored at 150 points/second");
    ok &= require(bass.overview.size() == TrackData::kOverviewBins,
                  "fixed full-track overview is not 1200 points");
    ok &= require(std::all_of(
                     bass.overview.cbegin(), bass.overview.cend(),
                     [](const auto& point) { return point.peak > 0.01f; }),
                  "short-track overview contains unpopulated holes");
    ok &= require(bass.progressiveGeometry == bass.geometry
                      && bass.progressiveSpectral == bass.spectral,
                  "progressive and final neutral analysis did not converge");
    ok &= require(finite(silence) && finite(bass) && finite(mid)
                      && finite(high) && finite(sweep)
                      && finite(dynamics) && finite(transient)
                      && finite(antiphase),
                  "analysis emitted NaN or infinity");
    ok &= require(std::any_of(
                     antiphase.geometry.cbegin(), antiphase.geometry.cend(),
                     [](const auto& point) { return point.peak > 0.5f; }),
                  "opposite-phase stereo erased waveform geometry");

    const auto silenceMean = meanSpectrum(silence.spectral);
    const auto bassMean = meanSpectrum(bass.spectral);
    const auto midMean = meanSpectrum(mid.spectral);
    const auto highMean = meanSpectrum(high.spectral);
    const auto checkPreview = [&](const Analysis& test) {
        if (test.instant.isEmpty() || test.spectral.isEmpty())
            return false;
        const auto preview = meanSpectrum(test.instant);
        const auto final = meanSpectrum(test.spectral);
        const bool similar = std::abs(preview.bass - final.bass) < 0.045f
            && std::abs(preview.mid - final.mid) < 0.045f
            && std::abs(preview.treble - final.treble) < 0.045f;
        if (!similar)
            std::cerr << "preview = " << preview.bass << ' ' << preview.mid << ' ' << preview.treble
                      << ", final = " << final.bass << ' ' << final.mid << ' ' << final.treble << '\n';
        return similar;
    };
    ok &= require(checkPreview(bass) && checkPreview(mid) && checkPreview(high)
                      && checkPreview(antiphase),
                  "preview and final agree on per-channel spectral energy");
    const auto weakHighMean = meanSpectrum(weakHigh.spectral);
    ok &= require(silenceMean.rms < 1.0e-5f
                      && silenceMean.bass < 1.0e-5f
                      && silenceMean.mid < 1.0e-5f
                      && silenceMean.treble < 1.0e-5f,
                  "silence has non-zero neutral energy");
    ok &= require(bassMean.bass > bassMean.mid * 1.5f
                      && bassMean.bass > bassMean.treble * 2.0f,
                  "bass fixture is not bass-dominant");
    ok &= require(midMean.mid > midMean.bass * 1.5f
                      && midMean.mid > midMean.treble * 1.5f,
                  "mid fixture is not mid-dominant");
    ok &= require(highMean.treble > highMean.bass * 2.0f
                      && highMean.treble > highMean.mid * 1.5f,
                  "high fixture is not treble-dominant");
    ok &= require(weakHighMean.treble < weakHighMean.bass * 0.35f,
                  "weak treble was promoted by per-band normalization");

    const int halfGeometry = dynamics.geometry.size() / 2;
    double quiet = 0.0;
    double loud = 0.0;
    for (int index = 0; index < halfGeometry; ++index)
        quiet += dynamics.geometry[index].rms;
    for (int index = halfGeometry; index < dynamics.geometry.size(); ++index)
        loud += dynamics.geometry[index].rms;
    ok &= require(loud > quiet * 8.0 && loud < quiet * 10.0,
                  "quiet intro and loud drop lost relative dynamics");

    std::vector<float> ordinary;
    ordinary.reserve(static_cast<std::size_t>(transient.geometry.size()));
    for (int index = 0; index < transient.geometry.size(); ++index) {
        if (std::abs(index - kPointsPerSecond) > 4)
            ordinary.push_back(transient.geometry[index].rms);
    }
    std::nth_element(ordinary.begin(),
                     ordinary.begin() + ordinary.size() / 2,
                     ordinary.end());
    ok &= require(ordinary[ordinary.size() / 2] > 0.1f
                      && ordinary[ordinary.size() / 2] < 0.2f,
                  "one clipping transient changed ordinary waveform amplitudes");
    ok &= require(std::all_of(weakHigh.geometry.cbegin(), weakHigh.geometry.cend(),
                      [](const auto& point) {
                          return point.peak <= 0.676f && point.rms <= point.peak + 1e-6f;
                      }),
                  "analysis boosts or clips full-scale peak/RMS amplitudes");
    ok &= require(quietBass.completed && quietBass.geometry.size() == bass.geometry.size(),
                  "quiet waveform fixture analysis did not complete");
    if (quietBass.geometry.size() == bass.geometry.size()) {
        for (int index = 0; index < bass.geometry.size(); ++index) {
            ok &= require(std::abs(quietBass.geometry[index].peak * 10.0f
                                      - bass.geometry[index].peak) < 2e-5f
                              && std::abs(quietBass.geometry[index].rms * 10.0f
                                      - bass.geometry[index].rms) < 2e-5f,
                          "a quiet track was amplified relative to the same loud audio");
        }
    }
    const auto quietMean = meanSpectrum(quietBass.spectral);
    ok &= require(std::abs(quietMean.bass * 10.0f - bassMean.bass) < 2e-5f
                      && std::abs(quietMean.mid * 10.0f - bassMean.mid) < 2e-5f
                      && std::abs(quietMean.treble * 10.0f - bassMean.treble) < 2e-5f,
                  "frequency bands no longer preserve the audio's relative amplitude");
    ok &= require(!sweep.spectral.isEmpty(),
                  "frequency sweep analysis produced no spectral data");

    // Compare steady-state measurements against the analytic biquad magnitude
    // response, including crossover points and the bilinear frequency warp.
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        for (const double frequency : {40., 60., 100., 180., 250., 500., 1000.,
                                       3000., 5000., 8000., 12000.}) {
            const auto path = dir.filePath(QStringLiteral("tone-%1-%2.wav").arg(rate).arg(frequency));
            if (!require(writeFixture(path, sine(frequency, 0.6f), 1.0f, rate), "write tone fixture"))
                return 1;
            const auto tone = analyze(path);
            const auto measured = meanSpectrum(tone.spectral);
            const auto ratio = [=](double cutoff) {
                return std::tan(juce::MathConstants<double>::pi * frequency / rate)
                    / std::tan(juce::MathConstants<double>::pi * cutoff / rate);
            };
            const auto lp = [](double x) { return 1.0 / std::sqrt(1.0 + x * x * x * x); };
            const double lower = ratio(180.0);
            const double upper = ratio(3000.0);
            const double reference = 0.6 / std::sqrt(2.0);
            ok &= require(tone.completed
                && std::abs(measured.bass - reference * lp(lower)) < 0.035
                && std::abs(measured.mid - reference * lp(1.0 / lower) * lp(upper)) < 0.035
                && std::abs(measured.treble - reference * lp(1.0 / upper)) < 0.035,
                "measured bands match calibrated amplitudes at each sample rate");
        }
    }
    const auto stereoPath = dir.filePath(QStringLiteral("stereo-bands.wav"));
    ok &= require(writeFixture(stereoPath, sine(60., 0.6f), 1.0f, kSampleRate, sine(8000., 0.24f)),
                  "write split stereo fixture");
    const auto stereo = analyze(stereoPath);
    const auto stereoBands = meanSpectrum(stereo.spectral);
    ok &= require(stereo.completed && stereoBands.bass > 0.35f && stereoBands.treble > 0.14f
                      && checkPreview(stereo),
                  "both panned bands retain their measured amplitude in preview and final");
    const auto impulsePath = dir.filePath(QStringLiteral("impulse.wav"));
    ok &= require(writeFixture(impulsePath, [](int index, double) {
        return index == 48000 ? 0.9f : 0.0f;
    }), "write impulse fixture");
    const auto impulse = analyze(impulsePath);
    ok &= require(impulse.completed && std::all_of(impulse.geometry.cbegin(), impulse.geometry.cend(),
        [&](const auto& bin) {
            const bool containsImpulse = &bin - impulse.geometry.constData() == kPointsPerSecond;
            return containsImpulse ? bin.peak > 0.89f : bin.peak < 1e-6f;
        }), "causal spectral filters do not shift or smear the unfiltered peak geometry");

    // Sum independently seeded octave-length noise blocks for a repeatable
    // pink-noise approximation. The white-noise case uses the same hash.
    const auto noise = [](std::uint32_t index) {
        index = (index ^ (index >> 16)) * 0x7feb352du;
        index = (index ^ (index >> 15)) * 0x846ca68bu;
        index ^= index >> 16;
        return static_cast<float>(index >> 8) / 8388608.0f - 1.0f;
    };
    const auto whitePath = dir.filePath(QStringLiteral("white.wav"));
    const auto pinkPath = dir.filePath(QStringLiteral("pink.wav"));
    ok &= require(writeFixture(whitePath, [&](int index, double) { return 0.6f * noise(index); })
        && writeFixture(pinkPath, [&](int index, double) {
            float sum = 0.0f;
            for (std::uint32_t octave = 0; octave < 10; ++octave)
                sum += noise((static_cast<std::uint32_t>(index) >> octave) + octave * 33554393u);
            return sum * 0.065f;
        }), "write white and pink noise fixtures");
    const auto white = meanSpectrum(analyze(whitePath).spectral);
    const auto pink = meanSpectrum(analyze(pinkPath).spectral);
    ok &= require(white.treble > white.mid && white.mid > white.bass * 2.0f
        && pink.bass * white.treble > white.bass * pink.treble * 2.0f,
        "pink-noise slope has a higher bass-to-treble ratio than white noise");
    return ok ? 0 : 1;
}
