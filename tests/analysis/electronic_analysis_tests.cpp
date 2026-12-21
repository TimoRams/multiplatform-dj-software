#include "analysis/internal/ElectronicAnalysis.h"
#include "analysis/internal/FeatureAnalysis.h"
#include "analysis/internal/BeatAnalysis.h"
#include <juce_dsp/juce_dsp.h>
#include "audio/formats/AnalysisRead.h"
#include "stems/StemTrackData.h"
#include <iostream>
#include <cmath>
#include <numbers>
#include <functional>
#include <random>

namespace {
bool expect(bool value, const char* message) {
    if (!value) std::cerr << "FAIL: " << message << '\n';
    return value;
}
int referenceBeatPhase(std::span<const analysis::detail::PhaseHit> hits, double period)
{
    int bestPhase = 0;
    double bestScore = -1.0;
    for (int phase = 0; phase < analysis::detail::kPhaseCount; ++phase) {
        const double offset = phase * period / analysis::detail::kPhaseCount;
        double score = 0.0;
        for (const auto hit : hits) {
            const double error = std::remainder(hit.time - offset, period);
            score += hit.weight * std::exp(-0.5 * std::pow(error / 0.02, 2));
        }
        if (score > bestScore) {
            bestScore = score;
            bestPhase = phase;
        }
    }
    return bestPhase;
}
analysis::ElectronicFeatures pulseFeatures(double bpm, double duration, double offset = .173)
{
    analysis::ElectronicFeatures data;
    auto& f = data.rhythm;
    f.sampleRate = 44100; f.hopSize = 256; f.durationSec = duration;
    const auto frames = static_cast<std::size_t>(std::ceil(duration * 44100 / 256));
    f.onsetStrength.assign(frames, 0); f.lowSpectralFlux.assign(frames, 0);
    data.attacks.assign(static_cast<std::size_t>(std::ceil(duration / data.attackStep)), 0);
    data.bands.resize(frames);
    for (int i = 0;; ++i) {
        const double time = offset + i * 60.0 / bpm;
        if (time >= duration) break;
        const auto frame = std::min(frames - 1, static_cast<std::size_t>(std::llround(time * 44100 / 256)));
        f.onsetStrength[frame] = 1; f.lowSpectralFlux[frame] = 1;
        const auto attack = static_cast<std::size_t>(std::llround(time / data.attackStep + .5));
        if (attack < data.attacks.size()) data.attacks[attack] = 1;
        const auto offbeat = static_cast<std::size_t>((time + 30.0 / bpm) * 44100 / 256);
        if (offbeat < frames) f.onsetStrength[offbeat] = .15f;
    }
    return data;
}
class GeneratedReader final : public juce::AudioFormatReader {
public:
    GeneratedReader(double rate, double duration, std::function<float(double, int)> generator)
        : AudioFormatReader(nullptr, "generated"), signal(std::move(generator)) {
        sampleRate = rate; lengthInSamples = static_cast<juce::int64>(duration * rate);
        numChannels = 2; bitsPerSample = 32; usesFloatingPointData = true;
    }
    bool readSamples(int* const* output, int channels, int offset, juce::int64 start, int count) override {
        for (int c = 0; c < channels; ++c) if (output[c]) {
            auto* values = reinterpret_cast<float*>(output[c]);
            for (int i = 0; i < count; ++i)
                values[offset + i] = start + i >= 0 && start + i < lengthInSamples
                    ? signal((start + i) / sampleRate, c) : 0.0f;
        }
        return true;
    }
private:
    std::function<float(double, int)> signal;
};

analysis::ElectronicFeatures timelineFeatures(const std::vector<double>& times, double duration)
{
    auto data = pulseFeatures(120, duration);
    std::fill(data.rhythm.onsetStrength.begin(), data.rhythm.onsetStrength.end(), 0);
    std::fill(data.rhythm.lowSpectralFlux.begin(), data.rhythm.lowSpectralFlux.end(), 0);
    std::fill(data.attacks.begin(), data.attacks.end(), 0);
    for (double time : times) {
        const auto frame = static_cast<std::size_t>(std::llround(time * 44100 / 256));
        const auto hit = static_cast<std::size_t>(std::llround(time / data.attackStep + .5));
        if (frame < data.rhythm.onsetStrength.size()) {
            data.rhythm.onsetStrength[frame] = 1; data.rhythm.lowSpectralFlux[frame] = 1;
        }
        if (hit < data.attacks.size()) data.attacks[hit] = 1;
    }
    return data;
}
bool timelineMatches(const analysis::BeatGridFitResult& grid, const std::vector<double>& times,
                     double from, double to, double tolerance)
{
    std::vector<double> errors;
    for (double time : times) {
        if (time < from || time >= to) continue;
        double nearest = 1000;
        for (auto beat : grid.beats) nearest = std::min(nearest, std::abs(beat.positionSec - time));
        errors.push_back(nearest);
    }
    if (errors.empty()) return false;
    std::sort(errors.begin(), errors.end());
    std::cout << "timeline p95=" << errors[errors.size() * 95 / 100] << " nodes=" << grid.grid.tempoNodes.size() << '\n';
    return errors[errors.size() * 95 / 100] <= tolerance;
}
}

int main()
{
    bool ok = true;
    {
        struct ShortMp3 : juce::AudioFormatReader {
            ShortMp3() : AudioFormatReader(nullptr, "MP3 file") {
                usesFloatingPointData = true;
                numChannels = 1;
                lengthInSamples = sampleRate = 44100;
            }
            int missing = 800;
            bool readSamples(int* const* dest, int, int offset, juce::int64 start, int count) override {
                auto* samples = reinterpret_cast<float*>(dest[0]) + offset;
                for (int i = 0; i < count; ++i)
                    samples[i] = start+i < lengthInSamples-missing ? .3f : 0.f;
                return start+count <= lengthInSamples-missing;
            }
        } reader;
        juce::AudioBuffer<float> audio(2, 4100);
        ok &= expect(brockdj::audio::readAnalysisBuffer(reader, audio, 40000, 4100)
                     && audio.getSample(1, 3299)==.3f && audio.getSample(1, 3300)==0.f,
                     "MP3 tail lost valid samples or mono channel duplication");
        reader.missing = 3000;
        ok &= expect(!brockdj::audio::readAnalysisBuffer(reader, audio, 40000, 4100),
                     "A long decode failure was accepted as padding");
    }

    {
        std::mt19937_64 random(0xb10cULL);
        std::uniform_real_distribution<double> time(0.0, 3600.0);
        std::uniform_real_distribution<double> weight(0.01, 2.0);
        for (const double bpm : {30.0, 48.0, 96.0, 120.0, 128.1234, 255.0, 300.0}) {
            const double period = 60.0 / bpm;
            std::vector<analysis::detail::PhaseHit> hits;
            for (int trial = 0; trial < 16; ++trial) {
                hits.clear();
                const double timeOffset = trial % 2 == 0 ? 0.0 : 86400.0;
                for (int i = 0; i < 193; ++i)
                    hits.push_back({timeOffset + time(random), weight(random)});
                for (double phase : {0.0, 0.5, 63.5, 64.0, 127.5})
                    hits.push_back({600.0 * period
                                        + phase * period / analysis::detail::kPhaseCount, 1.0});
                ok &= expect(analysis::detail::selectBeatPhase(hits, period)
                                 == referenceBeatPhase(hits, period),
                             "optimized phase search matches the reference search");
            }

            hits.clear();
            for (int phase = 0; phase < analysis::detail::kPhaseCount; ++phase)
                hits.push_back({phase * period / analysis::detail::kPhaseCount, 1.0});
            ok &= expect(analysis::detail::selectBeatPhase(hits, period)
                             == referenceBeatPhase(hits, period),
                         "optimized phase search preserves ambiguous tie handling");

            for (double start : {0.0, 3600.0, 86400.0}) {
                hits = {{start + 64.5 * period / analysis::detail::kPhaseCount, 1.0}};
                ok &= expect(analysis::detail::selectBeatPhase(hits, period)
                                 == referenceBeatPhase(hits, period),
                             "optimized phase search preserves half-step ties");
            }
        }
    }
    {
        std::mt19937 random(0xb10c);
        std::uniform_real_distribution<float> sample(-1.0f, 1.0f);
        for (const int order : {10, 12}) {
            const int size = 1 << order;
            juce::dsp::FFT fft(order);
            std::vector<float> reference(size * 2), positive(size * 2);
            for (int i = 0; i < size; ++i)
                reference[i] = positive[i] = sample(random);
            fft.performFrequencyOnlyForwardTransform(reference.data(), false);
            fft.performFrequencyOnlyForwardTransform(positive.data(), true);
            float maxError = 0.0f;
            float maxMagnitude = 0.0f;
            for (int i = 0; i <= size / 2; ++i) {
                maxError = std::max(maxError, std::abs(reference[i] - positive[i]));
                maxMagnitude = std::max(maxMagnitude, std::abs(reference[i]));
            }
            ok &= expect(maxError <= 1.0e-5f * (1.0f + maxMagnitude),
                         "positive-frequency FFT preserves the original magnitudes");
        }
    }
    {
        analysis::AnalysisOptions options;
        options.minBpm = 64; options.maxBpm = 100;
        const auto grid = analysis::fitElectronicGrid(pulseFeatures(174, 120), options);
        ok &= expect(std::abs(grid.bpm - 87) < .02, "selected BPM range permits the half-time interpretation");
        options.minBpm = 200; options.maxBpm = 210;
        const auto excluded = analysis::fitElectronicGrid(pulseFeatures(250, 120), options);
        ok &= expect(excluded.bpm == 0 || (excluded.bpm >= 200 && excluded.bpm <= 210),
                     "attack regression cannot escape the selected BPM range");
    }
    for (const double bpm : {48.0, 60.0, 80.0, 96.0, 120.0, 127.97, 128.1234, 138.0, 150.0, 174.0, 200.0, 230.0, 250.0, 255.0}) {
        const auto data = pulseFeatures(bpm, 120);
        const auto grid = analysis::fitElectronicGrid(data);
        const auto quality = analysis::measureBeatGridQuality(grid, bpm, .173, 120);
        std::cout << "tempo " << bpm << " -> " << grid.bpm << " phase=" << quality.phaseErrorSec
                  << " drift=" << quality.maximumEndOfTrackDriftSec << " nodes=" << grid.grid.tempoNodes.size() << '\n';
        ok &= expect(std::abs(grid.bpm - bpm) < .02, "electronic tempo is correct without octave folding");
        ok &= expect(!grid.beats.empty() && quality.percentile95BeatErrorSec <= .005
                     && quality.maximumEndOfTrackDriftSec <= .005, "electronic grid stays within 5 ms");
        ok &= expect(grid.grid.type == TrackData::BeatGridType::ConstantTempo, "constant grid does not invent tempo changes");
        ok &= expect(grid.downbeatConfidence == 0, "a plain pulse train has no structural downbeat evidence");
    }
    {
        const auto data = pulseFeatures(128.1234, 600);
        const auto grid = analysis::fitElectronicGrid(data);
        const auto quality = analysis::measureBeatGridQuality(grid, 128.1234, .173, 600);
        ok &= expect(quality.maximumEndOfTrackDriftSec <= .005, "ten-minute fractional tempo does not drift or round");
    }
    {
        std::vector<double> beats;
        double time = .173;
        for (int i = 0; i < 128; ++i, time += 60.0 / 128) beats.push_back(time);
        const double cut = time;
        for (int i = 0; i < 256; ++i, time += 60.0 / 174) beats.push_back(time);
        const auto grid = analysis::fitElectronicGrid(timelineFeatures(beats, time));
        for (const auto node : grid.grid.tempoNodes)
            std::cout << "transition-node " << node.positionSec << " bpm=" << node.bpm << '\n';
        ok &= expect(grid.grid.type == analysis::BeatGridType::DynamicTempo
                     && timelineMatches(grid, beats, .173, time, .005), "128 to 174 transition keeps both settled grids");
        ok &= expect(timelineMatches(grid, beats, cut - 1, cut + 2, .015), "tempo cut is placed on supported beats");
    }
    {
        std::vector<double> beats;
        double time = .173;
        for (int i = 0; i < 128; ++i, time += .5) beats.push_back(time);
        const double rampStart = time;
        for (int i = 0; i < 64; ++i) { beats.push_back(time); time += .5 - .1 * (i + 1) / 64; }
        const double rampEnd = time;
        for (int i = 0; i < 128; ++i, time += .4) beats.push_back(time);
        const auto grid = analysis::fitElectronicGrid(timelineFeatures(beats, time));
        for (const auto node : grid.grid.tempoNodes)
            std::cout << "ramp-node " << node.positionSec << " bpm=" << node.bpm << '\n';
        ok &= expect(grid.grid.type == analysis::BeatGridType::DynamicTempo
                     && timelineMatches(grid, beats, rampStart, rampEnd, .010), "gradual tempo ramp preserves every measured interval");
    }
    for (bool rephase : {false, true}) {
        std::vector<double> beats;
        for (double time = .173; time < 32; time += .5) beats.push_back(time);
        for (double time = 48.173 + (rephase ? .11 : 0); time < 120; time += .5) beats.push_back(time);
        const auto grid = analysis::fitElectronicGrid(timelineFeatures(beats, 120));
        ok &= expect(timelineMatches(grid, beats, 48, 120, .005), "return after breakdown stays aligned");
        if (!rephase) ok &= expect(grid.grid.type == analysis::BeatGridType::ConstantTempo, "breakdown without phase change keeps a constant grid");
    }
    for (bool loudOffbeat : {false, true}) {
        auto data = pulseFeatures(128, 120);
        constexpr double period = 60.0 / 128;
        for (std::size_t frame = 0; frame < data.bands.size(); ++frame) {
            const double time = data.rhythm.frameToSeconds(frame);
            const int phrase = static_cast<int>(std::floor((time - .173 - 2 * period) / (16 * period)));
            for (int band = 0; band < 12; ++band)
                data.bands[frame][band] = phrase % 2 == 0 ? 1.0f : 4.0f;
        }
        if (loudOffbeat) {
            for (double time = .173 + period * .5; time < 120; time += period) {
                const auto hit = static_cast<std::size_t>(std::llround(time / data.attackStep + .5));
                data.attacks[hit] = 2;
                const auto frame = data.rhythm.secondsToFrame(time);
                data.rhythm.lowSpectralFlux[frame] = 1;
                data.rhythm.onsetStrength[frame] = 1.5f;
            }
        }
        const auto grid = analysis::fitElectronicGrid(data);
        std::cout << "structure offbeat=" << loudOffbeat << " bpm=" << grid.bpm << " first=" << (grid.beats.empty() ? -1 : grid.beats.front().positionSec)
                  << " bar-phase=" << (grid.beats.empty() ? -1 : grid.beats.front().beatInBar) << '\n';
        ok &= expect(std::abs(grid.bpm - 128) < .02, "loud offbeat does not change the metrical tempo");
        ok &= expect(!grid.beats.empty() && std::abs(grid.beats.front().positionSec - .173) < .005,
                     "structure puts the grid on the kick even with louder offbeat attacks");
        ok &= expect(grid.beats.size() > 2 && grid.beats[2].beatInBar == 1,
                     "arrangement changes identify the musical downbeat");
    }
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        GeneratedReader reader(rate, 24, [](double time, int c) {
            const double phase = std::fmod(time - .173 + 1000, .5);
            const double kick = phase < .04 ? std::sin(2 * std::numbers::pi * 1800 * phase) * std::exp(-phase * 220) : 0;
            return static_cast<float>((c == 0 ? 1 : -1) * kick);
        });
        const auto features = analysis::extractElectronicFeatures(reader);
        const auto grid = analysis::fitElectronicGrid(features);
        std::cout << "reader " << rate << " -> " << grid.bpm << '\n';
        ok &= expect(std::abs(grid.bpm - 120) < .03 && !grid.beats.empty(), "reader analysis survives antiphase stereo and resampling");
        ok &= expect(!grid.beats.empty() && std::abs(grid.beats.front().positionSec - .173) < .005,
                     "reader kick placement compensates filter and resampling timing");
    }
    // A short pickup, a fill, and a sustained drop at different offsets
    // from the old four-bar analysis windows. Keep the real grid timestamps.
    for (const int dropBar : {7, 8, 9, 10}) {
        constexpr double barDuration = 1.875; // 128 BPM
        constexpr double firstBeat = 0.125;
        constexpr int barCount = 24;
        const double duration = firstBeat + barCount * barDuration;
        const double drop = firstBeat + dropBar * barDuration;
        const double breakdown = firstBeat + 17 * barDuration;
        analysis::AnalysisFeatures features;
        features.sampleRate = 128;
        features.hopSize = 1;
        features.durationSec = duration;
        std::vector<TrackData::BeatMarker> beats;
        for (int beat = 0; beat < barCount * 4; ++beat) {
            TrackData::BeatMarker marker;
            marker.positionSec = firstBeat + beat * barDuration / 4;
            marker.isDownbeat = beat % 4 == 0;
            beats.push_back(marker);
        }
        for (int frame = 0; frame < duration * features.sampleRate; ++frame) {
            const double time = features.frameToSeconds(frame);
            const bool bassIn = time >= drop && time < breakdown;
            const bool fill = time >= drop - barDuration / 4 && time < drop;
            features.lowEnergy.push_back(bassIn ? 0.9f : 0.08f);
            features.rms.push_back(bassIn || fill ? 0.85f : 0.65f);
        }
        const auto parts = PhraseAnalyzer().analyze(features, beats, duration);
        ok &= expect(parts.size() == 3 && parts[1].label == QStringLiteral("Drop")
                      && parts[1].startTime == drop && parts[0].endTime == drop
                      && parts[1].endTime == breakdown && parts[2].startTime == breakdown
                      && parts.front().startTime == 0 && parts.back().endTime == duration,
                      "drop and bass exit should land on their downbeats through a pickup fill");
    }
    {
        // Compressed arrangement: constant loudness and bass, but a brighter
        // layer enters off the four-bar grid, then leaves. A one-bar fill
        // elsewhere should not create a section.
        constexpr double duration = 96.0;
        constexpr double entry = 34.0;
        constexpr double exit = 66.0;
        analysis::AnalysisFeatures features;
        features.sampleRate = 16;
        features.hopSize = 1;
        features.durationSec = duration;
        std::vector<TrackData::BeatMarker> beats;
        for (int i = 0; i < duration; i += 2) {
            TrackData::BeatMarker marker;
            marker.positionSec = i;
            marker.isDownbeat = true;
            beats.push_back(marker);
        }
        for (int i = 0; i < duration * features.sampleRate; ++i) {
            const double t = features.frameToSeconds(i);
            const bool bright = (entry <= t && t < exit) || (14 <= t && t < 16);
            features.rms.push_back(0.8f);
            features.lowEnergy.push_back(0.7f);
            features.midEnergy.push_back(bright ? 0.3f : 0.8f);
            features.highEnergy.push_back(bright ? 0.8f : 0.3f);
        }
        std::vector<double> phraseStarts;
        const auto parts = PhraseAnalyzer().analyze(features, beats, duration, &phraseStarts);
        ok &= expect(phraseStarts == std::vector<double>{entry, exit},
                      "content evidence should expose irregular changes and exclude periodic markers and fills");
        ok &= expect(parts.size() == 3 && parts[0].startTime == 0 && parts[0].endTime == entry
                      && parts[1].startTime == entry && parts[1].endTime == exit
                      && parts[2].startTime == exit && parts[2].endTime == duration
                      && std::all_of(parts.begin(), parts.end(), [](const auto& part) {
                          return part.label == QStringLiteral("Section");
                      }), "spectral changes survive equal-energy merging without invented roles or fill boundaries");
        std::fill(features.midEnergy.begin(), features.midEnergy.end(), 0.8f);
        std::fill(features.highEnergy.begin(), features.highEnergy.end(), 0.3f);
        const auto flat = PhraseAnalyzer().analyze(features, beats, duration, &phraseStarts);
        ok &= expect(flat.size() == 1 && flat.front().label == QStringLiteral("Section")
                      && flat.front().endTime == duration && phraseStarts.empty(),
                      "flat material should not get invented phrase boundaries");
    }
    {
        constexpr int bars = 28;
        constexpr double duration = bars * 2.0;
        constexpr double entry = 18.0, exit = 38.0;
        std::vector<TrackData::BeatMarker> beats;
        for (int bar = 0; bar < bars; ++bar) {
            TrackData::BeatMarker marker;
            marker.positionSec = bar * 2.0;
            marker.isDownbeat = true;
            beats.push_back(marker);
        }
        GeneratedReader reader(44100, duration, [=](double t, int) {
            constexpr std::array<double, 4> a{261.626, 329.628, 391.995, 493.883};
            constexpr std::array<double, 4> b{277.183, 349.228, 415.305, 466.164};
            const auto& progression = t >= entry && t < exit ? b : a;
            const double phase = 2 * std::numbers::pi * t;
            return static_cast<float>(0.3 * std::sin(70 * phase)
                + 0.3 * std::sin(progression[static_cast<int>(t / 2) % 4] * phase));
        });
        for (auto features : {analysis::extractElectronicFeatures(reader).rhythm,
                              analysis::AnalysisFeatureExtractor().extract(reader)}) {
            // Hold the old cues fixed to prove that harmony, not timbre or
            // loudness, finds the two off-grid arrangement changes.
            std::fill(features.rms.begin(), features.rms.end(), 0.8f);
            std::fill(features.lowEnergy.begin(), features.lowEnergy.end(), 0.7f);
            std::fill(features.midEnergy.begin(), features.midEnergy.end(), 0.6f);
            std::fill(features.highEnergy.begin(), features.highEnergy.end(), 0.3f);
            const auto parts = PhraseAnalyzer().analyze(features, beats, duration);
            ok &= expect(parts.size() == 3 && parts[0].endTime == entry
                          && parts[1].startTime == entry && parts[1].endTime == exit
                          && parts[2].startTime == exit && parts[2].endTime == duration,
                          "repeating pitch patterns separate A/B/A without splitting each chord");
            features.harmony.clear();
            const auto noHarmony = PhraseAnalyzer().analyze(features, beats, duration);
            ok &= expect(noHarmony.size() == 1, "equal-energy passages need harmony to separate");
        }
    }
    {
        constexpr std::array<int, 4> a{0, 5, 7, 9};
        for (const bool rotated : {false, true}) {
            const std::array<int, 4> b = rotated ? std::array<int, 4>{5, 7, 9, 0}
                                                : std::array<int, 4>{0, 7, 5, 9};
            analysis::AnalysisFeatures features;
            features.sampleRate = 64;
            features.hopSize = 1;
            std::vector<TrackData::BeatMarker> beats;
            int start = 0;
            for (int bar = 0; bar < 40; ++bar) {
                TrackData::BeatMarker marker;
                marker.positionSec = features.frameToSeconds(start);
                marker.isDownbeat = true;
                beats.push_back(marker);
                const auto& pattern = bar >= 12 && bar < 28 ? b : a;
                const int frames = 116 + (bar % 5) * 6;
                for (int i = 0; i < frames; ++i) {
                    features.rms.push_back(0.8f);
                    features.lowEnergy.push_back(0.7f);
                    if (i % 8 == 4) {
                        analysis::AnalysisFeatures::HarmonicFrame frame;
                        frame.timeSec = features.frameToSeconds(start + i);
                        frame.pitchClasses[pattern[bar % 4]] = 1.0f;
                        features.harmony.push_back(frame);
                    }
                }
                start += frames;
            }
            const auto parts = PhraseAnalyzer().analyze(features, beats, features.frameToSeconds(start));
            if (rotated) {
                ok &= expect(parts.size() == 1, "a rotation of a repeating progression is not a new part");
            } else {
                ok &= expect(parts.size() == 3 && parts[0].endTime == beats[12].positionSec
                              && parts[1].startTime == beats[12].positionSec
                              && parts[1].endTime == beats[28].positionSec
                              && parts[2].startTime == beats[28].positionSec,
                              "reordered chords split on actual downbeats despite changing bar lengths");
            }
        }
    }
    {
        // A quiet bass line continues while midrange harmonies enter and
        // leave. The tempo changes after the entry; use the supplied grid.
        std::vector<TrackData::BeatMarker> beats;
        double time = 0.125;
        for (int beat = 0; beat < 80; ++beat) {
            TrackData::BeatMarker marker;
            marker.positionSec = time;
            marker.isDownbeat = beat % 4 == 0;
            beats.push_back(marker);
            time += beat < 32 ? 0.5 : 0.46875;
        }
        const double entry = beats[28].positionSec;
        const double exit = beats[60].positionSec;
        GeneratedReader reader(44100, time, [=](double t, int) {
            const double phase = 2 * std::numbers::pi * t;
            double value = 0.10 * std::sin(82 * phase);
            if (t >= entry && t < exit)
                value += 0.35 * std::sin(440 * phase) + 0.28 * std::sin(660 * phase);
            return static_cast<float>(value);
        });
        for (const auto& features : {analysis::extractElectronicFeatures(reader).rhythm,
                                     analysis::AnalysisFeatureExtractor().extract(reader)}) {
            const auto parts = PhraseAnalyzer().analyze(features, beats, time);
            ok &= expect(std::any_of(parts.begin(), parts.end(), [=](const TrackSegment& part) {
                return part.startTime == entry && part.endTime == exit;
            }), "a sustained midrange entry over steady bass follows both actual downbeats");
        }
    }
    {
        // Equal-power bass and treble passages in antiphase stereo. Both
        // passages must register as audible, even when the bass disappears.
        GeneratedReader reader(44100, 4, [](double time, int channel) {
            const double hz = time < 2 ? 100 : 4000;
            return static_cast<float>((channel == 0 ? .5 : -.5) * std::sin(2 * std::numbers::pi * hz * time));
        });
        const auto rhythm = analysis::extractElectronicFeatures(reader).rhythm;
        const auto bass = rhythm.secondsToFrame(1), treble = rhythm.secondsToFrame(3);
        ok &= expect(treble < rhythm.rms.size() && treble < rhythm.lowEnergy.size()
                     && rhythm.rms[treble] > 0.7f * rhythm.rms[bass]
                     && rhythm.lowEnergy[treble] < 0.1f * rhythm.lowEnergy[bass],
                     "broadband loudness remains audible in a bassless passage");
    }
    {
        using namespace brockdj::stems;
        for (const int rate : {22050, 44100, 48000}) {
            const int length = rate * 5 + 13;
            StemTrackData stem(17, rate, length);
            for (int i = 0; i < length; ++i) {
                const double t = i / double(rate);
                const auto tone = [t](double hz) { return .13f * float(std::sin(2 * std::numbers::pi * hz * t)); };
                const auto chord = tone(261.626) + tone(329.628) + tone(391.995);
                stem.write(StoredStem::Melody, 0, i, chord);
                stem.write(StoredStem::Melody, 1, i, -chord);
                stem.write(StoredStem::Drums, 0, i, tone(277.183));
            }
            analysis::StemHarmony read(rate, length);
            auto raw = std::span<const std::int16_t>(stem.rawSamples());
            while (!raw.empty()) {
                const auto chunk = raw.first(std::min<std::size_t>(raw.size(), 1507));
                ok &= expect(!read.completeBlocks(), "incomplete planar source cannot provide key evidence");
                read.append(chunk);
                raw = raw.subspan(chunk.size());
            }
            const auto* blocks = read.completeBlocks();
            ok &= expect(blocks && (*blocks)[0].size() == 2 && (*blocks)[0][0].energy > 0
                         && (*blocks)[1][0].energy == 0 && (*blocks)[2][0].energy == 0,
                         "stem ordering, chunk boundaries, drum exclusion and phase independence");
            if (!blocks) continue;
            analysis::ElectronicFeatures f;
            f.chroma = (*blocks)[0][0].chroma;
            ok &= expect(analysis::detectElectronicKey(f).camelot == "8B", "melody chroma preserves C major");
        }
    }
    {
        // A single weak parallel-minor reading between two stable C major
        // passages is only bridged with independent supporting evidence.
        analysis::ElectronicFeatures f;
        f.rhythm.durationSec = 20;
        std::array<double,36> major{};
        major[0] = 1; major[12] = .8; major[21] = .85;
        f.chroma = major;
        f.localChroma.assign(5, major);
        f.localChroma[2][9] = .8;
        f.localChroma[2][12] = .55;
        analysis::StemHarmony::Blocks support;
        support[0].assign(5, {major, 1});
        support[2].assign(5, {major, 1});
        const auto plain = analysis::detectElectronicKey(f);
        const auto fused = analysis::detectElectronicKey(f, &support);
        ok &= expect(plain.evidence.value("regions").toList().size() == 2
                     && fused.evidence.value("regions").toList().size() == 1
                     && fused.evidence.value("stemBackedRepairs").toInt() == 1,
                     "sustained stem evidence resolves an isolated ambiguous key");
        support[2][2].energy = .00001;
        ok &= expect(analysis::detectElectronicKey(f, &support).evidence.value("regions").toList().size() == 2,
                     "weak vocal leakage cannot override a disputed block");
        f.localChroma[2] = {};
        support[2][2].energy = 1;
        ok &= expect(analysis::detectElectronicKey(f, &support).evidence.value("regions").toList().size() == 2,
                     "silent regions stay unknown");
    }
    {
        GeneratedReader modulation(44100, 32, [](double t, int channel) {
            double sample = 0;
            const int root = t < 16 ? 0 : 7;
            for (int note : {0, 4, 7}) {
                const double hz = 130.81278265 * std::pow(2., (root + note) / 12.);
                sample += .18 * std::sin(2 * std::numbers::pi * hz * t)
                        + .03 * std::sin(4 * std::numbers::pi * hz * t);
            }
            return static_cast<float>(channel ? -sample : sample);
        });
        const auto key = analysis::detectElectronicKey(analysis::extractElectronicFeatures(modulation));
        const auto regions = key.evidence.value("regions").toList();
        ok &= expect(key.evidence.value("scores").toList().size() == 24 && regions.size() == 2
            && regions.front().toMap().value("root").toInt() == 0
            && regions.back().toMap().value("root").toInt() == 7
            && regions.back().toMap().value("start").toDouble() == 16.,
            "sustained antiphase C to G modulation preserves the regional keys");
    }
    for (int root = 0; root < 12; ++root)
    for (bool minor : {false, true}) {
        GeneratedReader reader(44100, 6, [root, minor](double time, int channel) {
            const double tonic = 130.81278265 * std::pow(2.0, root / 12.0);
            double value = 0;
            for (const int semitone : {0, minor ? 3 : 4, 7}) {
                const double hz = tonic * std::pow(2.0, semitone / 12.0);
                value += .18 * std::sin(2 * std::numbers::pi * hz * time)
                    + .03 * std::sin(4 * std::numbers::pi * hz * time);
            }
            return static_cast<float>(channel == 0 ? value : -value);
        });
        const auto key = analysis::detectElectronicKey(analysis::extractElectronicFeatures(reader));
        const int anchor = minor ? 8 : 11;
        const QString expected = QString::number((((root - anchor + 12) % 12) * 7) % 12 + 1)
            + (minor ? QLatin1String("A") : QLatin1String("B"));
        std::cout << "key " << expected.toStdString() << " -> " << key.camelot.toStdString() << '\n';
        ok &= expect(key.camelot == expected, "EDM key matches an unambiguous major/minor reference");
    }
    {
        for (double detune : {-0.30, 0.30}) {
            GeneratedReader reader(44100, 6, [detune](double time, int channel) {
                double value = 0;
                for (int note : {0, 3, 7}) {
                    const double hz = 130.81278265 * std::pow(2.0, (note + detune) / 12);
                    value += .2 * std::sin(2 * std::numbers::pi * hz * time);
                }
                return channel == 1 ? static_cast<float>(value) : 0.0f;
            });
            ok &= expect(analysis::detectElectronicKey(analysis::extractElectronicFeatures(reader)).camelot == QLatin1String("5A"),
                         "EDM key tolerates detuning and right-only harmonic content");
        }
        GeneratedReader lateHarmony(44100, 96, [](double time, int) {
            if (time < 90) return 0.0f;
            return static_cast<float>(.2 * std::sin(2 * std::numbers::pi * 130.81278265 * time)
                + .2 * std::sin(2 * std::numbers::pi * 155.56349186 * time)
                + .2 * std::sin(2 * std::numbers::pi * 195.99771799 * time));
        });
        ok &= expect(analysis::detectElectronicKey(analysis::extractElectronicFeatures(lateHarmony)).camelot == QLatin1String("5A"),
                     "key detection reads tonal content beyond the old ninety-second cutoff");
        GeneratedReader noise(44100, 6, [](double time, int channel) {
            std::uint32_t value = static_cast<std::uint32_t>(time * 44100) + channel * 19471u;
            value ^= value >> 16; value *= 0x7feb352du; value ^= value >> 15; value *= 0x846ca68bu; value ^= value >> 16;
            return static_cast<float>(static_cast<std::int32_t>(value)) / 2147483648.0f * .2f;
        });
        ok &= expect(analysis::detectElectronicKey(analysis::extractElectronicFeatures(noise)).camelot.isEmpty(),
                     "unpitched noise has no invented musical key");
    }
    {
        GeneratedReader silence(44100, 3, [](double, int) { return 0.0f; });
        const auto features = analysis::extractElectronicFeatures(silence);
        ok &= expect(analysis::detectElectronicKey(features).camelot.isEmpty()
                     && analysis::fitElectronicGrid(features).beats.empty(), "silence produces no invented grid or key");
        int checks = 0;
        GeneratedReader cancelled(44100, 600, [](double, int) { return .2f; });
        const auto aborted = analysis::extractElectronicFeatures(cancelled, [&] { return ++checks < 3; });
        ok &= expect(checks == 3 && aborted.attacks.empty(), "cancelled extraction returns no partial result");
    }
    return ok ? 0 : 1;
}
