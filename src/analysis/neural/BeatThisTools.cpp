#include "audio/formats/AudioFormats.h"
#include "analysis/neural/BeatThisGrid.h"
#include "analysis/internal/ElectronicAnalysis.h"
#include "analysis/internal/AnalysisOrchestrator.h"
#include "waveform/WaveformAnalyzer.h"
#include "inference/OnnxRuntimeContext.h"
#include "stems/Utf8Path.h"
#if BROCKDJ_HAS_LINKSEG
#include "analysis/internal/StructureFusion.h"
#endif
#if BROCKDJ_HAS_ONNXRUNTIME
#include "stems/StemSeparationService.h"
#endif

#include <juce_audio_formats/juce_audio_formats.h>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace analysis::beat_this {
namespace {

using Clock = std::chrono::steady_clock;

double elapsed(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

class TestReader final : public juce::AudioFormatReader {
public:
    TestReader(int rate = 22050, double seconds = 8, int channels = 1, int signal = 0)
        : AudioFormatReader(nullptr, "synthetic audio"), m_signal(signal)
    {
        sampleRate = rate;
        lengthInSamples = std::llround(rate * seconds);
        numChannels = channels;
        usesFloatingPointData = true;
    }

    bool readSamples(int* const* dest, int channels, int offset,
                     juce::int64 start, int count) override
    {
        for (int c = 0; c < channels; ++c) {
            if (!dest[c]) continue;
            auto* samples = reinterpret_cast<float*>(dest[c]) + offset;
            for (int i = 0; i < count; ++i) {
                const auto index = start + i;
                if (index >= lengthInSamples) { samples[i] = 0.f; continue; }
                const double time = index / sampleRate;
                const double beat = std::fmod(time, 0.5);
                const double weight = c == 0 ? 1.0 : -0.5;
                const double marked = std::fmod(time, 2.0) < .5 ? 1.0 : .65;
                switch (m_signal) {
                case 1: samples[i] = index == 512 ? static_cast<float>(weight) : 0.f; break;
                case 2: samples[i] = static_cast<float>(weight * .4 * (std::sin(time * 440 * 2 * std::numbers::pi)
                                    + std::cos(time * 6800 * 2 * std::numbers::pi))); break;
                case 3: samples[i] = 0.f; break;
                case 4: {
                    const auto bits = (static_cast<std::uint32_t>(index) * 2654435761u) ^ 0x7f4a7c15u;
                    samples[i] = static_cast<float>(weight * (double(bits & 0x00ffffff) / 8388608.0 - 1.0));
                    break;
                }
                default: samples[i] = static_cast<float>(weight * marked
                    * std::sin(2 * std::numbers::pi * 80 * beat) * std::exp(-beat * 65));
                }
            }
        }
        return true;
    }

private:
    int m_signal;
};

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void testWindows()
{
    for (const int total : {1, 50, 500, 1450, 1488, 1500, 1550, 3000, 200000}) {
        int next = 0;
        for (const auto window : windows(total)) {
            require(window.frames <= windowFrames && window.start + borderFrames <= next,
                    "Unexpected analysis window");
            next = window.start + window.frames - borderFrames;
        }
        require(next == total, "Window schedule does not cover the source frames");
    }
    const auto overlap = windows(1500);
    require(overlap.size() == 2 && overlap[0].start == -6 && overlap[1].start == 6,
            "Final window does not match the upstream reassignment rule");
}

void testPostprocessing()
{
    Prediction prediction;
    prediction.beatLogits.resize(64, -1.0f);
    prediction.downbeatLogits.resize(64, -1.0f);
    require(decode(prediction).beats.empty(), "Silence logits should not trigger a beat");
    prediction.beatLogits[2] = prediction.beatLogits[3] = 1.f;
    prediction.beatLogits[28] = 2.f;
    prediction.downbeatLogits[5] = prediction.downbeatLogits[17] = prediction.downbeatLogits[30] = 1.f;
    prediction.downbeatLogits[11] = .5f;
    const auto peaks = decode(prediction);
    require(peaks.beats == std::vector<double>{.05, .56}, "Peak pooling or adjacent-peak consolidation failed");
    require(peaks.downbeats == peaks.beats, "Downbeat association failed");
    prediction.downbeatLogits[30] = -1.f;
    require(decode(prediction).downbeats == std::vector<double>{.05},
            "Off-beat activations must not be snapped to a distant beat");
    std::fill(prediction.beatLogits.begin(), prediction.beatLogits.end(), -1.f);
    require(decode(prediction).downbeats.empty(), "A downbeat requires a nearby beat");
}

void testFit()
{
    Peaks peaks;
    for (int i = 0; i < 80; ++i) {
        const double time = std::round((.13 + i * 60.0 / 128) * framesPerSecond) / framesPerSecond;
        peaks.beats.push_back(time);
        if (i % 4 == 2) peaks.downbeats.push_back(time);
    }
    auto fit = fitGrid(peaks, {}, {}, 40);
    require(fit.grid.type == BeatGridType::ConstantTempo && std::abs(fit.bpm - 128) < .03,
            "Constant grid retained neural quantization or estimated an incorrect BPM");
    require(fit.beats.size() >= 80 && fit.beats[2].isDownbeat, "Neural downbeats did not set bar phase");

    peaks = {};
    for (int i = 0; i <= 16; ++i) peaks.beats.push_back(i * 0.5);
    fit = fitGrid(peaks, {}, {}, 8.0);
    require(fit.beats.size() == 16 && fit.beats.back().positionSec == 7.5,
            "The padded terminal inference frame created a beat outside the audio");

    peaks = {};
    double time = .2;
    for (int i = 0; i <= 48; ++i) {
        peaks.beats.push_back(time);
        if (i % 4 == 0) peaks.downbeats.push_back(time);
        time += i < 24 ? .48 : .56;
    }
    fit = fitGrid(peaks, {}, {}, time);
    require(fit.grid.type == BeatGridType::DynamicTempo && fit.beats.size() == peaks.beats.size()
            && fit.grid.tempoNodes.front().bpm > fit.grid.tempoNodes.back().bpm,
            "A multi-tempo grid lost tempo nodes or beat positions");
    const auto missing = peaks.beats[13];
    peaks.beats.erase(peaks.beats.begin() + 13);
    fit = fitGrid(peaks, {}, {}, time);
    require(fit.grid.type == BeatGridType::DynamicTempo && fit.beats.size() == 49
            && std::abs(fit.beats[13].positionSec - missing) < 1e-6
            && fit.beats[12].isDownbeat && fit.beats[16].isDownbeat,
            "Repairing a missing beat in a dynamic grid shifted its bar phase");
    peaks = {};
    for (int i=0; i<96; ++i) {
        const double t = 2. + .5*i;
        peaks.beats.push_back(t);
        if (i%4 == 0) peaks.downbeats.push_back(t);
        if (i==32) peaks.beats.push_back(t+.2);
    }
    AnalysisFeatures silentIntro;
    silentIntro.sampleRate = 1000;
    silentIntro.hopSize = 10;
    silentIntro.rms.resize(200, 0.f);
    silentIntro.rms.resize(5000, 1.f);
    fit = fitGrid(peaks, silentIntro, {}, 50);
    require(fit.beats.size()==96 && fit.beats.front().isDownbeat
            && std::abs(fit.beats.front().positionSec-2.) < 1e-8 && fit.beats[36].barNumber == 10,
            "Silence or an extra prediction moved the counter origin");
    silentIntro.rms.front() = 1.f;
    fit = fitGrid(peaks, silentIntro, {}, 50);
    require(fit.beats.size()==100 && fit.beats.front().isDownbeat && fit.beats[4].barNumber == 2,
            "Late confident prediction discarded the audible first bar");
    peaks = {};
    for (int i=0; i<640; ++i)
        peaks.beats.push_back(std::round((.13+i*60./127.35)*50)/50.);
    peaks.beats[222] += .11;
    fit = fitGrid(peaks, {}, {}, 303.);
    require(std::abs(fit.bpm-127.35) < .002, "Fractional lattice drifted after one displaced onset");
    peaks = {};
    for (int i=0; i<320; ++i)
        peaks.beats.push_back(.5*i + .000015*i*i);
    fit = fitGrid(peaks, {}, {}, 163.);
    require(fit.grid.type == BeatGridType::DynamicTempo, "A sustained sub-3.5 percent tempo ramp was rejected");
    peaks = {};
    for (int i=0; i<32; ++i) {
        peaks.beats.push_back(i);
        if (i%2 == 0) peaks.downbeats.push_back(i);
    }
    BeatGridFitResult independent;
    independent.bpm = 120;
    independent.grid.type = BeatGridType::ConstantTempo;
    independent.confidence = .9f;
    fit = fitGrid(peaks, {}, {}, 32., nullptr, &independent);
    require(std::abs(fit.bpm-120.) < 1e-6 && fit.beats[4].isDownbeat,
            "Independent bar spacing and DSP tempo did not resolve half time");
    peaks = {};
    for (int i=0; i<600; ++i)
        peaks.beats.push_back(i*.5 + (i%83==0 ? .020 : 0.));
    fit = fitGrid(peaks, {}, {}, 300.);
    require(fit.beats.size() == 600 && fit.beats.front().positionSec == 0.
            && fit.beats.back().positionSec == 299.5, "Outliers created an extra terminal beat");
    ElectronicFeatures accents;
    accents.rhythm.sampleRate = 100;
    accents.rhythm.hopSize = 1;
    accents.bands.resize(30000);
    for (int i=0; i<600; ++i) accents.bands[i*50][1] = i%4 == 2 ? 2.f : 1.f;
    fit = fitGrid(peaks, accents.rhythm, {}, 300., &accents);
    require(fit.beats.size()==600 && fit.beats[2].isDownbeat && !fit.beats[0].isDownbeat,
            "Repeated unequal accents did not establish the bar phase");
    peaks = {};
    for (int i = 0; i < 300; ++i) {
        const double t = std::round((.26 + i * 60. / 87) * 50) / 50.;
        if (i % 4 == 0) peaks.downbeats.push_back(t);
        if (i != 130 && i != 185) peaks.beats.push_back(t);
        if (i < 25 && i % 3 == 0) peaks.beats.push_back(t + .28);
    }
    fit = fitGrid(peaks, {}, {}, 207.);
    require(std::abs(fit.bpm-87.) < .01 && fit.beats.front().isDownbeat,
            "Extra intro onsets displaced the four-pulse lattice");
    require(fitGrid({}, {}, {}, 1).beats.empty(), "An empty prediction generated a grid");
}

void testPublication(BeatEngine engine)
{
    TestReader reader;
    struct TestThread : juce::Thread {
        TestThread() : Thread("beat analysis verification") {}
        void run() override {}
    } worker;
    AnalysisOptions options;
    options.beatEngine = engine;
    std::vector<AnalysisStatus> stages;
    AnalysisWorkingData working({}, [&](const AnalysisStatus& status) { stages.push_back(status); });
    const analysis_internal::AnalysisOrchestratorInput input {
        reader, &working, worker, 600, reader.lengthInSamples, reader.sampleRate, 8.0,
        true, {}, options, true, false, false
    };
    require(analysis_internal::runAnalysisOrchestrator(input), "Analysis orchestration was cancelled");
    require(std::ranges::any_of(stages, [&](const AnalysisStatus& status) {
        return status.stage.contains(beatEngineName(engine))
            && status.stage.contains(QStringLiteral("Detecting beats and downbeats"))
            && status.stage.contains(QStringLiteral("Window 1/1"));
    }), "The analysis worker did not report the actual model window");
    require(!stages.empty() && stages.back().beatResult.contains(beatEngineName(engine)),
            "The completed analysis did not identify the model that produced the grid");
    auto result = std::move(working).finish({});
    require(result.beatFingerprint == options.fingerprint() && std::abs(result.bpm - 120) < 1.0,
            "The production analysis job did not publish the fitted neural grid");
    require(validateResult(result), "Neural grid did not pass the TrackData validation contract");
    result.validated = true;

    AnalyzerResultMailbox mailbox;
    auto ready = std::make_shared<const AnalysisResult>(result);
    mailbox.publish({true, 23, QStringLiteral("track.wav"), ready});
    const auto preview = mailbox.take(23);
    require(preview && preview->phrasesOnly && preview->result == ready,
            "A playing deck must receive a phrase preview without applying the neural grid");
    require(!mailbox.take(23), "The deferred analysis was delivered again during playback");
    const auto completion = mailbox.take();
    require(completion && !completion->phrasesOnly && completion->result == ready,
            "The full neural grid was not delivered after playback stopped");

    TrackData data;
    auto imported = result.beatGrid;
    imported.origin = TrackData::AnalysisOrigin::RekordboxDevice;
    data.setBpmData(130, 100, reader.sampleRate, result.beats, {}, imported);
    require(data.applyAnalysisResult(result) && data.getBpm() == 130,
            "An imported grid was overwritten by a completed analysis");

    TrackData edited;
    result.beatGridEditRevision = edited.createAnalysisSeed().beatGridEditRevision;
    edited.setBpm(128);
    require(edited.applyAnalysisResult(result) && edited.getBpm() == 128,
            "An in-flight analysis overwrote a newer manual tempo edit");

    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create corrupt-model fixture");
    const char* variable = engine == BeatEngine::Full ? "BROCKDJ_BEAT_THIS_FULL_PATH" : "BROCKDJ_BEAT_THIS_SMALL_PATH";
    const auto previous = qgetenv(variable);
    const auto badPath = directory.filePath(QStringLiteral("invalid.onnx"));
    QFile bad(badPath);
    require(bad.open(QIODevice::WriteOnly) && bad.write("broken model") > 0, "Cannot write corrupt-model fixture");
    bad.close();
    qputenv(variable, QFile::encodeName(badPath));
    const auto rejected = analyze(reader, engine, [] { return true; });
    AnalysisStatus fallbackStatus;
    AnalysisWorkingData classic({}, [&](const AnalysisStatus& status) { fallbackStatus = status; });
    auto fallbackInput = input;
    fallbackInput.trackData = &classic;
    const auto fallbackCompleted = analysis_internal::runAnalysisOrchestrator(fallbackInput);
    if (previous.isNull()) qunsetenv(variable);
    else qputenv(variable, previous);
    require(!rejected.error.isEmpty() && rejected.beatLogits.empty(), "Corrupt model was not rejected");
    require(fallbackCompleted && std::abs(classic.getBpm() - 120) < 1.0,
            "The production analysis job did not fall back to Classic DSP");
    require(fallbackStatus.beatResult.contains(QStringLiteral("Classic DSP"))
            && fallbackStatus.beatResult.contains(beatEngineName(engine)),
            "The fallback report did not explain both engines");
}

void testFrontend(const QString& reference)
{
    for (int rate : {22050, 44100, 48000, 88200, 96000}) {
        TestReader reader(rate, 1, 2, 2);
        const auto whole = extractFeatures(reader, 0, 51);
        const auto first = extractFeatures(reader, 0, 23);
        const auto last = extractFeatures(reader, 23, 28);
        require(std::equal(first.begin(), first.end(), whole.begin())
                && std::equal(last.begin(), last.end(), whole.begin() + first.size()),
                "Native frontend changed samples at a block boundary");
    }
    TestReader shortAudio(22050, .007, 1, 3);
    const auto shortFeatures = extractFeatures(shortAudio, 0, 1);
    require(shortFeatures.size() == melBands && std::all_of(shortFeatures.begin(), shortFeatures.end(),
            [](float value) { return value == 0.f; }), "Short silent signal produced nonzero spectral features");
    if (reference.isEmpty()) return;

    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(1);
#if defined(_WIN32)
    const auto path = reference.toStdWString();
#else
    const auto path = QFile::encodeName(reference);
#endif
    Ort::Session model(brockdj::inference::environment(), path.data(), options);
    double maxError = 0.0, sumSquared = 0.0;
    std::size_t bins = 0;
    for (int signal = 0; signal <= 4; ++signal) {
        TestReader reader(22050, 1, 1, signal);
        std::vector<float> pcm(static_cast<std::size_t>(reader.lengthInSamples));
        float* audio = pcm.data();
        require(reader.read(&audio, 1, 0, static_cast<int>(pcm.size())), "Unable to read reference audio");
        const std::array<int64_t, 2> shape {1, reader.lengthInSamples};
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        auto input = Ort::Value::CreateTensor<float>(memory, pcm.data(), pcm.size(), shape.data(), shape.size());
        const char* inputNames[] {"audio"};
        const char* outputNames[] {"mel"};
        auto results = model.Run(Ort::RunOptions{}, inputNames, &input, 1, outputNames, 1);
        const auto actual = extractFeatures(reader, 0, 51);
        const auto expectedSize = results[0].GetTensorTypeAndShapeInfo().GetElementCount();
        require(actual.size() == expectedSize, "Reference and native mel shape differ");
        const float* expected = results[0].GetTensorData<float>();
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const double error = std::abs(double(actual[i]) - expected[i]);
            maxError = std::max(maxError, error);
            sumSquared += error * error;
        }
        bins += actual.size();
    }
    std::cout << "Log-mel reference: " << bins << " bins, max abs error=" << maxError
              << ", RMS error=" << std::sqrt(sumSquared / bins) << '\n';
    require(maxError <= .002, "Native log-mel failed comparison to the pinned reference");
}

struct Annotation {
    Peaks peaks;
    double bpm = 0.0;
};

Annotation readAnnotations(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot read annotations");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    require(error.error == QJsonParseError::NoError && document.isObject(), "Invalid annotation JSON");
    const auto data = document.object();
    const auto load = [&](const char* key) {
        std::vector<double> times;
        for (const auto& value : data.value(QLatin1String(key)).toArray()) {
            require(value.isDouble() && value.toDouble() >= 0.0
                && (times.empty() || value.toDouble() > times.back()), "Annotations must be ordered in source seconds");
            times.push_back(value.toDouble());
        }
        return times;
    };
    return {{load("beats"), load("downbeats")}, data.value(QStringLiteral("bpm")).toDouble()};
}

QJsonObject metrics(const std::vector<double>& truth, const std::vector<double>& predicted, double tolerance)
{
    std::size_t i = 0, j = 0, matches = 0, run = 0, longest = 0;
    std::vector<double> errors;
    double squaredError = 0.0;
    while (i < truth.size() && j < predicted.size()) {
        const double delta = predicted[j] - truth[i];
        if (std::abs(delta) <= tolerance) {
            errors.push_back(delta*1000);
            squaredError += delta * delta;
            ++i;
            ++j;
            ++matches;
            longest = std::max(longest, ++run);
        } else {
            if (delta < 0.0) ++j;
            else ++i;
            run = 0;
        }
    }
    const double count = static_cast<double>(truth.size() + predicted.size());
    const auto drift = matches >= 2 ? QJsonValue(errors.back()-errors.front()) : QJsonValue();
    for (auto& error : errors) error = std::abs(error);
    std::sort(errors.begin(), errors.end());
    return {{QStringLiteral("medianAbsoluteMs"), matches ? QJsonValue(errors[matches/2]) : QJsonValue()},
            {QStringLiteral("p95AbsoluteMs"), matches ? QJsonValue(errors[(95*matches-1)/100]) : QJsonValue()},
            {QStringLiteral("matchedDriftMs"), drift},
            {QStringLiteral("missing"), int(truth.size()-matches)},
            {QStringLiteral("extra"), int(predicted.size()-matches)},
            {QStringLiteral("f1"), count > 0.0 ? 2.0 * matches / count : 1.0},
            {QStringLiteral("continuousCoverage"), truth.empty() ? 0.0 : double(longest) / truth.size()},
            {QStringLiteral("matchedRmsMs"), matches ? QJsonValue(1000 * std::sqrt(squaredError / matches)) : QJsonValue()}};
}

Peaks gridPeaks(const BeatGridFitResult& fit)
{
    Peaks peaks;
    for (const auto& beat : fit.beats) {
        peaks.beats.push_back(beat.positionSec);
        if (beat.isDownbeat) peaks.downbeats.push_back(beat.positionSec);
    }
    return peaks;
}

QJsonObject measure(const Peaks& peaks, double bpm, const Annotation* truth)
{
    QJsonObject data {{QStringLiteral("beats"), static_cast<int>(peaks.beats.size())},
                      {QStringLiteral("downbeats"), static_cast<int>(peaks.downbeats.size())},
                      {QStringLiteral("bpm"), bpm}};
    if (truth) {
        data.insert(QStringLiteral("beat70ms"), metrics(truth->peaks.beats, peaks.beats, .070));
        data.insert(QStringLiteral("beat20ms"), metrics(truth->peaks.beats, peaks.beats, .020));
        data.insert(QStringLiteral("downbeat70ms"), metrics(truth->peaks.downbeats, peaks.downbeats, .070));
        if (truth->bpm > 0) data.insert(QStringLiteral("bpmError"), bpm - truth->bpm);
    }
    return data;
}

template<class T>
QJsonArray toJson(const std::vector<T>& values)
{
    QJsonArray array;
    for (const auto value : values) array.append(static_cast<double>(value));
    return array;
}

void exportPredictions(const QString& path, const Prediction& prediction, const Peaks& peaks,
                       const BeatGridFitResult& fit, BeatEngine engine)
{
    const auto model = engine == BeatEngine::Full ? QStringLiteral("final0") : QStringLiteral("small0");
    const auto grid = gridPeaks(fit);
    const QJsonObject data {
        {QStringLiteral("model"), model},
        {QStringLiteral("runtimeVersion"), runtimeVersion()},
        {QStringLiteral("framesPerSecond"), framesPerSecond},
        {QStringLiteral("frontendSeconds"), prediction.frontendSeconds},
        {QStringLiteral("inferenceSeconds"), prediction.inferenceSeconds},
        {QStringLiteral("beats"), toJson(peaks.beats)},
        {QStringLiteral("downbeats"), toJson(peaks.downbeats)},
        {QStringLiteral("gridBeats"), toJson(grid.beats)},
        {QStringLiteral("gridDownbeats"), toJson(grid.downbeats)},
        {QStringLiteral("beatLogits"), toJson(prediction.beatLogits)},
        {QStringLiteral("downbeatLogits"), toJson(prediction.downbeatLogits)}
    };
    QSaveFile file(path);
    const auto json = QJsonDocument(data).toJson(QJsonDocument::Compact);
    require(!path.isEmpty() && file.open(QIODevice::WriteOnly)
            && file.write(json) == json.size() && file.commit(), "Cannot write diagnostic JSON");
}

int benchmark(const QStringList& arguments, BeatEngine engine)
{
    const QString path = arguments.value(arguments.indexOf(QStringLiteral("--beat-this-benchmark")) + 1);
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::AudioFormatManager formats;
    brockdj::audio::registerAudioFormats(formats);
    if (path == QLatin1String("--synthetic")) reader = std::make_unique<TestReader>(48000, 300, 2);
    else reader.reset(formats.createReaderFor(juce::File(path.toStdString())));
    require(reader != nullptr, "Cannot open audio file. Pass a path or --synthetic.");
    const double duration = reader->lengthInSamples / reader->sampleRate;

    const int annotationsIndex = arguments.indexOf(QStringLiteral("--annotations"));
    Annotation annotation;
    if (annotationsIndex >= 0) annotation = readAnnotations(arguments.value(annotationsIndex + 1));
    else if (path == QLatin1String("--synthetic")) {
        annotation.bpm = 120.0;
        for (int index = 0; index * .5 < duration; ++index) {
            annotation.peaks.beats.push_back(index * .5);
            if (index % 4 == 0) annotation.peaks.downbeats.push_back(index * .5);
        }
    }
    const auto* truth = annotationsIndex >= 0 || path == QLatin1String("--synthetic") ? &annotation : nullptr;

    const auto classicStart = Clock::now();
    const auto features = extractElectronicFeatures(*reader);
    const double classicFrontend = elapsed(classicStart);
    const auto classic = fitElectronicGrid(features);
    auto classicReport = measure(gridPeaks(classic), classic.bpm, truth);
    classicReport.insert(QStringLiteral("seconds"), elapsed(classicStart));
    classicReport.insert(QStringLiteral("featureSeconds"), classicFrontend);
    QJsonObject report {{QStringLiteral("durationSeconds"), duration},
                        {QStringLiteral("realtimeFactorDefinition"), QStringLiteral("processing seconds / audio seconds")},
                        {QStringLiteral("classicElectronic"), classicReport},
                        {QStringLiteral("runtimeVersion"), runtimeVersion()}};
    const int upstream = arguments.indexOf(QStringLiteral("--upstream-reference"));
    if (upstream >= 0) {
        const auto reference = readAnnotations(arguments.value(upstream + 1));
        report.insert(QStringLiteral("upstream"), measure(reference.peaks, reference.bpm, truth));
    }
    const int exportIndex = arguments.indexOf(QStringLiteral("--export-beat-analysis"));
    QJsonArray runs;
    for (int run = 0; run < 2; ++run) {
        const auto start = Clock::now();
        const auto prediction = analyze(*reader, engine, [] { return true; });
        if (!prediction.error.isEmpty()) throw std::runtime_error(prediction.error.toStdString());
        const auto peaks = decode(prediction);
        const auto fit = fitGrid(peaks, features.rhythm, {}, duration, &features, &classic);
        auto raw = measure(peaks, 0, truth);
        raw.remove(QStringLiteral("bpm"));
        raw.remove(QStringLiteral("bpmError"));
        QJsonObject result {{QStringLiteral("warm"), run > 0},
                            {QStringLiteral("seconds"), elapsed(start)},
                            {QStringLiteral("realtimeFactor"), elapsed(start) / duration},
                            {QStringLiteral("frontendSeconds"), prediction.frontendSeconds},
                            {QStringLiteral("inferenceSeconds"), prediction.inferenceSeconds},
                            {QStringLiteral("windows"), prediction.windows},
                            {QStringLiteral("raw"), raw},
                            {QStringLiteral("hybrid"), measure(gridPeaks(fit), fit.bpm, truth)}};
        runs.append(result);
        if (run == 1 && exportIndex >= 0)
            exportPredictions(arguments.value(exportIndex + 1), prediction, peaks, fit, engine);
    }
    report.insert(QStringLiteral("model"), engine == BeatEngine::Full ? QStringLiteral("final0") : QStringLiteral("small0"));
    report.insert(QStringLiteral("CPU"), runs);
    std::cout << QJsonDocument(report).toJson().constData();
    return 0;
}

int analyzeStructure(const QStringList& arguments, BeatEngine engine)
{
    const auto path = arguments.value(arguments.indexOf(QStringLiteral("--structure-analysis")) + 1);
    juce::AudioFormatManager formats;
    brockdj::audio::registerAudioFormats(formats);
    std::unique_ptr<juce::AudioFormatReader> reader;
    if (path == QLatin1String("--synthetic"))
        reader = std::make_unique<TestReader>(48000, 32, 2);
    else
        reader.reset(formats.createReaderFor(juce::File(path.toStdString())));
    require(reader && reader->sampleRate > 0 && reader->lengthInSamples > 0, "Cannot open audio file");
    const double duration = reader->lengthInSamples / reader->sampleRate;
    struct AnalysisThread : juce::Thread {
        AnalysisThread() : Thread("structure analysis benchmark") {}
        void run() override {}
    } worker;
    AnalysisOptions options;
    options.beatEngine = arguments.contains(QStringLiteral("--classic")) ? BeatEngine::Classic : engine;
    if (arguments.contains(QStringLiteral("--legacy"))) options.profile = AnalysisProfile::Legacy;
    AnalysisWorkingData working;
    analysis_internal::AnalysisOrchestratorInput input {
        *reader, &working, worker, 600, reader->lengthInSamples, reader->sampleRate, duration,
        true, {}, options, true, true, true
    };
    input.vocalStems.file = brockdj::stems::pathFromUtf8(path.toStdString());
    const int cache = arguments.indexOf(QStringLiteral("--stem-cache"));
    if (cache >= 0) {
        require(!arguments.value(cache + 1).isEmpty(), "Pass the cache directory after --stem-cache");
        input.vocalStems.cacheDirectory = brockdj::stems::pathFromUtf8(arguments.value(cache + 1).toStdString());
    }
    const int prepare = arguments.indexOf(QStringLiteral("--prepare-stems"));
    if (prepare >= 0) {
#if BROCKDJ_HAS_ONNXRUNTIME
        using namespace brockdj::stems;
        const auto model = arguments.value(prepare + 1).toStdString();
        require(!model.empty() && !input.vocalStems.cacheDirectory.empty() && path != QLatin1String("--synthetic"),
                "Provide the model, --stem-cache and a real audio path");
        StemSeparationService service({input.vocalStems.cacheDirectory}, [model](std::string& error) {
            return createOnnxStemInference(model, 3, error);
        });
        const auto status = std::make_shared<StemJobStatus>();
        service.submitPreanalysis(path.toStdString(), status);
        int lastProgress = -1;
        while (status->state.load() == StemJobState::Queued || status->state.load() == StemJobState::Separating) {
            const int progress = static_cast<int>(status->progress.load() * 20);
            if (progress != lastProgress) {
                lastProgress = progress;
                std::cerr << "Stem preanalysis " << progress * 5 << "%\n";
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (status->state.load() != StemJobState::Ready)
            throw std::runtime_error(status->error());
#else
        throw std::runtime_error("Stem preanalysis is unavailable in this build");
#endif
    }
    vocal::Timeline vocalTimeline;
    const bool exportTimeline = arguments.contains(QStringLiteral("--vocal-timeline"));
    if (exportTimeline)
        input.vocalDiagnostics = [&](const auto& timeline) { vocalTimeline = timeline; };
    const auto began = Clock::now();
    require(analysis_internal::runAnalysisOrchestrator(input), "Structure analysis was cancelled");
    const auto result = std::move(working).finish({});
    const double seconds = elapsed(began);
    QJsonArray beats, downbeats, sections;
    for (const auto& marker : result.beats) {
        if (marker.isBeat) beats.append(marker.positionSec);
        if (marker.isDownbeat) downbeats.append(marker.positionSec);
    }
    for (const auto& segment : result.phrases) {
        QJsonArray phrases;
        for (const auto start : segment.phraseStarts) phrases.append(start);
        sections.append(QJsonObject{
            {QStringLiteral("start"), segment.startTime},
            {QStringLiteral("end"), segment.endTime},
            {QStringLiteral("label"), segment.label},
            {QStringLiteral("source"), segment.analysisSource},
            {QStringLiteral("evidence"), QJsonObject::fromVariantMap(segment.structureEvidence)},
            {QStringLiteral("phraseStarts"), phrases}
        });
    }
    QJsonObject report {
        {QStringLiteral("durationSeconds"), duration}, {QStringLiteral("seconds"), seconds},
        {QStringLiteral("bpm"), result.bpm}, {QStringLiteral("beatEngine"), result.beatFingerprint},
        {QStringLiteral("beats"), beats}, {QStringLiteral("downbeats"), downbeats},
        {QStringLiteral("key"), result.detectedKey},
        {QStringLiteral("keyEvidence"), QJsonObject::fromVariantMap(result.keyEvidence)},
        {QStringLiteral("sections"), sections}
    };
    if (arguments.contains(QStringLiteral("--check-overview"))) {
        const auto overview = WaveformAnalyzer::buildInstantOverview(reader.get(), 512);
        require(!overview.empty(), "Waveform overview was not generated");
        report.insert(QStringLiteral("overviewBins"), overview.size());
    }
#if BROCKDJ_HAS_LINKSEG
    if (exportTimeline) {
        QJsonArray frames;
        for (const auto& frame : vocalTimeline.frames)
            frames.append(QJsonArray{frame.start, frame.end, frame.vocalShare, frame.available, frame.active, frame.leakage});
        const auto intervals = [&](const QJsonArray& markers) {
            QJsonArray output;
            for (qsizetype i = 0; i < markers.size(); ++i) {
                const double start = markers[i].toDouble();
                const double end = i + 1 < markers.size() ? markers[i + 1].toDouble() : duration;
                auto evidence = QJsonObject::fromVariantMap(vocalEvidence(vocalTimeline.summarize(start, end)));
                evidence.insert(QStringLiteral("start"), start);
                evidence.insert(QStringLiteral("end"), end);
                output.append(evidence);
            }
            return output;
        };
        report.insert(QStringLiteral("vocalTimeline"), QJsonObject{
            {QStringLiteral("source"), QString::fromLatin1(vocalTimeline.source)},
            {QStringLiteral("frameFields"), QJsonArray{QStringLiteral("start"), QStringLiteral("end"),
                QStringLiteral("vocalShare"), QStringLiteral("available"), QStringLiteral("active"), QStringLiteral("leakage")}},
            {QStringLiteral("frames"), frames},
            {QStringLiteral("beats"), intervals(beats)},
            {QStringLiteral("bars"), intervals(downbeats)}
        });
    }
#endif
    std::cout << QJsonDocument(report).toJson().constData();
    return 0;
}

} // namespace

int runTool(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("BrockDJ"));
    const auto arguments = app.arguments();
    const bool full = arguments.contains(QStringLiteral("--full"));
    const auto engine = full ? BeatEngine::Full : BeatEngine::Small;
    try {
        if (arguments.contains(QStringLiteral("--beat-this-benchmark"))) return benchmark(arguments, engine);
        if (arguments.contains(QStringLiteral("--structure-analysis"))) return analyzeStructure(arguments, engine);
        testWindows();
        testPostprocessing();
        testFit();
        const auto reference = arguments.indexOf(QStringLiteral("--reference-mel"));
        testFrontend(reference >= 0 ? arguments.value(reference + 1) : QString());
        TestReader reader;
        for (int run = 0; run < 2; ++run) {
            const auto start = Clock::now();
            const auto prediction = analyze(reader, engine, [] { return true; });
            if (!prediction.error.isEmpty()) throw std::runtime_error(prediction.error.toStdString());
            const auto peaks = decode(prediction);
            std::cout << (full ? "final0" : "small0") << " CPU " << runtimeVersion().toStdString()
                      << " run=" << run << " seconds=" << elapsed(start)
                      << " frames=" << prediction.beatLogits.size() << " beats=" << peaks.beats.size()
                      << " downbeats=" << peaks.downbeats.size() << '\n';
            require(prediction.beatLogits.size() == 401 && peaks.beats.size() >= 8 && !peaks.downbeats.empty(),
                    "Inference did not detect the expected beats/downbeats");
        }
        testPublication(engine);
        const auto cancelled = analyze(reader, engine, [] { return false; });
        require(!cancelled.error.isEmpty() && cancelled.beatLogits.empty(), "Cancelled inference returned audio predictions");
    } catch (const std::exception& error) {
        std::cerr << "Beat This: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

} // namespace analysis::beat_this
