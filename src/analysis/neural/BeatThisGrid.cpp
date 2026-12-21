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

Lattice fitLattice(std::span<const double> beats, double period, bool absolute = false)
{
    Lattice fit {period, beats.front(), {0}, 0.0};
    for (std::size_t i = 1; i < beats.size(); ++i) {
        const double steps = (beats[i] - beats[i - 1]) / period;
        fit.indices.push_back(absolute ? int(std::lround((beats[i] - beats.front()) / period))
                                       : fit.indices.back() + std::max(1, int(std::lround(steps))));
    }
    const auto n = double(beats.size());
    // One ordinary least-squares pass, then reduce the leverage of isolated
    // displaced peaks. The Huber knee is one half of a 50 Hz model frame.
    for (int pass = 0; pass < 4; ++pass) {
        double mass = 0, x = 0, y = 0, xx = 0, xy = 0;
        for (std::size_t i = 0; i < beats.size(); ++i) {
            const double index = fit.indices[i];
            const double error = std::abs(beats[i] - fit.offset - index * fit.period);
            const double w = pass && error > .010 ? .010 / error : 1.;
            mass += w;
            x += index * w;
            y += beats[i] * w;
            xx += index * index * w;
            xy += index * beats[i] * w;
        }
        fit.period = (xy - x*y/mass) / (xx - x*x/mass);
        fit.offset = (y - x*fit.period) / mass;
    }
    // A quantized predictor can lie exactly on a lattice, apart from a few
    // isolated errors. Test the median interval without rounding BPM. Only
    // accept it if the full recording supports the same sub-frame phase.
    std::vector<double> intercepts;
    for (std::size_t i=0; i<beats.size(); ++i)
        intercepts.push_back(beats[i] - period*fit.indices[i]);
    const double center = median(intercepts);
    const auto exact = std::count_if(intercepts.begin(), intercepts.end(),
        [center](double offset) { return std::abs(offset-center) < 1e-7; });
    if (exact >= .9*n) {
        fit.period = period;
        fit.offset = center;
    }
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

// Use only repeated, phase-coherent attack offsets. The phase of a whole
// lattice may move, but individual kicks cannot pull a beat off its grid.
bool refinePhase(Lattice& fit, const ElectronicFeatures& audio, double duration)
{
    const auto& env = audio.attacks;
    if (env.size() < 4 || !(audio.attackStep > 0)) return false;
    std::vector<double> offsets;
    const auto rise = [&](int i) { return double(env[i] - env[i-1]); };
    for (const int index : fit.indices) {
        const double time = fit.offset + fit.period * index;
        if (time < 0 || time >= duration) continue;
        const int from = std::max(2, int((time - .018) / audio.attackStep));
        const int to = std::min(int(env.size()) - 2, int((time + .018) / audio.attackStep));
        int hit = from;
        for (int i = from + 1; i <= to; ++i)
            if (rise(i) > rise(hit)) hit = i;
        if (hit <= from || hit >= to || rise(hit) <= 1e-6) continue;
        const double curvature = rise(hit-1) - 2*rise(hit) + rise(hit+1);
        if (curvature >= 0) continue;
        const double fraction = .5 * (rise(hit-1) - rise(hit+1)) / curvature;
        offsets.push_back((hit - .5 + fraction) * audio.attackStep - time);
    }
    if (offsets.size() < 8 || offsets.size()*2 < fit.indices.size()) return false;
    const double shift = median(offsets);
    for (auto& delta : offsets) delta = std::abs(delta - shift);
    if (median(offsets) > .003 || std::abs(shift) <= .001) return false;
    fit.offset += shift;
    return true;
}

// Count independent four-pulse groups with a clear recurring accent. Unlike
// the clipped onset envelope, the spectral bands retain relative dynamics.
// Uniform kicks and sparse fills abstain.
DownbeatResult repeatedAccent(const ElectronicFeatures& audio, std::span<const BeatMarker> beats)
{
    std::array<int,4> count{};
    const auto groups = beats.size()/4;
    if (groups < 4 || audio.bands.empty()) return {};
    for (std::size_t group=0; group<groups; ++group) {
        std::array<double,4> levels{};
        for (int pulse=0; pulse<4; ++pulse) {
            const double time = beats[group*4+pulse].positionSec;
            const auto from = audio.rhythm.secondsToFrame(time-.012);
            const auto to = std::min(audio.bands.size(),audio.rhythm.secondsToFrame(time+.060)+1);
            for (auto frame=from; frame<to; ++frame) {
                double level = 0;
                for (float band : audio.bands[frame]) level += std::expm1(band);
                levels[pulse] = std::max(levels[pulse],level);
            }
        }
        const auto best = std::max_element(levels.begin(),levels.end());
        const int phase = int(best-levels.begin());
        const double level = *best;
        *best = 0;
        if (level > 1.2 * *std::max_element(levels.begin(),levels.end())) ++count[phase];
    }
    const auto best = std::max_element(count.begin(),count.end());
    DownbeatResult result;
    result.phase = int(best-count.begin());
    result.confidence = float(*best)/groups;
    return result;
}

double firstSupported(const AnalysisFeatures& features, double firstPrediction)
{
    // Permit backwards extension only into audible material. The RMS block
    // straddling the entry can begin slightly before the physical transient.
    if (features.rms.empty()) return firstPrediction;
    const auto start = std::find_if(features.rms.begin(), features.rms.end(),
        [](float value) { return value > 1e-4f; });
    if (start == features.rms.end()) return firstPrediction;
    return std::min(firstPrediction, std::max(0., features.frameToSeconds(start-features.rms.begin()) - .024));
}

} // namespace

BeatGridFitResult fitGrid(const Peaks& peaks, const AnalysisFeatures& features,
                         AnalysisOptions options, double duration, const ElectronicFeatures* electronic,
                         const BeatGridFitResult* dsp, FitEvidence* evidence)
{
    FitEvidence local;
    if (!evidence) evidence = &local;
    *evidence = {};
    if (dsp) evidence->dspBpm = dsp->bpm;
    BeatGridFitResult result;
    if (peaks.beats.size() < 8 || !std::isfinite(duration) || duration <= 0 || duration > 86400) return result;
    if (!std::isfinite(peaks.beats.front()) || peaks.beats.front() < 0
        || !std::isfinite(peaks.beats.back()) || peaks.beats.back() > duration + 0.001)
        return result;
    auto predictions = std::span<const double>(peaks.beats);
    // The centered frontend includes a terminal frame when the duration
    // lands exactly on a hop. That frame cannot start a beat in the audio.
    while (!predictions.empty() && predictions.back() >= duration)
        predictions = predictions.first(predictions.size() - 1);
    if (predictions.size() < 8) return result;
    std::vector<double> intervals;
    intervals.reserve(predictions.size() - 1);
    for (std::size_t i = 1; i < predictions.size(); ++i) {
        const double interval = predictions[i] - predictions[i - 1];
        if (!std::isfinite(interval) || interval <= 0) return {};
        intervals.push_back(interval);
    }
    options = options.normalized();
    const double period = median(intervals);
    const auto bpmInRange = [&](double bpm) {
        return std::isfinite(bpm) && bpm >= options.minBpm && bpm <= options.maxBpm;
    };
    if (period < .08 || period > 4.) return {};
    evidence->neuralBpm = 60. / period;
    std::vector<double> cleaned;
    // A single extra onset splitting a locally regular interval must not
    // increment all later beat indices. Require intact flanking beats.
    for (std::size_t i = 0; i < predictions.size(); ++i) {
        if (i >= 2 && i+2 < predictions.size() && intervals[i-1] < .85*period
            && intervals[i] < .85*period && std::abs(intervals[i-1]+intervals[i]-period) < .08*period
            && std::abs(intervals[i-2]-period) < .08*period && std::abs(intervals[i+1]-period) < .08*period) {
            ++evidence->removed;
            continue;
        }
        cleaned.push_back(predictions[i]);
    }
    if (cleaned.size() < 8) return {};
    if (evidence->removed) {
        predictions = cleaned;
        intervals.clear();
        for (std::size_t i = 1; i < predictions.size(); ++i) intervals.push_back(predictions[i]-predictions[i-1]);
    }
    auto lattice = fitLattice(predictions, period);
    // A syncopated intro can insert several extra peaks and displace the
    // cumulative pulse index. Recover a separate hypothesis from recurrent
    // bars, then require agreement across the track on the raw beat timeline.
    if (lattice.coverage < .9 && peaks.downbeats.size() >= 12) {
        std::vector<double> barPeriods;
        for (std::size_t i = 1; i < peaks.downbeats.size(); ++i) {
            const double step = (peaks.downbeats[i] - peaks.downbeats[i-1]) / 4;
            if (std::abs(step - period) < period * .1) barPeriods.push_back(step);
        }
        if (barPeriods.size() * 4 >= peaks.downbeats.size() * 3) {
            const double seed = median(barPeriods);
            // Refine from contiguous runs to reduce frame quantization error.
            std::vector<double> longPeriods;
            for (std::size_t i = 8; i < peaks.downbeats.size(); ++i) {
                const double step = (peaks.downbeats[i] - peaks.downbeats[i-8]) / 32;
                if (std::abs(step - seed) < seed * .02) longPeriods.push_back(step);
            }
            const double pulse = longPeriods.empty() ? seed : median(longPeriods);
            auto alternative = fitLattice(predictions, pulse, true);
            int supported = 0, previous = -1;
            for (std::size_t i = 0; i < predictions.size(); ++i) {
                const int index = alternative.indices[i];
                const double delta = predictions[i] - alternative.offset - index * alternative.period;
                if (std::abs(delta) <= .045 && index != previous) {
                    ++supported;
                    previous = index;
                }
            }
            const double coverage = double(supported) / std::max<double>(predictions.size(), alternative.indices.back()+1);
            if (coverage >= .9 && bpmInRange(60. / alternative.period)) {
                lattice = std::move(alternative);
                lattice.coverage = coverage;
            }
        }
    }
    // A coincident attack is allowed to refine uncertain frame timing.
    // Do not move an exactly repeated lattice for a delayed attack layer.
    std::size_t exactCount = 0;
    for (std::size_t i=0; i<predictions.size(); ++i)
        if (std::abs(predictions[i]-lattice.offset-lattice.indices[i]*lattice.period) < 1e-7)
            ++exactCount;
    if (lattice.coverage >= .9 && electronic && exactCount < .9*predictions.size())
        evidence->acousticPhase = refinePhase(lattice, *electronic, duration);
    // Compare 1:2, 1:1 and 2:1 pulse interpretations. Only promote an
    // octave change when independent DSP tempo AND repeated bar spacing
    // agree. Preserve the neural interpretation for ambiguous breakdowns.
    if (dsp && dsp->grid.type == BeatGridType::ConstantTempo && lattice.coverage >= .9
        && peaks.downbeats.size() >= 4 && dsp->confidence > 0) {
        for (int factor : {2, -2}) {
            const double candidate = lattice.period * (factor == 2 ? .5 : 2.);
            if (std::abs(dsp->bpm * candidate / 60. - 1.) > .01 || !bpmInRange(60./candidate)) continue;
            std::size_t agree = 0;
            for (std::size_t i=1; i<peaks.downbeats.size(); ++i)
                if (std::abs(peaks.downbeats[i]-peaks.downbeats[i-1]-4*candidate) < .1*candidate) ++agree;
            if (4*agree < 3*(peaks.downbeats.size()-1)) continue;
            Peaks adjusted;
            adjusted.downbeats = peaks.downbeats;
            if (factor == 2) {
                for (std::size_t i=0; i<predictions.size(); ++i) {
                    if (i) adjusted.beats.push_back(std::midpoint(predictions[i-1], predictions[i]));
                    adjusted.beats.push_back(predictions[i]);
                }
            } else {
                const auto first = std::lower_bound(predictions.begin(), predictions.end(), peaks.downbeats.front());
                if (first == predictions.end() || *first != peaks.downbeats.front()) continue;
                for (std::size_t i=(first-predictions.begin())%2; i<predictions.size(); i+=2)
                    adjusted.beats.push_back(predictions[i]);
            }
            FitEvidence alternative;
            auto other = fitGrid(adjusted, features, options, duration, electronic, nullptr, &alternative);
            if (other.beats.empty()) continue;
            alternative.neuralBpm = evidence->neuralBpm;
            alternative.dspBpm = dsp->bpm;
            alternative.subdivision = factor;
            *evidence = alternative;
            return other;
        }
    }
    const bool constant = lattice.coverage >= .9 && bpmInRange(60.0 / lattice.period);
    constexpr std::size_t beatsPerTempoNode = 8;
    if (!constant && (!bpmInRange(60./period) || intervals.size() < beatsPerTempoNode * 2)) return {};
    const float support = onsetSupport(features, predictions, period);
    std::vector<double> pulseTimes;
    std::vector<std::size_t> pulseAtPrediction(predictions.size());
    std::iota(pulseAtPrediction.begin(), pulseAtPrediction.end(), 0);
    std::vector<int> beatIndices;
    if (constant) {
        result.bpm = 60.0 / lattice.period;
        std::vector<double> residuals;
        for (std::size_t i=0; i<predictions.size(); ++i)
            residuals.push_back(std::abs(predictions[i] - lattice.offset - lattice.indices[i]*lattice.period));
        evidence->residualMs = median(residuals)*1000;
        evidence->tempoSupport = float(lattice.coverage);
        evidence->timingSupport = float(std::clamp(1. - evidence->residualMs / (500*lattice.period), 0., 1.));
        result.confidence = std::min(evidence->tempoSupport, evidence->timingSupport);
        result.grid.type = BeatGridType::ConstantTempo;
        const double entry = firstSupported(features, predictions.front());
        const int first = static_cast<int>(std::ceil((entry - .020 - lattice.offset) / lattice.period));
        const int last = static_cast<int>(std::floor((duration - lattice.offset) / lattice.period));
        for (int i = first; i <= last; ++i) {
            const double position = lattice.offset + i * lattice.period;
            if (position >= duration) break;
            BeatMarker marker;
            marker.positionSec = std::max(0.0, position);
            result.beats.push_back(marker);
            beatIndices.push_back(i);
        }
    } else {
        // Repair short integer gaps only if both sides agree on the local
        // period. A real tempo change, isolated false peak or long beatless
        // interval is insufficient evidence to synthesize intervening beats.
        pulseTimes.push_back(predictions.front());
        std::vector<double> repairedIntervals;
        int repairedCount = 0;
        for (std::size_t i = 0; i < intervals.size(); ++i) {
            int steps = 1;
            if (i >= 2 && i + 2 < intervals.size()) {
                const std::array neighbors {intervals[i - 2], intervals[i - 1],
                                            intervals[i + 1], intervals[i + 2]};
                const double local = median(neighbors);
                const double ratio = intervals[i] / local;
                if (ratio >= 1.8 && ratio <= 4.2
                    && std::ranges::all_of(neighbors, [local](double value) {
                        return std::abs(value / local - 1.0) <= 0.12;
                    })) {
                    const int multiple = static_cast<int>(std::lround(ratio));
                    if (std::abs(ratio / multiple - 1.0) <= 0.08)
                        steps = multiple;
                }
            }
            const double step = intervals[i] / steps;
            for (int j = 1; j < steps; ++j) pulseTimes.push_back(predictions[i] + j * step);
            repairedIntervals.insert(repairedIntervals.end(), steps, step);
            pulseAtPrediction[i + 1] = pulseTimes.size();
            pulseTimes.push_back(predictions[i + 1]);
            repairedCount += steps - 1;
        }
        intervals = std::move(repairedIntervals);
        // Require repeatable local movement rather than treating isolated peak
        // jitter or a missing beat as a change of tempo.
        double minLocal = period, maxLocal = period;
        double totalError = 0;
        std::vector<double> slopes;
        for (std::size_t i = 0; i < intervals.size(); i += beatsPerTempoNode) {
            const auto size = std::min(beatsPerTempoNode, intervals.size() - i);
            const auto section = std::span(intervals).subspan(i, size);
            const double localPeriod = size >= 4 ? (pulseTimes[i+size]-pulseTimes[i])/size
                                                 : 60.0 / result.grid.tempoNodes.back().bpm;
            if (size >= 4) slopes.push_back(localPeriod);
            if (!bpmInRange(60.0 / localPeriod)) return {};
            for (const auto interval : section) {
                const double relativeError = std::abs(interval / localPeriod - 1.0);
                if (relativeError > .22) return {};
                totalError += relativeError;
            }
            minLocal = std::min(minLocal, localPeriod);
            maxLocal = std::max(maxLocal, localPeriod);
            if (result.grid.tempoNodes.empty()
                || std::abs(result.grid.tempoNodes.back().bpm * localPeriod / 60. - 1.) > .001)
                result.grid.tempoNodes.push_back({pulseTimes[i], 60.0 / localPeriod, 0.f});
        }
        // Subtle ramps need sustained motion above the 20 ms frame noise.
        // Compare groups of successive local slopes rather than extremes.
        if ((maxLocal - minLocal) / period < .035) {
            if (slopes.size() < 6) return {};
            const auto group = slopes.size()/3;
            const auto avg = [&](std::size_t first) {
                return std::accumulate(slopes.begin()+first, slopes.begin()+first+group, 0.)/group;
            };
            const double initial = avg(0), middle = avg(group), last = avg(slopes.size()-group);
            if ((middle-initial)*(last-middle) < 0 || std::abs(last-initial)*group*beatsPerTempoNode < .060)
                return {};
        }
        evidence->tempoSupport = float(1. - double(repairedCount)/pulseTimes.size());
        evidence->timingSupport = float(1. - totalError/intervals.size());
        result.bpm = 60.0 / period;
        result.confidence = static_cast<float>(.85 * (1.0 - totalError / intervals.size()) + .15 * support)
            * (1.f - static_cast<float>(repairedCount) / pulseTimes.size());
        result.grid.type = BeatGridType::DynamicTempo;
        for (auto& node : result.grid.tempoNodes) node.confidence = result.confidence;
        for (double position : pulseTimes) {
            BeatMarker marker;
            marker.positionSec = position;
            result.beats.push_back(marker);
            beatIndices.push_back(static_cast<int>(beatIndices.size()));
        }
    }

    std::vector<int> observedDownbeats;
    for (const auto downbeat : peaks.downbeats) {
        const auto beat = std::lower_bound(predictions.begin(), predictions.end(), downbeat);
        if (beat == predictions.end() || *beat != downbeat) continue;
        const auto index = beat - predictions.begin();
        const auto pulse = constant ? lattice.indices[index] : static_cast<int>(pulseAtPrediction[index]);
        if (observedDownbeats.empty() || pulse > observedDownbeats.back())
            observedDownbeats.push_back(pulse);
    }
    constexpr int meter = 4;
    std::array<int, 4> bars {};
    for (const int pulse : observedDownbeats) ++bars[pulse % meter];
    const auto best = std::max_element(bars.begin(), bars.end());
    const int votes = static_cast<int>(observedDownbeats.size());
    if (result.beats.empty()) return {};
    constexpr float minimumBarConfidence = .42f;
    const bool neuralPhase = *best >= 2 && *best * 4 >= votes * 3;
    int firstDownbeat = ((static_cast<int>(best - bars.begin()) - beatIndices.front()) % meter + meter) % meter;
    for (auto& beat : result.beats) beat.confidence = result.confidence;
    if (neuralPhase) {
        const float barCoverage = std::min(1.f, float(*best * meter) / result.beats.size());
        result.downbeatConfidence = static_cast<float>(*best) / votes * barCoverage;
    } else {
        const auto accent = DownbeatDetector{}.detectAndAnnotate(features, result.beats);
        firstDownbeat = accent.phase;
        result.downbeatConfidence = accent.confidence;
        if (electronic) {
            const auto recurring = repeatedAccent(*electronic, result.beats);
            if (recurring.confidence >= .75f && recurring.confidence > result.downbeatConfidence) {
                firstDownbeat = recurring.phase;
                result.downbeatConfidence = recurring.confidence;
            }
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
        const int withinBar = (barPulse % meter + meter) % meter;
        beat.beatInBar = withinBar + 1;
        beat.barIndex = (barPulse - withinBar) / meter;
        beat.barNumber = beat.barIndex + 1;
        beat.isDownbeat = withinBar == 0 && (neuralPhase || result.downbeatConfidence >= minimumBarConfidence);
    }
    if (constant) {
        if (!validateBeatGrid(result.beats, result.bpm, duration).ok) return {};
        result.grid.tempoNodes.push_back({result.beats.front().positionSec, result.bpm, result.confidence});
    }
    if (!constant) {
        for (std::size_t i=1; i<result.beats.size(); ++i) {
            const double delta = result.beats[i].positionSec - result.beats[i-1].positionSec;
            if (delta <= 0 || !std::isfinite(delta) || result.beats[i].positionSec >= duration) return {};
        }
    }
    result.firstBeatSample = std::llround(result.beats.front().positionSec * features.sampleRate);
    result.phaseScore = support;
    return result;
}

} // namespace analysis::beat_this
