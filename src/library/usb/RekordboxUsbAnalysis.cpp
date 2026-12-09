#include "RekordboxUsbWriterInternal.h"

#include "audio/formats/AudioFormats.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace rekordbox::usb {
namespace {

constexpr int framesPerSecond = 150;
constexpr quint32 noLoop = 0xffffffff;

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

QByteArray section(const char* type, const QByteArray& header, const QByteArray& payload)
{
    QByteArray result(type, 4);
    appendBig(result, quint32(12 + header.size()));
    appendBig(result, quint32(12 + header.size() + payload.size()));
    return result + header + payload;
}

QByteArray words(std::initializer_list<quint32> values)
{
    QByteArray data;
    for (const auto value : values)
        appendBig(data, value);
    return data;
}

QByteArray utf16(const QString& text)
{
    QByteArray data;
    data.reserve((text.size() + 1) * 2);
    for (const auto unit : text)
        appendBig(data, quint16(unit.unicode()));
    appendBig(data, quint16(0));
    return data;
}

QByteArray cueSection(const QList<Cue>& cues, bool hot, bool extended)
{
    QByteArray entries;
    quint16 count = 0;
    for (const auto& cue : cues) {
        if ((cue.slot > 0) != hot)
            continue;
        ++count;
        if (extended) {
            const auto comment = cue.name.isEmpty() ? QByteArray() : utf16(cue.name);
            auto entry = QByteArray("PCP2") + words({16, quint32(88 + comment.size()), cue.slot});
            entry += char(cue.loop ? 2 : 1);
            entry += char(0);
            appendBig(entry, quint16(1000));
            entry += words({cue.start, cue.loop ? cue.end : noLoop});
            entry += QByteArray(12, '\0');
            bigEndian(entry, 28, quint16(1));
            entry[28] = char(cue.slot == 0 ? cue.colorIndex : 0);
            entry += words({quint32(comment.size())});
            entry += comment;
            entry += char(cue.colorIndex);
            entry += char(cue.rgb >> 16);
            entry += char(cue.rgb >> 8);
            entry += char(cue.rgb);
            entry += QByteArray(40, '\0');
            entries += entry;
        } else {
            auto entry = QByteArray("PCPT") + words({28, 56, cue.slot, 1, 0x00010000, 0xffffffff});
            appendBig(entry, quint16(cue.loop ? 0x0200 : 0x0100));
            appendBig(entry, quint16(1000));
            entry += words({cue.start, cue.loop ? cue.end : noLoop});
            entries += entry + QByteArray(16, '\0');
        }
    }
    if (extended)
        return section("PCO2", words({quint32(hot), quint32(count) << 16}), entries);
    return section("PCOB", words({quint32(hot), count, hot || count == 0 ? 0xffffffffu : 0u}), entries);
}

struct Beat {
    quint16 bar;
    quint16 tempo;
    quint32 time;
};

QList<Beat> beatsFor(const Track& track)
{
    const auto& source = *track.source;
    const auto grid = source.beats.isEmpty()
        ? brockdj::library::expandRekordboxBeats(source.tempos, track.durationMs / 1000.0) : source.beats;
    QList<Beat> beats;
    for (const auto& beat : grid) {
        if (!std::isfinite(beat.positionSec) || beat.positionSec < 0
            || beat.positionSec * 1000 > track.durationMs || !std::isfinite(beat.bpm)
            || beat.bpm < 0.01 || beat.bpm > 655.35)
            continue;
        beats.append({quint16(std::clamp(beat.beatInBar, 1, 4)), quint16(qRound(beat.bpm * 100)),
                      quint32(std::llround(beat.positionSec * 1000))});
    }
    std::stable_sort(beats.begin(), beats.end(), [](const Beat& a, const Beat& b) { return a.time < b.time; });
    return beats;
}

QByteArray beatSection(const QList<Beat>& beats)
{
    QByteArray payload;
    for (const auto& beat : beats) {
        appendBig(payload, beat.bar);
        appendBig(payload, beat.tempo);
        appendBig(payload, beat.time);
    }
    return section("PQTZ", words({0, 0x00080000, quint32(beats.size())}), payload);
}

QByteArray extendedBeatSection(const QList<Beat>& beats)
{
    QByteArray header = words({0, 0x01000002, 0});
    for (const auto& anchor : {beats.isEmpty() ? Beat{} : beats.first(), beats.isEmpty() ? Beat{} : beats.last()}) {
        appendBig(header, anchor.bar);
        appendBig(header, anchor.tempo);
        appendBig(header, anchor.time);
    }
    header += words({quint32(beats.size()), 0, 0, 0});
    QByteArray payload;
    for (const auto& beat : beats) {
        payload += char(beat.bar);
        payload += char(0);
    }
    return section("PQT2", header, payload);
}
QByteArray analysisFile(const QByteArray& chunks)
{
    return QByteArray("PMAI") + words({28, quint32(28 + chunks.size()), 1, 0x00010000, 0x00010000, 0}) + chunks;
}

struct Waveforms {
    QByteArray preview, tiny, mono, rgb, rgbOverview, bands, bandOverview;
};

int level(float value, int maximum)
{
    return qRound(std::clamp(value, 0.0f, 1.0f) * maximum);
}

QList<Peak> overview(const QList<Peak>& input, int columns)
{
    QList<Peak> result(columns);
    for (int column = 0; column < columns; ++column) {
        const auto start = column * input.size() / columns;
        const auto end = std::max(start + 1, (column + 1) * input.size() / columns);
        for (auto index = start; index < end; ++index)
            result[column].merge(input.at(index));
    }
    return result;
}

Waveforms encodeWaveforms(const QList<Peak>& frames)
{
    Waveforms waves;
    for (const auto& peak : overview(frames, 400))
        waves.preview += char(0xe0 | level(peak.full, 31));
    for (const auto& peak : overview(frames, 100))
        waves.tiny += char(level(peak.full, 15));
    for (const auto& peak : frames) {
        const auto height = level(peak.full, 31);
        waves.mono += char(0xe0 | height);
        const auto spectrum = std::max({peak.low, peak.mid, peak.high, 0.00001f});
        appendBig(waves.rgb, quint16(level(peak.low / spectrum, 7) << 13
            | level(peak.mid / spectrum, 7) << 10 | level(peak.high / spectrum, 7) << 7 | height << 2));
        waves.bands += char(level(peak.low, 127));
        waves.bands += char(level(peak.mid, 127));
        waves.bands += char(level(peak.high, 127));
    }
    for (const auto& peak : overview(frames, 1200)) {
        const auto low = char(level(peak.low, 127));
        const auto mid = char(level(peak.mid, 127));
        const auto high = char(level(peak.high, 127));
        const auto full = char(level(peak.full, 127));
        const char rgbOverview[]{full, full, high, high, mid, low};
        waves.rgbOverview.append(rgbOverview, sizeof(rgbOverview));
        const char bandOverview[]{low, mid, high};
        waves.bandOverview.append(bandOverview, sizeof(bandOverview));
    }
    return waves;
}

QList<Peak> readWaveform(juce::AudioFormatReader& reader)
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

} // namespace

QString writeAnalysis(const QDir& root, Track& track)
{
    juce::AudioFormatManager formats;
    brockdj::audio::registerAudioFormats(formats);
    const auto path = root.filePath(track.audioPath.mid(1));
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(
        juce::File(juce::String::fromUTF8(path.toUtf8().constData()))));
    if (!reader || !std::isfinite(reader->sampleRate) || reader->sampleRate < 1
        || reader->lengthInSamples <= 0 || reader->numChannels == 0)
        return QStringLiteral("Die Audiodatei konnte nicht analysiert werden.");
    const auto durationMs = 1000.0 * reader->lengthInSamples / reader->sampleRate;
    if (durationMs > 65535000)
        return QStringLiteral("Die Audiodatei ist für die Player-Library zu lang.");

    track.durationMs = quint32(std::llround(durationMs));
    track.sampleRate = quint32(reader->sampleRate);
    track.bitDepth = quint16(reader->bitsPerSample);
    track.bitrate = track.source->bitrateKbps > 0 ? quint32(track.source->bitrateKbps)
        : quint32(std::min(double(std::numeric_limits<quint32>::max()), track.fileSize * 8.0 / durationMs));
    const auto frames = readWaveform(*reader);
    if (frames.isEmpty())
        return QStringLiteral("Die Waveform konnte nicht gelesen werden.");

    const auto beats = beatsFor(track);
    const auto waves = encodeWaveforms(frames);
    const auto audioName = utf16(track.audioPath);
    const auto ppth = section("PPTH", words({quint32(audioName.size())}), audioName);
    const auto dat = ppth + section("PVBR", words({0}), QByteArray(1604, '\0')) + beatSection(beats)
        + section("PWAV", words({400, 0x00010000}), waves.preview)
        + section("PWV2", words({100, 0x00010000}), waves.tiny)
        + cueSection(track.cues, true, false) + cueSection(track.cues, false, false);
    const auto count = quint32(frames.size());
    const auto ext = ppth + section("PWV3", words({1, count, 0x00960000}), waves.mono)
        + cueSection({}, true, false) + cueSection({}, false, false)
        + cueSection(track.cues, true, true) + cueSection(track.cues, false, true)
        + extendedBeatSection(beats)
        + section("PWV5", words({2, count, 0x00960305}), waves.rgb)
        + section("PWV4", words({6, 1200, 0}), waves.rgbOverview)
        + section("PVB2", QByteArray(20, '\0'), QByteArray(8000, '\0'));
    const auto bands = ppth + section("PWV7", words({3, count, 0x00960000}), waves.bands)
        + section("PWV6", words({3, 1200}), waves.bandOverview)
        + section("PWVC", QByteArray(2, '\0'), QByteArray::fromHex("000100010001"));

    const auto analysisPath = root.filePath(track.analysisPath.mid(1));
    if (!QDir().mkpath(QFileInfo(analysisPath).absolutePath()))
        return QStringLiteral("Der Analyseordner konnte nicht angelegt werden.");
    const auto stem = analysisPath.chopped(3);
    for (const auto& entry : {std::pair{"DAT", &dat}, std::pair{"EXT", &ext}, std::pair{"2EX", &bands}}) {
        if (const auto error = writeFile(stem + QString::fromLatin1(entry.first), analysisFile(*entry.second));
            !error.isEmpty())
            return error;
    }
    return {};
}

} // namespace rekordbox::usb
