#include "analysis/neural/BeatThisGrid.h"
#include "analysis/internal/BeatAnalysis.h"
#include "analysis/internal/ElectronicAnalysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <span>

namespace analysis::beat_this {
namespace {

double median(std::span<const double> values)
{
    std::vector<double> sorted(values.begin(), values.end());
    const auto middle = sorted.begin() + sorted.size() / 2;
    std::nth_element(sorted.begin(), middle, sorted.end());
    return *middle;
}

struct Lattice {
    double period;
    double offset;
    std::vector<int> indices;
    double coverage;
};

Lattice fitLattice(std::span<const double> beats, double period)
{
    Lattice fit {period, beats.front(), {0}, 0.0};
    for (std::size_t i = 1; i < beats.size(); ++i) {
        const double steps = (beats[i] - beats[i - 1]) / period;
        fit.indices.push_back(fit.indices.back() + std::max(1, static_cast<int>(std::lround(steps))));
    }
    const auto n = double(beats.size());
    const double meanIndex = std::accumulate(fit.indices.begin(), fit.indices.end(), 0.0) / n;
    const double meanTime = std::accumulate(beats.begin(), beats.end(), 0.0) / n;
    double variance = 0.0, covariance = 0.0;
    for (std::size_t i = 0; i < beats.size(); ++i) {
        const double index = fit.indices[i] - meanIndex;
        variance += index * index;
        covariance += index * (beats[i] - meanTime);
    }
    fit.period = covariance / variance;
    fit.offset = meanTime - meanIndex * fit.period;
    std::size_t aligned = 0;
    for (std::size_t i = 0; i < beats.size(); ++i)
        if (std::abs(beats[i] - fit.offset - fit.indices[i] * fit.period) <= 0.034) ++aligned;
    fit.coverage = aligned / n;
    return fit;
}

float onsetSupport(const AnalysisFeatures& features, std::span<const double> beats, double interval)
{
    const auto localPeak = [&](double time) {
        const auto first = features.secondsToFrame(time - 0.024);
        const auto end = std::min(features.onsetStrength.size(), features.secondsToFrame(time + 0.024) + 1);
        if (first >= end) return 0.f;
        return *std::max_element(features.onsetStrength.begin() + first, features.onsetStrength.begin() + end);
    };
    double on = 0.0, off = 0.0;
    for (const double beat : beats) {
        on += localPeak(beat);
        off += localPeak(beat + interval * .5);
    }
    return on + off > 0.0 ? static_cast<float>(on / (on + off)) : .5f;
}

} // namespace

BeatGridFitResult fitGrid(const Peaks& peaks, const AnalysisFeatures& features,
                         AnalysisOptions options, double duration, const ElectronicFeatures* electronic)
{
    BeatGridFitResult result;
    if (peaks.beats.size() < 8 || !std::isfinite(duration) || duration <= 0) return result;
    if (!std::isfinite(peaks.beats.front()) || peaks.beats.front() < 0
        || !std::isfinite(peaks.beats.back()) || peaks.beats.back() > duration + 0.001)
        return result;
    std::vector<double> intervals;
    intervals.reserve(peaks.beats.size() - 1);
    for (std::size_t i = 1; i < peaks.beats.size(); ++i) {
        const double interval = peaks.beats[i] - peaks.beats[i - 1];
        if (!std::isfinite(interval) || interval <= 0) return {};
        intervals.push_back(interval);
    }
    options = options.normalized();
    const double period = median(intervals);
    const auto bpmInRange = [&](double bpm) {
        return std::isfinite(bpm) && bpm >= options.minBpm && bpm <= options.maxBpm;
    };
    if (!bpmInRange(60.0 / period)) return {};
    const auto lattice = fitLattice(peaks.beats, period);
    const bool constant = lattice.coverage >= .9 && bpmInRange(60.0 / lattice.period);
    constexpr std::size_t beatsPerTempoNode = 8;
    if (!constant && intervals.size() < beatsPerTempoNode * 2) return {};
    const float support = onsetSupport(features, peaks.beats, period);
    std::vector<int> beatIndices;
    if (constant) {
        result.bpm = 60.0 / lattice.period;
        result.confidence = static_cast<float>(.85 * lattice.coverage + .15 * support);
        result.grid.type = BeatGridType::ConstantTempo;
        const int first = static_cast<int>(std::ceil(-lattice.offset / lattice.period));
        const int last = static_cast<int>(std::floor((duration - lattice.offset) / lattice.period));
        for (int i = first; i <= last; ++i) {
            BeatMarker marker;
            marker.positionSec = std::max(0.0, lattice.offset + i * lattice.period);
            result.beats.push_back(marker);
            beatIndices.push_back(i);
        }
    } else {
        // Require repeatable local movement rather than treating isolated peak
        // jitter or a missing beat as a change of tempo.
        double minLocal = period, maxLocal = period;
        double totalError = 0;
        for (std::size_t i = 0; i < intervals.size(); i += beatsPerTempoNode) {
            const auto size = std::min(beatsPerTempoNode, intervals.size() - i);
            const auto section = std::span(intervals).subspan(i, size);
            const double localPeriod = size >= 4 ? median(section) : 60.0 / result.grid.tempoNodes.back().bpm;
            if (!bpmInRange(60.0 / localPeriod)) return {};
            for (const auto interval : section) {
                const double relativeError = std::abs(interval / localPeriod - 1.0);
                if (relativeError > .22) return {};
                totalError += relativeError;
            }
            minLocal = std::min(minLocal, localPeriod);
            maxLocal = std::max(maxLocal, localPeriod);
            result.grid.tempoNodes.push_back({peaks.beats[i], 60.0 / localPeriod, 0.f});
        }
        if ((maxLocal - minLocal) / period < .035) return {};
        result.bpm = 60.0 / period;
        result.confidence = static_cast<float>(.85 * (1.0 - totalError / intervals.size()) + .15 * support);
        result.grid.type = BeatGridType::DynamicTempo;
        for (auto& node : result.grid.tempoNodes) node.confidence = result.confidence;
        for (double position : peaks.beats) {
            BeatMarker marker;
            marker.positionSec = position;
            result.beats.push_back(marker);
            beatIndices.push_back(static_cast<int>(beatIndices.size()));
        }
    }

    // Existing DJ consumers model four positions per bar. Only trust neural
    // downbeats if multiple observed predictions agree with one phase.
    std::array<int, 4> bars {};
    for (const auto downbeat : peaks.downbeats) {
        const auto beat = std::lower_bound(peaks.beats.begin(), peaks.beats.end(), downbeat);
        if (beat == peaks.beats.end() || *beat != downbeat) continue;
        const auto index = beat - peaks.beats.begin();
        const auto pulse = constant ? lattice.indices[index] : static_cast<int>(index);
        ++bars[pulse % 4];
    }
    const auto best = std::max_element(bars.begin(), bars.end());
    const int votes = std::accumulate(bars.begin(), bars.end(), 0);
    if (result.beats.empty()) return {};
    constexpr float minimumBarConfidence = .42f;
    const bool neuralPhase = *best >= 2 && *best * 4 >= votes * 3;
    int firstDownbeat = ((static_cast<int>(best - bars.begin()) - beatIndices.front()) % 4 + 4) % 4;
    for (auto& beat : result.beats) beat.confidence = result.confidence;
    if (neuralPhase) {
        result.downbeatConfidence = static_cast<float>(*best) / votes;
    } else {
        const auto dsp = DownbeatDetector{}.detectAndAnnotate(features, result.beats);
        firstDownbeat = dsp.phase;
        result.downbeatConfidence = dsp.confidence;
        if (electronic) {
            const auto barPhase = scoreElectronicBarPhase(*electronic, result.beats);
            if (barPhase.halfBeatIndex % 2 == 0 && barPhase.confidence > result.downbeatConfidence) {
                firstDownbeat = barPhase.halfBeatIndex / 2;
                result.downbeatConfidence = barPhase.confidence;
            }
        }
    }
    for (std::size_t i = 0; i < result.beats.size(); ++i) {
        auto& beat = result.beats[i];
        const int barPulse = static_cast<int>(i) - firstDownbeat;
        const int withinBar = (barPulse % 4 + 4) % 4;
        beat.beatInBar = withinBar + 1;
        beat.barIndex = (barPulse - withinBar) / 4;
        beat.barNumber = beat.barIndex + 1;
        beat.isDownbeat = withinBar == 0 && (neuralPhase || result.downbeatConfidence >= minimumBarConfidence);
    }
    if (constant) {
        if (!validateBeatGrid(result.beats, result.bpm, duration).ok) return {};
        result.grid.tempoNodes.push_back({result.beats.front().positionSec, result.bpm, result.confidence});
    }
    result.phaseScore = support;
    return result;
}

} // namespace analysis::beat_this
