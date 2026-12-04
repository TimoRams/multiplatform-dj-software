#include "analysis/neural/BeatThis.h"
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
#include <mutex>
#include <numbers>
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

struct Frontend {
    juce::dsp::FFT fft {10};
    std::array<float, fftSize> hann {};
    std::array<std::vector<std::pair<int, float>>, melBands> filters;
    double kernelRatio = 0.0;
    int radius = 0;
    std::vector<float> kernels;
    static constexpr int phases = 512;

    Frontend()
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

    std::vector<float> features(juce::AudioFormatReader& reader, int first, int count,
                                const std::function<bool()>& cooperate = {})
    {
        const double ratio = reader.sampleRate / rate;
        const auto length = static_cast<qint64>(std::llround(reader.lengthInSamples / ratio));
        if (length <= 0 || count <= 0) throw std::runtime_error("Empty audio");
        const auto reflected = [length](qint64 sample) {
            if (length == 1) return qint64{0};
            const auto period = 2 * (length - 1);
            sample = (sample % period + period) % period;
            return std::min(sample, period - sample);
        };

        // Absolute resampling coordinates make overlapping segments identical.
        // Each read contains the full support of the symmetric low-pass filter.
        const qint64 begin = qint64(first) * hop - fftSize / 2;
        const int samples = (count - 1) * hop + fftSize;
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
                const auto index = reflected(begin + i);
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
            if (!reader.read(pointers.data(), static_cast<int>(pointers.size()), sourceStart, sourceCount))
                throw std::runtime_error("Cannot decode Beat This audio");
            auto& mono = channels.front();
            if (channels.size() > 1) {
                for (int i = 0; i < sourceCount; ++i) {
                    double sum = 0.0;
                    for (const auto& channel : channels) sum += channel[i];
                    mono[i] = static_cast<float>(sum / channels.size());
                }
            }
            for (int i = block; i < end; ++i) {
                const double position = reflected(begin + i) * ratio;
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
        std::vector<float> result(static_cast<std::size_t>(count) * melBands);
        std::array<float, fftSize * 2> data {};
        for (int frame = 0; frame < count; ++frame) {
            for (int i = 0; i < fftSize; ++i) data[i] = pcm[frame * hop + i] * hann[i];
            fft.performFrequencyOnlyForwardTransform(data.data(), true);
            for (int band = 0; band < melBands; ++band) {
                float value = 0;
                for (const auto& [bin, weight] : filters[band]) value += weight * data[bin];
                result[frame * melBands + band] = std::log1p(1000.f * value);
            }
        }
        return result;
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
        options.SetIntraOpNumThreads(1);
        options.SetInterOpNumThreads(1);
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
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
    Peaks peaks {peakFrames(prediction.beatLogits), peakFrames(prediction.downbeatLogits)};
    for (auto& downbeat : peaks.downbeats) {
        if (peaks.beats.empty()) break;
        auto beat = std::lower_bound(peaks.beats.begin(), peaks.beats.end(), downbeat);
        if (beat != peaks.beats.begin() && (beat == peaks.beats.end()
            || downbeat - *std::prev(beat) <= *beat - downbeat)) --beat;
        downbeat = *beat;
    }
    peaks.downbeats.erase(std::unique(peaks.downbeats.begin(), peaks.downbeats.end()), peaks.downbeats.end());
    for (auto& seconds : peaks.beats) seconds /= framesPerSecond;
    for (auto& seconds : peaks.downbeats) seconds /= framesPerSecond;
    return peaks;
}

std::vector<float> extractFeatures(juce::AudioFormatReader& reader, int firstFrame, int count)
{
    return Frontend{}.features(reader, firstFrame, count);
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
        std::vector<float> input;
        input.reserve(windowFrames * melBands);
        int published = 0;
        for (const auto chunk : chunks) {
            if (!cooperate()) throw std::runtime_error("cancelled");
            const auto update = [&](WindowStage stage) {
                if (status) status(stage, result.windows + 1, static_cast<int>(chunks.size()));
            };
            update(WindowStage::Features);
            input.assign(chunk.frames * melBands, 0.0f);
            const int first = std::max(0, chunk.start);
            const int last = std::min(total, chunk.start + chunk.frames);
            const auto frontendStart = std::chrono::steady_clock::now();
            const auto melFrames = frontend.features(reader, first, last - first, cooperate);
            result.frontendSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - frontendStart).count();
            std::copy(melFrames.begin(), melFrames.end(), input.begin() + (first - chunk.start) * melBands);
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
                auto tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape.data(), shape.size());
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
