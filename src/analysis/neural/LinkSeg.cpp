#include "analysis/neural/LinkSeg.h"
#include "analysis/neural/MonoPcm22050.h"
#include "inference/OnnxRuntimeContext.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <numeric>
#include <thread>

namespace analysis::linkseg {
namespace {

constexpr int rate = MonoPcm22050::sampleRate;
constexpr int hop = 256;
constexpr int fftSize = 1024;
constexpr int melElements = melSize * melSize;
constexpr const char* resources = ":/models/linkseg/";

struct MelWeight { int bin; float value; };
#include "analysis/neural/LinkSegMelWeights.inc"

struct Frontend {
    juce::dsp::FFT fft {10};
    std::array<float, fftSize> hann {};

    Frontend()
    {
        for (int i = 0; i < fftSize; ++i)
            hann[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / fftSize));
    }

    void transform(std::span<const float, windowSamples> pcm,
                   std::span<float, melElements> output) const
    {
        std::array<float, fftSize * 2> data {};
        for (int frame = 0; frame < melSize; ++frame) {
            for (int sample = 0; sample < fftSize; ++sample) {
                int source = frame * hop + sample - fftSize / 2;
                if (source < 0) source = -source;
                if (source >= windowSamples) source = 2 * (windowSamples - 1) - source;
                data[sample] = pcm[source] * hann[sample];
            }
            fft.performFrequencyOnlyForwardTransform(data.data(), true);
            for (int bin = 0; bin <= fftSize / 2; ++bin) data[bin] *= data[bin];
            for (int band = 0; band < melSize; ++band) {
                double power = 0.0;
                for (int i = melOffsets[band]; i < melOffsets[band + 1]; ++i)
                    power += static_cast<double>(melWeights[i].value) * data[melWeights[i].bin];
                output[band * melSize + frame] = static_cast<float>(10 * std::log10(std::max(power, 1e-10)));
            }
        }
    }
};

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("LinkSeg resource could not be opened");
    return file.readAll();
}

Ort::Session& session()
{
    // Access is serialized by the shared worker admission slot.
    static Ort::Session model = [] {
        const auto path = QString::fromLatin1(resources);
        const auto manifest = QJsonDocument::fromJson(readFile(path + QStringLiteral("manifest.json"))).object();
        const auto bytes = readFile(path + QStringLiteral("linkseg_7c.onnx"));
        if (bytes.size() != manifest.value("bytes").toInt()
            || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()
                   != manifest.value("sha256").toString().toLatin1())
            throw std::runtime_error("LinkSeg model checksum or size mismatch");
        const auto labels = manifest.value("classes").toArray();
        if (labels.size() != classCount)
            throw std::runtime_error("Unexpected number of LinkSeg classes");
        for (int c = 0; c < classCount; ++c)
            if (labels[c].toString().compare(QLatin1String(classNames[c]), Qt::CaseInsensitive) != 0)
                throw std::runtime_error("Unexpected LinkSeg class order");
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(1);
        options.SetInterOpNumThreads(1);
        // Pairwise tensors are quadratic. Release their storage between jobs.
        options.DisableCpuMemArena();
        options.DisableMemPattern();
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        Ort::Session loaded(brockdj::inference::environment(), bytes.constData(), bytes.size(), options);
        if (loaded.GetInputCount() != 1 || loaded.GetOutputCount() != 3)
            throw std::runtime_error("Unexpected LinkSeg model interface");
        const auto inputType = loaded.GetInputTypeInfo(0);
        const auto input = inputType.GetTensorTypeAndShapeInfo();
        if (input.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
            || input.GetShape() != std::vector<int64_t>{-1, 1, melSize, melSize})
            throw std::runtime_error("Unexpected LinkSeg input tensor");
        return loaded;
    }();
    return model;
}

std::span<const float> output(const Ort::Value& value, const std::vector<int64_t>& shape)
{
    const auto tensor = value.GetTensorTypeAndShapeInfo();
    if (tensor.GetShape() != shape || tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
        throw std::runtime_error("Unexpected LinkSeg output tensor");
    const std::span values(value.GetTensorData<float>(), tensor.GetElementCount());
    if (!std::ranges::all_of(values, [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("LinkSeg returned non-finite activations");
    return values;
}

std::vector<Ort::Value> runModel(std::span<float> mel, int64_t beats, const std::function<bool()>& cancelled)
{
    const std::array<int64_t, 4> shape {beats, 1, melSize, melSize};
    auto memory = Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeDefault);
    auto input = Ort::Value::CreateTensor<float>(memory, mel.data(), mel.size(), shape.data(), shape.size());
    constexpr std::array inputNames {"mel"};
    constexpr std::array outputNames {"bound", "label", "apred"};
    auto& model = session();
    Ort::RunOptions run;
    std::atomic<bool> finished{false};
    std::thread interrupt([&] {
        while (!finished.load(std::memory_order_relaxed)) {
            if (cancelled()) {
                try { run.SetTerminate(); } catch (const Ort::Exception&) {}
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    });
    const auto joinInterrupt = qScopeGuard([&] {
        finished.store(true, std::memory_order_relaxed);
        interrupt.join();
    });
    return model.Run(run, inputNames.data(), &input, 1, outputNames.data(), outputNames.size());
}

} // namespace

std::vector<double> quantizeBeats(std::span<const double> beats, double duration, std::size_t maxWindows)
{
    if (!std::isfinite(duration) || duration <= 0.0 || duration > 86400.0 || maxWindows < 1)
        return {};
    std::vector<qint64> frames {0};
    for (double beat : beats) {
        if (std::isfinite(beat) && beat >= 0.0 && beat < duration)
            frames.push_back(static_cast<qint64>(std::floor(beat * rate / hop)));
    }
    std::ranges::sort(frames);
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    std::size_t stride = 1;
    while ((frames.size() - 1) / stride + 1 > maxWindows) stride *= 2;
    std::vector<double> times;
    times.reserve((frames.size() - 1) / stride + 1);
    for (std::size_t i = 0; i < frames.size(); i += stride)
        times.push_back(double(frames[i] * hop) / rate);
    return times;
}

void melWindow(std::span<const float, windowSamples> pcm, std::span<float, melElements> output)
{
    Frontend{}.transform(pcm, output);
}

std::vector<Section> decode(std::span<const float> bound, std::span<const float> label,
                            std::span<const double> beats, double duration)
{
    if (beats.size() < 4 || bound.size() != beats.size() - 1 || label.size() != beats.size() * classCount
        || !std::isfinite(duration) || duration <= beats.back())
        return {};
    std::vector<double> mid(bound.size());
    for (std::size_t i = 0; i < mid.size(); ++i)
        mid[i] = std::midpoint(beats[i], beats[i + 1]);

    // The pinned decoder uses eight seconds on each side, strict maxima and
    // asymmetric empty-window defaults. Keep the voting slices half-open.
    std::vector<int> peaks {0};
    const int size = static_cast<int>(mid.size());
    for (int i = 1; i < size - 1; ++i) {
        int left = 0, right = size - 1;
        for (int j = i; j > 0; --j) {
            if (mid[i] - mid[j] > 8.0) { left = j - 1; break; }
        }
        for (int j = i; j < size; ++j) {
            if (mid[j] - mid[i] > 8.0) { right = j - 1; break; }
        }
        const float leftMax = i - 1 > left
            ? *std::max_element(bound.begin() + left + 1, bound.begin() + i) : 0.f;
        const float rightMax = i + 1 < right
            ? *std::max_element(bound.begin() + i + 1, bound.begin() + right) : 10.f;
        if (bound[i] > 0.f && bound[i] > leftMax && bound[i] > rightMax)
            peaks.push_back(i);
    }
    peaks.push_back(size - 1);
    std::vector<Section> sections;
    for (std::size_t i = 1; i < peaks.size(); ++i) {
        Section section;
        section.start = i == 1 ? 0.0 : mid[peaks[i - 1]];
        section.end = i + 1 == peaks.size() ? duration : mid[peaks[i]];
        section.boundaryActivation = i == 1 ? -1.f : bound[peaks[i - 1]];
        section.firstRow = peaks[i - 1];
        section.endRow = peaks[i];
        std::array<int, classCount> counts {};
        for (auto row = section.firstRow; row < section.endRow; ++row) {
            const auto logits = label.subspan(row * classCount, classCount);
            const auto best = std::max_element(logits.begin(), logits.end());
            ++counts[best - logits.begin()];
            std::array<float, classCount> probabilities {};
            for (int c = 0; c < classCount; ++c) {
                section.meanLogits[c] += logits[c];
                probabilities[c] = std::exp(logits[c] - *best);
            }
            const auto sum = std::accumulate(probabilities.begin(), probabilities.end(), 0.f);
            for (int c = 0; c < classCount; ++c) section.meanSoftmax[c] += probabilities[c] / sum;
        }
        const auto rows = static_cast<float>(section.endRow - section.firstRow);
        for (int c = 0; c < classCount; ++c) {
            section.meanLogits[c] /= rows;
            section.meanSoftmax[c] /= rows;
            section.voteShare[c] = counts[c] / rows;
        }
        section.label = static_cast<Label>(std::max_element(counts.begin(), counts.end()) - counts.begin());
        sections.push_back(section);
    }
    return sections;
}

std::vector<float> repeatedRoleLinks(std::span<const float> logits,
                                     std::span<const Section> sections, std::size_t beats)
{
    const auto count = sections.size();
    if (logits.size() != beats * beats * 3) return {};
    std::vector<float> links(count * count);
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            std::size_t agreeing = 0;
            for (int a = sections[i].firstRow; a < sections[i].endRow; ++a) {
                for (int b = sections[j].firstRow; b < sections[j].endRow; ++b) {
                    for (const auto offset : {(a * beats + b) * 3, (b * beats + a) * 3}) {
                        const auto row = logits.subspan(offset, 3);
                        agreeing += row[1] > row[0] && row[1] > row[2];
                    }
                }
            }
            const auto aRows = sections[i].endRow - sections[i].firstRow;
            const auto bRows = sections[j].endRow - sections[j].firstRow;
            if (aRows > 0 && bRows > 0)
                links[i * count + j] = links[j * count + i] = agreeing / (2.f * aRows * bRows);
        }
    }
    return links;
}

Result analyze(juce::AudioFormatReader& reader, std::span<const double> beats, double duration,
               const std::function<bool()>& cooperate, const std::function<bool()>& cancelled,
               const std::function<void(bool, double)>& progress)
{
    try {
        if (!std::isfinite(duration) || duration <= 0 || duration > 86400.0)
            return {{}, QStringLiteral("Unsupported track duration for LinkSeg")};
        auto times = quantizeBeats(beats, duration);
        if (times.size() < 4)
            return {{}, QStringLiteral("LinkSeg requires at least four distinct beat windows")};

        Frontend frontend;
        MonoPcm22050 resampler;
        std::vector<float> mel(times.size() * melElements);
        // Keep only nearby audio in memory. Coalesce overlapping windows and
        // split across beatless passages instead of decoding through the gap.
        constexpr int maxBlock = 10 * rate;
        constexpr int halfWindow = windowSamples / 2;
        for (std::size_t first = 0; first < times.size();) {
            if (!cooperate()) return {{}, QStringLiteral("Cancelled")};
            const auto begin = static_cast<qint64>(std::floor(times[first] * rate)) - halfWindow;
            auto last = first;
            while (last + 1 < times.size()
                   && std::floor(times[last + 1] * rate) + halfWindow - begin <= maxBlock
                   && times[last + 1] - times[last] < windowSamples / double(rate))
                ++last;
            const auto end = static_cast<qint64>(std::floor(times[last] * rate)) + halfWindow;
            const auto pcm = resampler.read(reader, begin, static_cast<int>(end - begin),
                                            MonoPcm22050::Padding::Edge, cooperate);
            for (auto i = first; i <= last; ++i) {
                if (cancelled()) return {{}, QStringLiteral("Cancelled")};
                const auto offset = static_cast<qint64>(std::floor(times[i] * rate)) - halfWindow - begin;
                frontend.transform(std::span<const float, windowSamples>(pcm.data() + offset, windowSamples),
                                   std::span<float, melElements>(mel.data() + i * melElements, melElements));
            }
            first = last + 1;
            if (progress) progress(false, first / double(times.size()));
        }

        if (!cooperate()) return {{}, QStringLiteral("Cancelled")};
        if (progress) progress(true, 0.0);
        brockdj::inference::InferenceSlot slot(false, cancelled);
        if (!slot) return {{}, QStringLiteral("Cancelled")};
        const auto n = static_cast<int64_t>(times.size());
        const auto outputs = runModel(mel, n, cancelled);
        const auto boundaries = output(outputs[0], {n - 1});
        const auto labels = output(outputs[1], {n, classCount});
        const auto links = output(outputs[2], {n, n, 3});
        auto sections = decode(boundaries, labels, times, duration);
        auto repeatedRole = repeatedRoleLinks(links, sections, times.size());
        return {std::move(sections), {}, std::move(repeatedRole)};
    } catch (const std::exception& error) {
        return {{}, QString::fromUtf8(error.what())};
    }
}

namespace {
template<typename T>
std::vector<T> arrayValues(const QJsonArray& list)
{
    std::vector<T> result;
    result.reserve(list.size());
    for (const auto& value : list) result.push_back(static_cast<T>(value.toDouble()));
    return result;
}

class SmokeAudio final : public juce::AudioFormatReader {
public:
    SmokeAudio() : AudioFormatReader(nullptr, "synthetic LinkSeg input")
    {
        numChannels = 1;
        sampleRate = rate;
        lengthInSamples = rate * 8;
        usesFloatingPointData = true;
    }

    bool readSamples(int* const* dest, int channels, int offset,
                     juce::int64 start, int count) override
    {
        for (int channel = 0; channel < channels; ++channel) {
            if (!dest[channel]) continue;
            auto* values = reinterpret_cast<float*>(dest[channel]) + offset;
            for (int i = 0; i < count; ++i) {
                const double time = double(start + i) / rate;
                values[i] = start + i < lengthInSamples
                    ? static_cast<float>(0.15 * std::sin(2 * std::numbers::pi * 220 * time)) : 0.f;
            }
        }
        return true;
    }
};
}

int smokeTest(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto fixtureDir = qEnvironmentVariable("BROCKDJ_LINKSEG_FIXTURES");
        if (!fixtureDir.isEmpty()) {
            const auto fixture = [&](const char* name) {
                return QJsonDocument::fromJson(readFile(fixtureDir + '/' + QString::fromLatin1(name))).object();
            };
            const auto windows = fixture("linkseg-windows-golden.json");
            const auto beats = arrayValues<double>(windows.value("rawBeats").toArray());
            const auto expected = arrayValues<double>(windows.value("expectedBeatTimes").toArray());
            const auto actual = quantizeBeats(beats, windows.value("waveLen").toDouble() / rate, 1500);
            if (actual.size() != expected.size()
                || !std::ranges::equal(actual, expected, [](double a, double b) { return std::abs(a - b) < 1e-9; }))
                throw std::runtime_error("LinkSeg beat quantization differs from the reference");
            const auto centers = arrayValues<double>(windows.value("expectedBf1").toArray());
            if (!std::ranges::equal(actual, centers, [](double seconds, double center) {
                    return std::floor(seconds * rate) == center;
                }))
                throw std::runtime_error("LinkSeg window sample alignment differs from the reference");
            const auto mel = fixture("linkseg-mel-golden.json");
            const auto pcm = arrayValues<float>(mel.value("window").toArray());
            const auto reference = arrayValues<float>(mel.value("expectedMel").toArray());
            std::array<float, melElements> values {};
            if (pcm.size() != windowSamples || reference.size() != melElements)
                throw std::runtime_error("Invalid LinkSeg mel fixture");
            melWindow(std::span<const float, windowSamples>(pcm.data(), windowSamples), values);
            float maxDb = 0.f;
            for (int i = 0; i < melElements; ++i) maxDb = std::max(maxDb, std::abs(values[i] - reference[i]));
            std::cout << "LinkSeg max mel error " << maxDb << " dB\n";
            if (maxDb > 0.005f) throw std::runtime_error("LinkSeg mel frontend differs from reference");
            const auto logits = fixture("linkseg-logits-golden.json");
            constexpr int64_t windowsCount = 8;
            std::vector<float> input;
            input.reserve(windowsCount * melElements);
            for (int i = 0; i < windowsCount; ++i)
                for (auto v : values)
                    input.push_back(v - 2.f * i);
            const auto active = [] { return false; };
            const brockdj::inference::InferenceSlot slot(false, active);
            if (!slot) throw std::runtime_error("LinkSeg test could not acquire inference slot");
            const auto outputs = runModel(input, windowsCount, active);
            const auto compare = [&](std::span<const float> actual, const char* name) {
                const auto expected = arrayValues<float>(logits.value(QLatin1String(name)).toArray());
                if (actual.size() != expected.size()
                    || !std::ranges::equal(actual, expected, [](float a, float b) { return std::abs(a - b) < 0.002f; }))
                    throw std::runtime_error(std::string("LinkSeg CPU activations differ from reference: ") + name);
            };
            compare(output(outputs[0], {windowsCount - 1}), "bound");
            compare(output(outputs[1], {windowsCount, classCount}), "label");
            compare(output(outputs[2], {windowsCount, windowsCount, 3}), "apred");
            const auto decoder = fixture("linkseg-decode-golden.json");
            const auto decoded = decode(arrayValues<float>(decoder.value("bound").toArray()),
                arrayValues<float>(decoder.value("label").toArray()),
                arrayValues<double>(decoder.value("beatTimes").toArray()), decoder.value("duration").toDouble());
            const auto truth = decoder.value("expected").toObject();
            const auto labels = truth.value("labels").toArray();
            const auto times = truth.value("times").toArray();
            constexpr std::array names {"silence", "verse", "chorus", "intro", "outro", "inst", "bridge"};
            if (decoded.size() != static_cast<std::size_t>(labels.size()) || times.size() != labels.size() + 1)
                throw std::runtime_error("LinkSeg decoder section count differs from reference");
            for (std::size_t i = 0; i < decoded.size(); ++i) {
                if (std::abs(decoded[i].start - times[i].toDouble()) > 1e-6
                    || std::abs(decoded[i].end - times[i + 1].toDouble()) > 1e-6
                    || labels[i].toString() != QLatin1String(names[decoded[i].label]))
                    throw std::runtime_error("LinkSeg decoded section differs from reference");
            }
        }
        SmokeAudio reader;
        std::array<Section, 2> pieces {};
        pieces[0].endRow = pieces[1].firstRow = 2;
        pieces[1].endRow = 4;
        std::array<float, 4 * 4 * 3> pairwise {};
        for (int a = 0; a < 4; ++a) {
            for (int b = 0; b < 4; ++b) {
                const int linkClass = a / 2 == b / 2 ? 2 : a < b ? 1 : 0;
                pairwise[(a * 4 + b) * 3 + linkClass] = 1.f;
            }
        }
        if (repeatedRoleLinks(pairwise, pieces, 4) != std::vector<float>{0.f, .5f, .5f, 0.f})
            throw std::runtime_error("LinkSeg repetition extraction must use class 1 across both directions");

        std::vector<double> longBeats(7200);
        std::iota(longBeats.begin(), longBeats.end(), 0.0);
        const auto longWindows = quantizeBeats(longBeats, 7200);
        if (longWindows.empty() || longWindows.size() > productionWindowLimit
            || longWindows.front() != 0.0 || longWindows.back() < 7183.0)
            throw std::runtime_error("LinkSeg long track window limit lost timeline coverage");
        std::array<double, 16> beats {};
        for (int i = 0; i < 16; ++i) beats[i] = i * 0.5;
        auto result = analyze(reader, beats, 8.0, [] { return true; }, [] { return false; });
        if (!result.error.isEmpty()) throw std::runtime_error(result.error.toStdString());
        if (result.sections.empty() || result.sections.front().start != 0.0 || result.sections.back().end != 8.0)
            throw std::runtime_error("LinkSeg CPU result does not cover the track");
        std::cout << "LinkSeg CPU inference passed (" << result.sections.size() << " sections)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

} // namespace analysis::linkseg
