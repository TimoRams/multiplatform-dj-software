#include "analysis/internal/VocalActivity.h"
#include "stems/StemSeparationService.h"
#include "stems/Utf8Path.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace analysis::vocal {
namespace {

using namespace brockdj::stems;
constexpr std::size_t vocalIndex = static_cast<std::size_t>(Stem::Vocals);

Frame makeFrame(std::int64_t first, std::int64_t end, double rate,
                const std::array<float, kStemCount>& energy, bool available)
{
    const float voice = energy[vocalIndex];
    const float other = std::accumulate(energy.begin(), energy.end(), 0.f) - voice;
    return {first / rate, end / rate, voice / std::max(voice + other, 1e-12f), voice, other, available};
}

// Leakage tends to track the accompaniment envelope at an unusually
// consistent gain. Require evidence in the neighborhood as well as a low
// stem share so rhythmic alignment alone does not reject rapping.
bool followsAccompaniment(const std::vector<Frame>& frames, std::size_t at)
{
    constexpr int radius = 10;
    const auto first = at > radius ? at - radius : 0;
    const auto end = std::min(frames.size(), at + radius + 1);
    double voice = 0, music = 0, voiceSquare = 0, musicSquare = 0, cross = 0;
    int count = 0;
    for (auto i = first; i < end; ++i) {
        const auto& frame = frames[i];
        if (!frame.available) continue;
        const auto v = std::sqrt(frame.vocalEnergy);
        const auto m = std::sqrt(frame.accompanimentEnergy);
        voice += v;
        music += m;
        voiceSquare += v * v;
        musicSquare += m * m;
        cross += v * m;
        ++count;
    }
    if (count < 8 || musicSquare <= 1e-12 || voiceSquare <= 1e-12) return false;
    const double covariance = cross - voice * music / count;
    const double variance = (voiceSquare - voice * voice / count) * (musicSquare - music * music / count);
    const double residual = std::max(0.0, voiceSquare - cross * cross / musicSquare) / voiceSquare;
    return variance > 1e-15 && covariance / std::sqrt(variance) > .95 && residual < .035;
}

} // namespace

void classifyFrames(std::vector<Frame>& frames)
{
    std::vector<float> audible;
    for (const auto& frame : frames)
        if (frame.available && frame.vocalEnergy + frame.accompanimentEnergy > 1e-8f)
            audible.push_back(frame.vocalEnergy + frame.accompanimentEnergy);
    if (audible.empty()) return;
    const auto median = audible.begin() + audible.size() / 2;
    std::nth_element(audible.begin(), median, audible.end());
    const float floor = std::max(2.5e-9f, *median * .0004f);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto& frame = frames[i];
        if (!frame.available || frame.vocalEnergy < floor || frame.vocalShare < .012f)
            continue;
        frame.leakage = frame.vocalShare < .18f && followsAccompaniment(frames, i);
        frame.active = !frame.leakage;
    }
}

Summary Timeline::summarize(double start, double end) const
{
    Summary summary;
    if (!(end > start) || !std::isfinite(start) || !std::isfinite(end)) return summary;
    const auto first = std::ranges::upper_bound(frames, start, {}, &Frame::end);
    double observed = 0, activeShare = 0, leakage = 0;
    double runStart = start, uninterruptedStart = start, activeEnd = start;
    bool inRun = false;
    for (auto it = first; it != frames.end() && it->start < end; ++it) {
        const double left = std::max(start, it->start);
        const double right = std::min(end, it->end);
        const double duration = right - left;
        if (!it->available) {
            inRun = false;
            continue;
        }
        observed += duration;
        if (it->leakage) leakage += duration;
        if (!it->active) continue;
        summary.activeSeconds += duration;
        activeShare += duration * it->vocalShare;
        if (!inRun || left - activeEnd > .16) runStart = left;
        if (!inRun || left - activeEnd > 1e-6) uninterruptedStart = left;
        inRun = true;
        activeEnd = right;
        summary.longestRunSeconds = std::max(summary.longestRunSeconds, activeEnd - runStart);
        summary.longestUninterruptedSeconds = std::max(summary.longestUninterruptedSeconds,
                                                       activeEnd - uninterruptedStart);
    }
    const double duration = end - start;
    summary.observedCoverage = observed / duration;
    summary.vocalCoverage = summary.activeSeconds / duration;
    summary.leakageCoverage = leakage / duration;
    if (summary.activeSeconds > 0) summary.meanActiveShare = activeShare / summary.activeSeconds;
    if (summary.observedCoverage < .85) return summary;
    if (summary.vocalCoverage >= .55 && summary.longestRunSeconds >= 2.25
        && summary.longestUninterruptedSeconds >= .30
        && summary.meanActiveShare >= .025) {
        summary.state = State::Continuous;
    } else if (summary.activeSeconds >= .09) {
        summary.state = State::Sparse;
    } else if (summary.leakageCoverage < .30) {
        summary.state = State::Instrumental;
    }
    return summary;
}

Timeline readTimeline(const StemSource& source, double rate, std::int64_t samples,
                      const std::function<bool()>& cooperate,
                      const std::function<void(std::span<const std::int16_t>)>& pcm)
{
    if (!(rate >= 1000 && rate <= 768000) || samples <= 0 || samples / rate > 86400) return {};
    const auto binsPerFrame = std::max<std::int64_t>(1, std::llround(rate * .05 / kEnvelopeBinSamples));
    const auto frameSamples = binsPerFrame * kEnvelopeBinSamples;
    const auto live = source.live ? source.live() : nullptr;
    const bool liveMatches = live && live->length() == samples && std::abs(live->sampleRate() - rate) <= .5;
    Timeline result;
    if (liveMatches && live->envelopeComplete() && live->complete()) {
        if (pcm) {
            auto remaining = std::span<const std::int16_t>(live->rawSamples());
            while (!remaining.empty()) {
                if (!cooperate()) return {};
                const auto part = remaining.first(std::min<std::size_t>(remaining.size(), 32768));
                pcm(part);
                remaining = remaining.subspan(part.size());
            }
            result.completePcm = true;
        }
    } else {
        std::array<float, kStemCount> sum {};
        std::int64_t sample = 0, first = 0;
        const auto consume = [&](std::span<const std::uint16_t> bins) {
            for (std::size_t i = 0; i < bins.size(); i += kStemCount) {
                const auto count = std::min(kEnvelopeBinSamples, samples - sample);
                for (int stem = 0; stem < kStemCount; ++stem) {
                    const float rms = bins[i + stem] / kEnvelopeScale;
                    sum[stem] += rms * rms * count;
                }
                sample += count;
                if (sample - first < frameSamples && sample < samples) continue;
                for (auto& value : sum) value /= (sample - first);
                result.frames.push_back(makeFrame(first, sample, rate, sum, true));
                sum = {};
                first = sample;
            }
        };
        if (StemSeparationService::readAnalysisEnvelope(source.cacheDirectory,
                {pathToUtf8(source.file), 0, rate, samples}, cooperate, consume, pcm)) {
            result.completePcm = bool(pcm);
            result.source = "stem-cache";
        } else {
            result.frames.clear();
        }
    }
    if (result.frames.empty() && liveMatches) {
        result.source = "live-stems";
        for (std::int64_t first = 0; first < samples; first += frameSamples) {
            if (first % (frameSamples * 64) == 0 && !cooperate()) return {};
            const auto end = std::min(first + frameSamples, samples);
            std::array<float, kStemCount> values {};
            const bool available = live->playbackEnvelopeEnergy(first, end, values);
            result.frames.push_back(makeFrame(first, end, rate, values, available));
        }
    }
    classifyFrames(result.frames);
    return result;
}

const char* stateName(State state)
{
    switch (state) {
    case State::Instrumental: return "Instrumental";
    case State::Sparse: return "Sparse Vocals";
    case State::Continuous: return "Continuous Vocals";
    case State::Unknown: return "Unknown";
    }
    return "Unknown";
}

} // namespace analysis::vocal
