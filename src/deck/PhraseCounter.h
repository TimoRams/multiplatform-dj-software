#pragma once

// Phrase counter math shared by the deck display. Pure, unit tested.

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

namespace brockdj::phrase {

inline constexpr int kBeatsPerBar = 4;
// Storage uses contiguous numbers for timing arithmetic. The DJ-facing
// count-in has no bar zero. Never feed these numbers back into transport.
inline constexpr int displayBar(int number) noexcept
{
    return number > 0 || number == std::numeric_limits<int>::min() ? number : number - 1;
}

// Analysed grids often omit the physical pre-roll. Count back from a
// supported first bar only when it is close to audio start. Never write these
// display-only beats into the stored grid, Sync, or an exported track.
template<class Grid>
double countInPeriod(const Grid& grid) noexcept
{
    if (grid.size() < 2 || grid.front().barNumber != 1 || grid.front().beatInBar != 1
        || grid.front().positionSec < 0 || grid[1].beatInBar != 2)
        return 0;
    const auto period = grid[1].positionSec - grid.front().positionSec;
    return period >= .1 && period <= 3 && grid.front().positionSec < period ? period : 0;
}

// One beat of the display-only count-in before the first bar.
struct CountInBeat {
    double positionSec = 0;
    int bar = 0;        // storage number, bar 0 is the bar right before the first bar
    int beatInBar = 1;  // 1 = bar line, 2..4 = the beats in between
};

// Every beat of the count-in between `from` and `to` (seconds, `from` may be below zero), oldest first.
// Empty when the grid has no count-in. The beats between the bar lines are part of it: a DJ counts them.
template<class Grid>
std::vector<CountInBeat> countInBeats(const Grid& grid, double from, double to, double earliest)
{
    std::vector<CountInBeat> beats;
    const double period = countInPeriod(grid);
    if (period <= 0)
        return beats;
    const double origin = grid.front().positionSec;
    const double start = std::max(from, earliest);
    const int firstPulse = int(std::floor((start - origin) / period));
    for (int pulse = firstPulse; pulse < 0; ++pulse) {
        const double time = origin + pulse * period;
        if (time < start || time > to)
            continue;
        const int bar = int(std::floor(double(pulse) / kBeatsPerBar));
        beats.push_back({time, bar, 1 + pulse - bar * kBeatsPerBar});
    }
    return beats;
}

struct Counter {
    int beat = 0;
    int bar = 0;
    double originSeconds = 0;
};

template<class Grid>
Counter counterAt(const Grid& grid, double position, double sampleRate) noexcept
{
    if (!std::isfinite(position) || grid.size() < 2)
        return {};
    const double epsilon = sampleRate >= 8000 ? 0.5 / sampleRate : 1e-8;
    if (position < 0) {
        const double period = countInPeriod(grid);
        if (period > 0) {
            const double index = std::floor((position - grid.front().positionSec + epsilon) / period);
            if (index < -10000) return {};
            const int pulse = std::min(-1, int(index));
            const int bar = int(std::floor(double(pulse) / kBeatsPerBar));
            return {1 + pulse - bar * kBeatsPerBar, bar, grid.front().positionSec};
        }
    }
    const auto after = std::upper_bound(grid.begin(), grid.end(), position + epsilon,
        [](double t, const auto& b) { return t < b.positionSec; });
    // Do not generate imaginary markers in a silent intro. A real pickup or
    // explicit pre-roll marker, however, counts towards the first downbeat.
    if (after == grid.begin()) return {};
    const auto& marker = *(after - 1);
    if (marker.beatInBar < 1 || marker.beatInBar > kBeatsPerBar)
        return {};
    const double period = grid.back().positionSec - grid[grid.size()-2].positionSec;
    if (after == grid.end() && position + epsilon >= marker.positionSec + period)
        return {};
    const auto first = std::lower_bound(grid.begin(), grid.end(), 0.0,
        [](const auto& b, double t) { return b.positionSec < t; });
    auto origin = first;
    while (origin != grid.end() && origin - first < kBeatsPerBar && origin->beatInBar != 1)
        ++origin;
    if (origin == grid.end() || origin->beatInBar != 1) return {};
    return {marker.beatInBar, displayBar(marker.barNumber), origin->positionSec};
}

struct PhrasePosition {
    int bar = 0;
    int length = 0;
    double progress = 0;
};

inline PhrasePosition withinPhrase(double beginBeat, double endBeat, double beat) noexcept
{
    if (!(beginBeat <= beat && beat < endBeat) || !std::isfinite(endBeat - beginBeat))
        return {};
    return {1 + int(std::floor((beat - beginBeat) / kBeatsPerBar + 1e-8)),
            std::max(1, int(std::ceil((endBeat - beginBeat) / kBeatsPerBar - 1e-6))),
            (beat - beginBeat) / (endBeat - beginBeat)};
}

struct SegmentStart {
    double startSeconds = 0;
    double endSeconds = 0;
};

struct SegmentLocation {
    int current = -1; // index of the segment containing position, -1 if none
    int next = -1;    // first segment starting after position, -1 if none
};

// Segments need not be sorted.
inline SegmentLocation locateSegment(const std::vector<SegmentStart>& segments, double position) noexcept
{
    SegmentLocation location;
    for (int i = 0; i < static_cast<int>(segments.size()); ++i) {
        const auto& s = segments[static_cast<std::size_t>(i)];
        if (s.startSeconds <= position && position < s.endSeconds)
            location.current = i;
        if (s.startSeconds > position + 1e-6
            && (location.next < 0
                || s.startSeconds < segments[static_cast<std::size_t>(location.next)].startSeconds))
            location.next = i;
    }
    return location;
}

inline SegmentStart locatePhrase(SegmentStart section, std::span<const double> starts, double position) noexcept
{
    for (const double boundary : starts) {
        if (boundary <= position)
            section.startSeconds = std::max(section.startSeconds, boundary);
        else
            section.endSeconds = std::min(section.endSeconds, boundary);
    }
    return section;
}

// Whole bars left until a boundary that is beatsToBoundary beats away; the bar
// in progress counts, so 0.5 beats left is still "1".
inline int barsUntil(double beatsToBoundary) noexcept
{
    if (!(beatsToBoundary > 1e-6))
        return 0;
    return static_cast<int>(std::ceil(beatsToBoundary / kBeatsPerBar - 1e-6));
}

} // namespace brockdj::phrase
