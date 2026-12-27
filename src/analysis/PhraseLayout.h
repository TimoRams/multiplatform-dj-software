#pragma once

// Phrase layout: turns the raw sections of a detector (LinkSeg or the DSP energy
// analyser) into a short list of DJ song parts that start on musical phrases.
//
//   1. Boundaries snap to the bar grid: strong boundaries to 4-bar points, the
//      rest to 8-bar points (within two bars), otherwise to the nearest downbeat.
//   2. Sections with energy data are named from their energy (Intro, Build, Drop,
//      Breakdown, Outro; Verse/Chorus when vocals carry the part). The model's
//      Intro/Outro at the edges of the track is kept.
//   3. Equal neighbours merge; their inner boundaries stay as phrase starts.
//   4. Parts shorter than eight bars join the neighbour with the closest energy.
//      Builds, silence and the first and last part stay.
// Pure std code so it can be unit-tested.

#include "analysis/SongStructure.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace brockdj::structure {

struct LayoutSection {
    double start = 0.0;
    double end = 0.0;
    std::string label;           // label to keep when there is no energy data
    std::string modelLabel;      // what the section detector said (Intro, Verse, Chorus, ...)
    float activation = -1.f;     // strength of the boundary at `start`; negative: unknown
    bool hasEnergy = false;
    double rms = 0.0;            // mean over the section
    double low = 0.0;            // mean low band energy
    bool vocal = false;          // sustained vocals
    float confidence = 0.6f;
};

struct LayoutPart {
    std::string label;
    double start = 0.0;
    double end = 0.0;
    float confidence = 0.6f;
    double rms = 0.0;
    double low = 0.0;
    bool hasEnergy = false;
    std::vector<double> innerStarts;       // merged boundaries inside the part
    std::vector<std::string> sourceLabels; // detector labels that made up the part
    int sources = 0;
};

inline constexpr double kPhraseBars = 8.0;
inline constexpr double kMinPartBars = 8.0;
inline constexpr float kStrongBoundary = 0.8f;

[[nodiscard]] inline double medianBarSeconds(const std::vector<double>& downbeats)
{
    if (downbeats.size() < 2) return 0.0;
    std::vector<double> gaps;
    for (std::size_t i = 1; i < downbeats.size(); ++i)
        if (downbeats[i] > downbeats[i - 1]) gaps.push_back(downbeats[i] - downbeats[i - 1]);
    if (gaps.empty()) return 0.0;
    std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2), gaps.end());
    return gaps[gaps.size() / 2];
}

// Moves a boundary onto the bar grid. `downbeats` must be sorted; the first one
// counts as the start of the first phrase.
[[nodiscard]] inline double snapBoundary(double time, float activation,
                                         const std::vector<double>& downbeats, double barSec)
{
    if (downbeats.size() < 2 || barSec <= 0.0) return time;
    const auto after = std::lower_bound(downbeats.begin(), downbeats.end(), time);
    const auto nearestIndex = [&] {
        if (after == downbeats.begin()) return std::size_t{0};
        if (after == downbeats.end()) return downbeats.size() - 1;
        const auto prev = after - 1;
        return static_cast<std::size_t>((time - *prev <= *after - time ? prev : after) - downbeats.begin());
    }();
    const auto nearestMultiple = [&](std::size_t step, double maxDistance, double& out) {
        bool found = false;
        double best = maxDistance + 1e-9;
        const auto lo = nearestIndex > 3 * step ? nearestIndex - 3 * step : 0;
        const auto hi = std::min(downbeats.size() - 1, nearestIndex + 3 * step);
        for (std::size_t i = lo; i <= hi; ++i) {
            if (i % step != 0) continue;
            const double distance = std::abs(downbeats[i] - time);
            if (distance < best) { best = distance; out = downbeats[i]; found = true; }
        }
        return found;
    };
    double snapped = 0.0;
    if (activation >= kStrongBoundary && nearestMultiple(4, barSec, snapped)) return snapped;
    if (nearestMultiple(static_cast<std::size_t>(kPhraseBars), 2.0 * barSec, snapped)) return snapped;
    return downbeats[nearestIndex];
}

namespace detail {

inline void absorb(LayoutPart& into, const LayoutPart& other, bool otherIsBefore)
{
    const double a = into.end - into.start;
    const double b = other.end - other.start;
    const double total = std::max(a + b, 1e-9);
    into.rms = (into.rms * a + other.rms * b) / total;
    into.low = (into.low * a + other.low * b) / total;
    into.confidence = static_cast<float>((into.confidence * a + other.confidence * b) / total);
    into.hasEnergy = into.hasEnergy || other.hasEnergy;
    into.sources += other.sources;
    into.sourceLabels.insert(into.sourceLabels.end(), other.sourceLabels.begin(), other.sourceLabels.end());
    auto starts = std::move(into.innerStarts);
    starts.insert(starts.end(), other.innerStarts.begin(), other.innerStarts.end());
    starts.push_back(otherIsBefore ? into.start : other.start);   // the old boundary inside the merged part
    if (!otherIsBefore) starts.push_back(into.end);
    if (otherIsBefore) {
        into.start = other.start;
    } else {
        into.end = other.end;
    }
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end(), [](double x, double y) { return std::abs(x - y) < 0.01; }),
                 starts.end());
    // Only boundaries strictly inside the part remain.
    starts.erase(std::remove_if(starts.begin(), starts.end(),
                                [&](double t) { return t <= into.start + 0.01 || t >= into.end - 0.01; }),
                 starts.end());
    into.innerStarts = std::move(starts);
}

inline void mergeEqualNeighbours(std::vector<LayoutPart>& parts)
{
    for (std::size_t i = 1; i < parts.size();) {
        if (parts[i].label == parts[i - 1].label) {
            // Merge `parts[i]` into `parts[i - 1]`; the old boundary becomes an inner start.
            const double boundary = parts[i].start;
            absorb(parts[i - 1], parts[i], false);
            parts[i - 1].innerStarts.push_back(boundary);
            std::sort(parts[i - 1].innerStarts.begin(), parts[i - 1].innerStarts.end());
            parts[i - 1].innerStarts.erase(
                std::unique(parts[i - 1].innerStarts.begin(), parts[i - 1].innerStarts.end(),
                            [](double x, double y) { return std::abs(x - y) < 0.01; }),
                parts[i - 1].innerStarts.end());
            parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

} // namespace detail

[[nodiscard]] inline std::vector<LayoutPart> layoutPhrases(std::vector<LayoutSection> sections,
                                                           std::vector<double> downbeats,
                                                           double durationSec)
{
    std::vector<LayoutPart> result;
    sections.erase(std::remove_if(sections.begin(), sections.end(),
                                  [](const LayoutSection& s) { return !(s.end > s.start); }),
                   sections.end());
    if (sections.empty()) return result;
    std::stable_sort(sections.begin(), sections.end(),
                     [](const LayoutSection& a, const LayoutSection& b) { return a.start < b.start; });
    std::sort(downbeats.begin(), downbeats.end());
    const double barSec = medianBarSeconds(downbeats);
    const double trackEnd = std::max(durationSec, sections.back().end);

    // 1. Snap the inner boundaries; sections that collapse disappear.
    std::vector<LayoutSection> snapped;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        auto section = sections[i];
        section.start = i == 0 ? sections[0].start : snapBoundary(sections[i].start, sections[i].activation, downbeats, barSec);
        section.end = i + 1 == sections.size() ? sections[i].end
                                               : snapBoundary(sections[i + 1].start, sections[i + 1].activation,
                                                              downbeats, barSec);
        if (!snapped.empty()) section.start = std::max(section.start, snapped.back().end);
        if (section.end - section.start < 0.01) continue;
        snapped.push_back(std::move(section));
    }
    if (snapped.empty()) return result;
    (void)trackEnd;

    // 2. Names from energy.
    const bool energy = std::all_of(snapped.begin(), snapped.end(),
                                    [](const LayoutSection& s) { return s.hasEnergy || s.label == kSilence; });
    std::vector<std::string> labels(snapped.size());
    for (std::size_t i = 0; i < snapped.size(); ++i) labels[i] = snapped[i].label;
    if (energy) {
        double maxRms = 1e-9, maxLow = 1e-9;
        for (const auto& s : snapped) { maxRms = std::max(maxRms, s.rms); maxLow = std::max(maxLow, s.low); }
        std::vector<BlockEnergy> blocks;
        for (const auto& s : snapped)
            blocks.push_back({static_cast<float>(s.rms / maxRms), static_cast<float>(s.low / maxLow),
                              s.label != kSilence});
        const auto levels = assignLevels(blocks);

        // The model's Intro at the start and Outro at the end of the track stay.
        std::size_t first = 0, last = snapped.size();
        const auto isEdge = [&](const LayoutSection& s, std::string_view model) {
            return s.modelLabel == model || s.label == kSilence;
        };
        while (first < last && isEdge(snapped[first], "Intro")) ++first;
        bool introForced = false, outroForced = false;
        for (std::size_t i = 0; i < first; ++i)
            if (snapped[i].label != kSilence) introForced = true;
        while (last > first && isEdge(snapped[last - 1], "Outro")) --last;
        for (std::size_t i = last; i < snapped.size(); ++i)
            if (snapped[i].label != kSilence) outroForced = true;
        for (std::size_t i = 0; i < first; ++i)
            labels[i] = snapped[i].label == kSilence ? std::string(kSilence) : std::string(kIntro);
        for (std::size_t i = last; i < snapped.size(); ++i)
            labels[i] = snapped[i].label == kSilence ? std::string(kSilence) : std::string(kOutro);

        std::vector<LevelRun> runs;
        for (std::size_t i = first; i < last; ++i)
            runs.push_back({snapped[i].start, snapped[i].end, levels[i], snapped[i].confidence});
        const auto parts = classify(runs);
        for (std::size_t i = first; i < last; ++i) {
            const double mid = 0.5 * (snapped[i].start + snapped[i].end);
            std::string label = std::string(kSection);
            for (const auto& part : parts)
                if (mid >= part.startSec && mid <= part.endSec) { label = part.label; break; }
            // The edges were already named above; a second intro/outro is a verse or a breakdown.
            if ((label == kIntro && introForced) || (label == kOutro && outroForced))
                label = levels[i] == Level::Low ? std::string(kBreakdown)
                      : levels[i] == Level::High ? std::string(kDrop) : std::string(kVerse);
            if (label == kBreakdown && snapped[i].vocal) label = std::string(kVerse);
            if (label == kDrop && snapped[i].vocal && snapped[i].modelLabel == "Chorus") label = std::string(kChorus);
            labels[i] = label;
        }
    }

    // 3. Parts, equal neighbours merge.
    std::vector<LayoutPart> parts;
    for (std::size_t i = 0; i < snapped.size(); ++i) {
        LayoutPart part;
        part.label = labels[i];
        part.start = snapped[i].start;
        part.end = snapped[i].end;
        part.confidence = snapped[i].confidence;
        part.rms = snapped[i].rms;
        part.low = snapped[i].low;
        part.hasEnergy = snapped[i].hasEnergy;
        part.sources = 1;
        part.sourceLabels.push_back(snapped[i].modelLabel.empty() ? snapped[i].label : snapped[i].modelLabel);
        parts.push_back(std::move(part));
    }
    detail::mergeEqualNeighbours(parts);

    // 4. Parts that are too short join the neighbour with the closest energy.
    const double minSec = barSec > 0.0 ? kMinPartBars * barSec : 16.0;
    for (;;) {
        std::size_t shortest = parts.size();
        double shortestLength = minSec;
        for (std::size_t i = 1; i + 1 < parts.size(); ++i) {   // first and last part stay
            const auto& p = parts[i];
            if (p.label == kBuild || p.label == kSilence) continue;
            const double length = p.end - p.start;
            if (length < shortestLength) { shortestLength = length; shortest = i; }
        }
        if (shortest == parts.size()) break;
        const auto& prev = parts[shortest - 1];
        const auto& next = parts[shortest + 1];
        const auto& self = parts[shortest];
        const bool usePrev = next.label == kSilence ? true
            : prev.label == kSilence ? false
            : std::abs(prev.rms - self.rms) <= std::abs(next.rms - self.rms);
        if (usePrev) {
            detail::absorb(parts[shortest - 1], self, false);
            parts[shortest - 1].innerStarts.push_back(self.start);
            parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(shortest));
        } else {
            detail::absorb(parts[shortest + 1], self, true);
            parts[shortest + 1].innerStarts.push_back(self.end);
            parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(shortest));
        }
        detail::mergeEqualNeighbours(parts);
    }

    for (auto& part : parts) {
        std::sort(part.innerStarts.begin(), part.innerStarts.end());
        part.innerStarts.erase(
            std::remove_if(part.innerStarts.begin(), part.innerStarts.end(),
                           [&](double t) { return t <= part.start + 0.01 || t >= part.end - 0.01; }),
            part.innerStarts.end());
    }
    return parts;
}

} // namespace brockdj::structure
