#include "analysis/neural/BeatThis.h"
#include "analysis/neural/MonoPcm22050.h"
#include "inference/OnnxRuntimeContext.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <span>
#include <stdexcept>

namespace analysis::beat_this {
namespace {

constexpr int rate = 22050, hop = 441, fftSize = 1024;
constexpr auto smallName = "beat_this_small0.onnx";
constexpr auto fullName = "beat_this_final0.onnx";
constexpr auto smallHash = "53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a";
constexpr auto maxFrames = framesPerSecond * 60 * 60 * 24;

double mel(double hz)
{
    return hz < 1000.0 ? hz * 0.015 : 15.0 + std::log(hz / 1000.0) / (std::log(6.4) / 27.0);
}

double hz(double melValue)
{
    return melValue < 15.0 ? melValue / 0.015 : 1000.0 * std::exp((melValue - 15.0) * (std::log(6.4) / 27.0));
}

struct MelKernels {
    std::array<float, fftSize> hann {};
    std::array<std::vector<std::pair<int, float>>, melBands> filters;

    MelKernels()
    {
        for (int i = 0; i < fftSize; ++i)
            hann[i] = static_cast<float>((0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / fftSize))
                                       / std::sqrt(fftSize));
        std::array<double, melBands + 2> edges {};
        for (int i = 0; i < melBands + 2; ++i)
            edges[i] = hz(std::lerp(mel(30), mel(11000), static_cast<double>(i) / (melBands + 1)));
        for (int band = 0; band < melBands; ++band) {
            for (int bin = 0; bin <= fftSize / 2; ++bin) {
                const double frequency = static_cast<double>(bin * rate) / fftSize;
                const double weight = std::min((frequency - edges[band]) / (edges[band + 1] - edges[band]),
                    (edges[band + 2] - frequency) / (edges[band + 2] - edges[band + 1]));
                if (weight > 0) filters[band].emplace_back(bin, static_cast<float>(weight));
            }
        }
    }

};

struct Frontend {
    juce::dsp::FFT fft {10};
    MonoPcm22050 pcmReader;

    void features(juce::AudioFormatReader& reader, int first, int count, std::span<float> result,
                  const std::function<bool()>& cooperate = {})
    {
        if (count == 0)
            return;
        static const MelKernels kernels;
        const qint64 begin = qint64(first) * hop - fftSize / 2;
        const int samples = (count - 1) * hop + fftSize;
        const auto pcm = pcmReader.read(reader, begin, samples, MonoPcm22050::Padding::Reflect, cooperate);
        std::array<float, fftSize * 2> data {};
        for (int frame = 0; frame < count; ++frame) {
            for (int i = 0; i < fftSize; ++i) data[i] = pcm[frame * hop + i] * kernels.hann[i];
            fft.performFrequencyOnlyForwardTransform(data.data(), true);
            for (int band = 0; band < melBands; ++band) {
                float value = 0;
                for (const auto& [bin, weight] : kernels.filters[band]) value += weight * data[bin];
                result[frame * melBands + band] = std::log1p(1000.f * value);
            }
        }
    }
};

struct Session {
    Ort::Session model {nullptr};
    QString path;
    QDateTime modified;
    std::string input;
    std::array<std::string, 2> output;

    void load(const QString& modelFile, bool full)
    {
        const QFileInfo info(modelFile);
        if (model && modelFile == path && info.lastModified() == modified
            && info.size() == (full ? fullBytes : 10555642)) return;
        const auto modelError = [](const char* reason) {
            return std::runtime_error(QCoreApplication::translate("TrackAnalysis", reason).toStdString());
        };
        if (!info.isFile())
            throw modelError(full ? "Full-Modell fehlt. Installation unter Einstellungen → Track Analysis."
                                  : "Small-Modell fehlt im Anwendungspaket.");
        QFile file(modelFile);
        if (!file.open(QIODevice::ReadOnly))
            throw modelError("Modelldatei konnte nicht geöffnet werden.");
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (info.size() != (full ? fullBytes : 10555642) || !hash.addData(&file)
            || hash.result().toHex() != (full ? fullHash() : smallHash))
            throw modelError("Größe oder Prüfsumme der Modelldatei stimmt nicht.");
        file.close();

        Ort::SessionOptions options;
        brockdj::inference::configureAnalysisThreads(options);
#if defined(_WIN32)
        const auto nativePath = modelFile.toStdWString();
#else
        const auto nativePath = QFile::encodeName(modelFile);
#endif
#if defined(_WIN32)
        Ort::Session next(brockdj::inference::environment(), nativePath.c_str(), options);
#else
        Ort::Session next(brockdj::inference::environment(), nativePath.constData(), options);
#endif
        Ort::AllocatorWithDefaultOptions allocator;
        if (next.GetInputCount() != 1 || next.GetOutputCount() != 2)
            throw std::runtime_error("Unexpected Beat This model interface");
        const auto typeInfo = next.GetInputTypeInfo(0);
        const auto tensor = typeInfo.GetTensorTypeAndShapeInfo();
        const auto shape = tensor.GetShape();
        if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 3
            || (shape[0] != 1 && shape[0] != -1) || shape[1] != -1 || shape[2] != melBands)
            throw std::runtime_error("Beat This expects a dynamic FP32 mel tensor");
        std::array<std::string, 2> names;
        for (std::size_t i = 0; i < 2; ++i) {
            std::string name = next.GetOutputNameAllocated(i, allocator).get();
            if (name.starts_with("downbeat")) names[1] = std::move(name);
            else if (name.starts_with("beat")) names[0] = std::move(name);
        }
        if (names[0].empty() || names[1].empty())
            throw std::runtime_error("Beat This logit outputs not found");
        input = next.GetInputNameAllocated(0, allocator).get();
        output = std::move(names);
        model = std::move(next);
        path = modelFile;
        modified = info.lastModified();
    }
};

std::vector<double> peakFrames(const std::vector<float>& logits)
{
    std::vector<double> peaks;
    int adjacent = 1;
    for (int i = 0; i < static_cast<int>(logits.size()); ++i) {
        const auto from = logits.begin() + std::max(0, i - 3);
        const auto to = logits.begin() + std::min(static_cast<int>(logits.size()), i + 4);
        if (!(logits[i] > 0.f) || logits[i] != *std::max_element(from, to)) continue;
        if (!peaks.empty() && i - peaks.back() <= 1.0)
            peaks.back() += (i - peaks.back()) / ++adjacent;
        else {
            peaks.push_back(i);
            adjacent = 1;
        }
    }
    return peaks;
}

} // namespace

QString modelPath(BeatEngine engine)
{
    const auto executable = QCoreApplication::applicationDirPath();
    if (engine == BeatEngine::Full) {
        const auto overridePath = qEnvironmentVariable("BROCKDJ_BEAT_THIS_FULL_PATH");
        return overridePath.isEmpty() ? installedFullPath() : overridePath;
    }
    const auto overridePath = qEnvironmentVariable("BROCKDJ_BEAT_THIS_SMALL_PATH");
    if (!overridePath.isEmpty()) return overridePath;
    const auto alongside = QDir(executable).filePath(QStringLiteral("models/beat_this/") + QLatin1String(smallName));
    if (QFileInfo::exists(alongside)) return alongside;
#if defined(Q_OS_MACOS)
    return QDir(executable).absoluteFilePath(QStringLiteral("../Resources/models/beat_this/") + QLatin1String(smallName));
#else
    return QDir(executable).absoluteFilePath(QStringLiteral("../share/brockdj/models/beat_this/") + QLatin1String(smallName));
#endif
}

bool available() { return QFileInfo(modelPath(BeatEngine::Small)).size() == 10555642; }
QString installedFullPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("models/beat_this/") + QLatin1String(fullName));
}

bool fullInstalled() { return QFileInfo(installedFullPath()).size() == fullBytes; }
const char* fullUrl()
{
    return "https://huggingface.co/nilsbc/beat-this-onnx/resolve/0d66b58ee1b3b42ec5e82334949626295f3ed82b/beat_this_final0.onnx";
}
const char* fullHash() { return "a7e2c68b27f9db6a73416017f784ea8551a01373f4955a98db018827760c4a14"; }

std::vector<Window> windows(int frames)
{
    std::vector<Window> result;
    constexpr int stride = windowFrames - 2 * borderFrames;
    for (int start = -borderFrames; start < frames - borderFrames; start += stride)
        result.push_back({start, std::min(windowFrames, frames - start + borderFrames)});
    if (frames > stride) result.back() = {frames - (windowFrames - borderFrames), windowFrames};
    return result;
}

Peaks decode(const Prediction& prediction)
{
    if (prediction.beatLogits.size() != prediction.downbeatLogits.size()) return {};
    Peaks peaks {peakFrames(prediction.beatLogits), {}};
    if (peaks.beats.empty()) return {};
    constexpr double maxAssociationFrames = .080 * framesPerSecond;
    for (const auto downbeat : peakFrames(prediction.downbeatLogits)) {
        auto beat = std::lower_bound(peaks.beats.begin(), peaks.beats.end(), downbeat);
        if (beat != peaks.beats.begin() && (beat == peaks.beats.end()
            || downbeat - *std::prev(beat) <= *beat - downbeat)) --beat;
        // An isolated off-beat activation must not cast a vote for bar phase.
        if (beat != peaks.beats.end() && std::abs(downbeat - *beat) <= maxAssociationFrames
            && (peaks.downbeats.empty() || peaks.downbeats.back() != *beat))
            peaks.downbeats.push_back(*beat);
    }
    for (auto& seconds : peaks.beats) seconds /= framesPerSecond;
    for (auto& seconds : peaks.downbeats) seconds /= framesPerSecond;
    return peaks;
}

std::vector<float> extractFeatures(juce::AudioFormatReader& reader, int firstFrame, int count)
{
    if (count <= 0)
        return {};
    std::vector<float> result(static_cast<std::size_t>(count) * melBands);
    Frontend{}.features(reader, firstFrame, count, result);
    return result;
}

Prediction analyze(juce::AudioFormatReader& reader, BeatEngine engine,
                   const std::function<bool()>& cooperate,
                   const std::function<void(double)>& progress,
                   const std::function<bool()>& cancelled, const WindowStatus& status)
{
    Prediction result;
    try {
        if (reader.numChannels == 0 || reader.numChannels > 64 || !std::isfinite(reader.sampleRate)
            || reader.sampleRate < 1000 || reader.sampleRate > 768000
            || reader.lengthInSamples <= 0 || reader.lengthInSamples / reader.sampleRate > 86400)
            throw std::runtime_error("Unsupported Beat This audio dimensions");
        const auto samples = std::llround(reader.lengthInSamples * (rate / reader.sampleRate));
        const int total = std::min(maxFrames, static_cast<int>(samples / hop + 1));
        const auto chunks = windows(total);
        result.resampledSamples = samples;
        result.beatLogits.resize(total);
        result.downbeatLogits.resize(total);
        Frontend frontend;
        (void)brockdj::inference::environment();
        static std::array<Session, 2> sessions;
        auto& session = sessions[engine == BeatEngine::Full ? 1 : 0];
        const auto path = modelPath(engine);
        std::vector<float> input(windowFrames * melBands);
        int previousStart = 0;
        int previousEnd = 0;
        int published = 0;
        for (const auto chunk : chunks) {
            if (!cooperate()) throw std::runtime_error("cancelled");
            const auto update = [&](WindowStage stage) {
                if (status) status(stage, result.windows + 1, static_cast<int>(chunks.size()));
            };
            update(WindowStage::Features);
            const int first = std::max(0, chunk.start);
            const int last = std::min(total, chunk.start + chunk.frames);
            const auto frontendStart = std::chrono::steady_clock::now();
            const auto inputSize = static_cast<std::size_t>(chunk.frames) * melBands;
            const auto offset = static_cast<std::size_t>(first - chunk.start) * melBands;
            const int sharedFrames = std::max(0, std::min(last, previousEnd) - first);
            const auto sharedSize = static_cast<std::size_t>(sharedFrames) * melBands;
            // Move the previous window's overlap before clearing this window's padding.
            if (sharedFrames > 0)
                std::memmove(input.data() + offset, input.data() + (first - previousStart) * melBands,
                             sharedSize * sizeof(float));
            const auto featureSize = static_cast<std::size_t>(last - first) * melBands;
            std::fill_n(input.begin(), offset, 0.0f);
            std::fill(input.begin() + offset + featureSize, input.begin() + inputSize, 0.0f);
            frontend.features(reader, first + sharedFrames, last - first - sharedFrames,
                              std::span(input).subspan(offset + sharedSize, featureSize - sharedSize), cooperate);
            previousStart = chunk.start;
            previousEnd = last;
            result.frontendSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - frontendStart).count();
            if (!cooperate()) throw std::runtime_error("cancelled");
            {
                update(WindowStage::Waiting);
                brockdj::inference::InferenceSlot slot(false, [&] { return cancelled && cancelled(); });
                if (!slot) throw std::runtime_error("cancelled");
                const auto inferenceStart = std::chrono::steady_clock::now();
                if (result.windows == 0) update(WindowStage::Model);
                session.load(path, engine == BeatEngine::Full);
                const std::array<int64_t, 3> shape {1, chunk.frames, melBands};
                const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
                auto tensor = Ort::Value::CreateTensor<float>(memory, input.data(), inputSize, shape.data(), shape.size());
                const char* in[] {session.input.c_str()};
                const char* out[] {session.output[0].c_str(), session.output[1].c_str()};
                Ort::RunOptions runOptions;
                // Release oversized attention buffers before yielding the shared inference slot.
                runOptions.AddConfigEntry("memory.enable_memory_arena_shrinkage", "cpu:0");
                update(WindowStage::Inference);
                auto outputs = session.model.Run(runOptions, in, &tensor, 1, out, 2);
                const int start = std::max(published, chunk.start + borderFrames);
                const int end = std::min(total, chunk.start + chunk.frames - borderFrames);
                for (int channel = 0; channel < 2; ++channel) {
                    auto& logits = channel == 0 ? result.beatLogits : result.downbeatLogits;
                    const auto type = outputs[channel].GetTensorTypeAndShapeInfo();
                    const auto outputShape = type.GetShape();
                    if (type.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
                        || outputShape.size() != 2 || outputShape[0] != 1 || outputShape[1] != chunk.frames)
                        throw std::runtime_error("Invalid Beat This output shape");
                    const auto* data = outputs[channel].GetTensorData<float>();
                    if (!std::all_of(data, data + chunk.frames, [](float value) { return std::isfinite(value); }))
                        throw std::runtime_error("Invalid Beat This output values");
                    std::copy(data + start - chunk.start, data + end - chunk.start, logits.begin() + start);
                }
                published = end;
                result.inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - inferenceStart).count();
            }
            ++result.windows;
            if (progress) progress(double(published) / total);
        }
        if (published != total || !cooperate()) throw std::runtime_error("Incomplete Beat This inference");
    } catch (const std::exception& e) {
        result = {};
        result.error = QString::fromUtf8(e.what());
    }
    return result;
}

QString runtimeVersion()
{
    return QString::fromStdString(Ort::GetVersionString());
}

namespace {
std::mutex diagnosticsMutex;
QVariantMap diagnosticsSnapshot;
}

QVariantMap lastDiagnostics()
{
    const std::lock_guard lock(diagnosticsMutex);
    return diagnosticsSnapshot;
}

void publishDiagnostics(QVariantMap diagnostics)
{
    const std::lock_guard lock(diagnosticsMutex);
    diagnosticsSnapshot = std::move(diagnostics);
}

} // namespace analysis::beat_this
