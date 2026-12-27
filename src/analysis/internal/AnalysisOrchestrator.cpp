#include "analysis/internal/AnalysisOrchestrator.h"
#include "analysis/internal/PhraseLayoutSegments.h"
#include "analysis/internal/FeatureAnalysis.h"
#include "analysis/AnalysisTypes.h"
#include "analysis/internal/BeatAnalysis.h"
#include "analysis/internal/ElectronicAnalysis.h"
#if BROCKDJ_HAS_LINKSEG
#include "analysis/internal/StructureFusion.h"
#endif
#if BROCKDJ_HAS_BEAT_THIS
#include "analysis/neural/BeatThis.h"
#include "analysis/neural/BeatThisGrid.h"
#endif
#include <keyfinder/keyfinder.h>
#include <keyfinder/audiodata.h>
#include <QCoreApplication>
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace analysis_internal {

bool runAnalysisOrchestrator(const AnalysisOrchestratorInput& input)
{
    auto* m_trackData = input.trackData;
    auto& reader = input.reader;
    auto& thread = input.thread;
    const int m_pointsPerSecond = input.pointsPerSecond;
    const juce::int64 totalSamples = input.totalSamples;
    const double sampleRate = input.sampleRate;
    const double duration = input.duration;
    const bool haveFullWaveform = input.haveFullWaveform;
    if (!input.analyzeBeatGrid && !input.analyzeKey && !input.analyzePhrases) return true;

    auto threadShouldExit = [&]() { return thread.threadShouldExit(); };
    const auto cooperateWithAudio = [&]() {
        while (!threadShouldExit() && input.backgroundWorkPaused
               && input.backgroundWorkPaused()) {
            juce::Thread::sleep(4);
        }
        return !threadShouldExit();
    };

    const auto protectedGrid = m_trackData->getBeatGridInfo().protectedFromAnalysis();
    const bool analyzeGrid = input.analyzeBeatGrid && !protectedGrid;
    const auto text = [](const char* message) {
        return QCoreApplication::translate("TrackAnalysis", message);
    };
    if (protectedGrid && input.analyzeBeatGrid)
        m_trackData->reportBeatResult(text("Protected beatgrid kept"));
    const auto selectedEngine = analysis::beatEngineName(input.options.beatEngine);
    std::optional<analysis::StemHarmony> harmony;
    const analysis::StemHarmony::Blocks* harmonicBlocks = nullptr;
#if BROCKDJ_HAS_LINKSEG
    std::optional<analysis::vocal::Timeline> stemTimeline;
    const auto readStems = [&]() -> const analysis::vocal::Timeline& {
        if (!stemTimeline) {
            std::function<void(std::span<const std::int16_t>)> consume;
            if (input.analyzeKey && input.options.profile == analysis::AnalysisProfile::Electronic
                && input.options.beatEngine != analysis::BeatEngine::Classic) {
                m_trackData->reportStage(text("Checking vocals and key from existing stems"));
                harmony.emplace(sampleRate, totalSamples);
                consume = [&](auto pcm) { harmony->append(pcm); };
            }
            stemTimeline = analysis::vocal::readTimeline(input.vocalStems, sampleRate,
                                                         totalSamples, cooperateWithAudio, consume);
            if (stemTimeline->completePcm && harmony) harmonicBlocks = harmony->completeBlocks();
            if (input.vocalDiagnostics) input.vocalDiagnostics(*stemTimeline);
        }
        return *stemTimeline;
    };
#endif
    const auto analyzeStructure = [&](const analysis::AnalysisFeatures& features) {
        m_trackData->reportStage(text("Analyzing musical phrases"));
        const auto grid = m_trackData->getBeatGrid();
        std::vector<double> phraseStarts;
        auto dsp = PhraseAnalyzer{}.analyze(features, grid, duration, &phraseStarts);
        const auto attachPhrases = [&](TrackSegment& section) {
            if (section.label == QLatin1String("Silence")) return;
            // The interval is open at each end so one transition appears at
            // only one level, even when the detectors pick nearby timestamps.
            const auto first = std::upper_bound(phraseStarts.begin(), phraseStarts.end(), section.startTime + 0.25);
            const auto last = std::lower_bound(first, phraseStarts.end(), section.endTime - 0.25);
            // Boundaries that were merged into this part (see layoutPhrases) stay phrase starts.
            auto starts = section.phraseStarts;
            for (auto it = first; it != last; ++it) {
                const bool known = std::ranges::any_of(starts, [&](double start) { return std::abs(start - *it) < 1.0; });
                if (!known) starts.push_back(*it);
            }
            std::sort(starts.begin(), starts.end());
            section.phraseStarts = std::move(starts);
        };
#if BROCKDJ_HAS_LINKSEG
        if (input.options.beatEngine != analysis::BeatEngine::Classic && grid.size() >= 4
            && std::ranges::any_of(features.rms, [](float value) { return value > 1e-5f; })) {
            std::vector<double> beats;
            beats.reserve(grid.size());
            for (const auto& marker : grid)
                if (marker.isBeat) beats.push_back(marker.positionSec);
            const auto neural = analysis::linkseg::analyze(reader, beats, duration,
                cooperateWithAudio, threadShouldExit, [&](bool inference, double) {
                    m_trackData->reportStage(inference
                        ? text("LinkSeg · Detecting song sections")
                        : text("LinkSeg · Preparing beat windows"));
                });
            if (threadShouldExit()) return;
            if (!neural.sections.empty()) {
                m_trackData->reportStage(text("Merging song sections and vocal activity"));
                const auto& vocals = readStems();
                if (threadShouldExit()) return;
                auto sections = analysis::fuseStructure(neural, features, dsp, vocals);
                sections = analysis::layoutPhrases(std::move(sections), grid, duration,
                    [&vocals](double start, double end) {
                        auto voice = analysis::vocalEvidence(vocals.summarize(start, end));
                        voice.insert(QStringLiteral("source"), QString::fromLatin1(vocals.source));
                        return voice;
                    });
                for (auto& section : sections) {
                    if (!cooperateWithAudio()) return;
                    attachPhrases(section);
                    analysis::addVocalPhrases(section, grid, vocals);
                }
                m_trackData->setSegmentsData(std::move(sections));
                return;
            }
            if (!neural.error.isEmpty()) qWarning() << "[LinkSeg]" << neural.error;
            m_trackData->reportStage(text("Phrase analysis · DSP fallback"));
        }
#endif
        dsp = analysis::layoutPhrases(std::move(dsp), grid, duration);
        for (auto& segment : dsp) {
            segment.analysisSource = QStringLiteral("brockdj-phrase-dsp-v7");
            attachPhrases(segment);
        }
        m_trackData->setSegmentsData(std::move(dsp));
    };
    QString neuralFailure;
    const auto reportClassic = [&](bool fitted) {
        auto result = fitted ? text("Classic DSP · Beatgrid created")
            : m_trackData->hasBeatGrid() ? text("Existing beatgrid kept")
                                         : text("No valid beatgrid detected");
        if (!neuralFailure.isEmpty())
            result += QStringLiteral(" · ") + neuralFailure;
        m_trackData->reportBeatResult(std::move(result));
    };
    auto classicOptions = input.options;
    classicOptions.beatEngine = analysis::BeatEngine::Classic;
    std::optional<analysis::BeatGridFitResult> dspGrid;
    const auto tryNeuralGrid = [&](const analysis::AnalysisFeatures& features, double start, double span,
                                   const analysis::ElectronicFeatures* electronic = nullptr) {
#if BROCKDJ_HAS_BEAT_THIS
        using namespace analysis::beat_this;
        if (!analyzeGrid || input.options.beatEngine == analysis::BeatEngine::Classic) return false;
        const auto began = std::chrono::steady_clock::now();
        const auto prediction = analyze(reader, input.options.beatEngine, cooperateWithAudio,
            [&](double progress) { m_trackData->reportAnalysisProgress(start + span * progress, true); },
            threadShouldExit, [&](WindowStage stage, int current, int total) {
                QString step;
                switch (stage) {
                case WindowStage::Features: step = text("Computing log-mel features"); break;
                case WindowStage::Waiting: step = text("Auf Inferenzplatz warten"); break;
                case WindowStage::Model: step = text("Verifying and loading model"); break;
                case WindowStage::Inference: step = text("Detecting beats and downbeats"); break;
                }
                m_trackData->reportStage(text("%1 · %2 · Window %3/%4")
                    .arg(selectedEngine, step).arg(current).arg(total));
            });
        if (threadShouldExit()) return false;
        QVariantMap diagnostics {
            {QStringLiteral("selectedEngine"), input.options.beatEngine == analysis::BeatEngine::Full
                  ? QStringLiteral("final0") : QStringLiteral("small0")},
            {QStringLiteral("modelPath"), modelPath(input.options.beatEngine)},
            {QStringLiteral("runtimeVersion"), runtimeVersion()},
            {QStringLiteral("sourceSampleRate"), reader.sampleRate},
            {QStringLiteral("resampledSamples"), prediction.resampledSamples},
            {QStringLiteral("melFrames"), static_cast<int>(prediction.beatLogits.size())},
            {QStringLiteral("inferenceWindows"), prediction.windows},
            {QStringLiteral("frontendSeconds"), prediction.frontendSeconds},
            {QStringLiteral("inferenceSeconds"), prediction.inferenceSeconds}
        };
        if (prediction.error.isEmpty()) {
            m_trackData->reportStage(text("%1 · Evaluating beat and downbeat candidates").arg(selectedEngine));
            const auto peaks = decode(prediction);
            m_trackData->reportStage(text("%1 · Fitting and verifying beatgrid").arg(selectedEngine));
            if (electronic) dspGrid = analysis::fitElectronicGrid(*electronic, classicOptions, cooperateWithAudio);
            if (!cooperateWithAudio()) return false;
            FitEvidence evidence;
            auto fitted = fitGrid(peaks, features, input.options, duration, electronic,
                                  dspGrid ? &*dspGrid : nullptr, &evidence);
            diagnostics.insert("dspBpm", evidence.dspBpm);
            diagnostics.insert("rawMedianBpm", evidence.neuralBpm);
            diagnostics.insert("pulseFactor", evidence.subdivision == -2 ? .5 : double(evidence.subdivision));
            diagnostics.insert("removedPeaks", evidence.removed);
            diagnostics.insert("attackPhaseRefined", evidence.acousticPhase);
            if (fitted.grid.type == TrackData::BeatGridType::ConstantTempo)
                diagnostics.insert("medianResidualMs", evidence.residualMs);
            diagnostics.insert(QStringLiteral("provider"), QStringLiteral("CPU"));
            diagnostics.insert(QStringLiteral("beatCount"), static_cast<int>(peaks.beats.size()));
            diagnostics.insert(QStringLiteral("downbeatCount"), static_cast<int>(peaks.downbeats.size()));
            if (!fitted.beats.empty()) {
                diagnostics.insert(QStringLiteral("actualEngine"), input.options.fingerprint());
                diagnostics.insert(QStringLiteral("finalBpm"), fitted.bpm);
                diagnostics.insert(QStringLiteral("gridType"), fitted.grid.type == TrackData::BeatGridType::DynamicTempo
                    ? QStringLiteral("dynamic") : QStringLiteral("constant"));
                diagnostics.insert(QStringLiteral("gridConfidence"), fitted.confidence);
                diagnostics.insert(QStringLiteral("downbeatConfidence"), fitted.downbeatConfidence);
                diagnostics.insert(QStringLiteral("totalSeconds"),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
                publishDiagnostics(std::move(diagnostics));
                const auto firstSample = static_cast<qint64>(std::llround(fitted.beats.front().positionSec * sampleRate));
                analysis::ConfidenceInfo confidence;
                confidence.bpmConfidence = evidence.tempoSupport;
                confidence.beatConfidence = evidence.timingSupport;
                confidence.gridConfidence = fitted.confidence;
                confidence.downbeatConfidence = fitted.downbeatConfidence;
                qInfo() << "[Beat This]" << input.options.fingerprint() << "CPU windows=" << prediction.windows
                        << "beats=" << peaks.beats.size() << "downbeats=" << peaks.downbeats.size()
                        << "final BPM=" << fitted.bpm << "grid type=" << static_cast<int>(fitted.grid.type)
                        << "confidence=" << fitted.confidence
                        << "downbeat confidence=" << fitted.downbeatConfidence
                        << "frontend seconds=" << prediction.frontendSeconds
                        << "inference seconds=" << prediction.inferenceSeconds
                        << "seconds=" << std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
                m_trackData->setBpmData(fitted.bpm, firstSample, sampleRate, std::move(fitted.beats),
                                        confidence, std::move(fitted.grid));
                m_trackData->markBeatAnalysis(input.options);
                m_trackData->reportBeatResult(text("%1 · Beatgrid created · %2 windows")
                    .arg(selectedEngine).arg(prediction.windows));
                return true;
            }
        }
        const bool preservePrevious = m_trackData->hasAnalyzedBeatGrid();
        const auto reason = prediction.error.isEmpty()
            ? QStringLiteral("Neural predictions did not pass grid validation") : prediction.error;
        diagnostics.insert(QStringLiteral("fallbackReason"), reason);
        diagnostics.insert(QStringLiteral("actualEngine"), preservePrevious
            ? QStringLiteral("Existing grid") : QStringLiteral("Classic DSP"));
        publishDiagnostics(std::move(diagnostics));
        neuralFailure = prediction.error.isEmpty()
            ? text("%1 · Predictions failed the grid check").arg(selectedEngine)
            : text("%1 · %2").arg(selectedEngine, reason);
        m_trackData->reportBeatResult(preservePrevious
            ? text("Existing beatgrid kept · %1").arg(neuralFailure)
            : text("Switching to Classic DSP · %1").arg(neuralFailure));
        qWarning() << "[Beat This]" << input.options.fingerprint() << reason
                   << "duration=" << duration
                   << (preservePrevious ? "retaining existing grid" : "using Classic DSP");
        if (preservePrevious)
            m_trackData->markHybridFallback(input.options);
        return preservePrevious;
#else
        Q_UNUSED(features);
        Q_UNUSED(start);
        Q_UNUSED(span);
        Q_UNUSED(electronic);
        if (analyzeGrid && input.options.beatEngine != analysis::BeatEngine::Classic) {
            neuralFailure = text("%1 is not available in this build").arg(selectedEngine);
            if (m_trackData->hasAnalyzedBeatGrid()) {
                m_trackData->reportBeatResult(text("Existing beatgrid kept · %1").arg(neuralFailure));
                m_trackData->markHybridFallback(input.options);
                return true;
            }
        }
        return false;
#endif
    };

    const bool neuralRequested = analyzeGrid && input.options.beatEngine != analysis::BeatEngine::Classic;
    const double featureStart = neuralRequested && haveFullWaveform ? .05 : .62;
    const double featureEnd = neuralRequested ? (haveFullWaveform ? .26 : .72)
        : (input.options.profile == analysis::AnalysisProfile::Electronic ? .85 : .79);
    const auto featureProgress = [m_trackData, featureStart, featureEnd](double fraction) {
        m_trackData->reportAnalysisProgress(std::lerp(featureStart, featureEnd, fraction), true);
    };

    if (input.options.profile == analysis::AnalysisProfile::Electronic) {
        m_trackData->reportStage(text("Computing rhythm and timbre features"));
        const auto features = analysis::extractElectronicFeatures(reader, cooperateWithAudio, featureProgress);
        if (!cooperateWithAudio()) return false;
        const bool neuralHandled = tryNeuralGrid(features.rhythm, featureEnd, .93 - featureEnd, &features);
        if (!cooperateWithAudio()) return false;
        if (analyzeGrid && !neuralHandled) {
            m_trackData->reportStage(text("Classic DSP · Calculating tempo and beatgrid"));
            auto fitted = dspGrid ? std::move(*dspGrid) : analysis::fitElectronicGrid(features, classicOptions, cooperateWithAudio);
            if (!cooperateWithAudio()) return false;
            const bool validGrid = fitted.bpm > 0.0 && !fitted.beats.empty();
            if (validGrid) {
                analysis::ConfidenceInfo confidence;
                confidence.bpmConfidence = confidence.beatConfidence = confidence.gridConfidence = fitted.confidence;
                confidence.downbeatConfidence = fitted.downbeatConfidence;
                const qint64 first = static_cast<qint64>(std::llround(fitted.beats.front().positionSec * sampleRate));
                m_trackData->setBpmData(fitted.bpm, first, sampleRate, std::move(fitted.beats), confidence, std::move(fitted.grid));
                m_trackData->markBeatAnalysis(classicOptions);
                if (neuralRequested)
                    m_trackData->markHybridFallback(input.options);
            }
            reportClassic(validGrid);
        }
        if (input.analyzePhrases) {
            analyzeStructure(features.rhythm);
        }
        m_trackData->reportAnalysisProgress(.94, true);
        if (input.analyzeKey) {
#if BROCKDJ_HAS_LINKSEG
            if (input.options.beatEngine != analysis::BeatEngine::Classic
                && (input.vocalStems.live || !input.vocalStems.cacheDirectory.empty()))
                readStems();
            if (!cooperateWithAudio()) return false;
#endif
            m_trackData->reportStage(text("Detecting key"));
            auto key = analysis::detectElectronicKey(features, harmonicBlocks);
#if BROCKDJ_HAS_LINKSEG
            if (harmonicBlocks) key.evidence.insert("stemSource", QString::fromLatin1(stemTimeline->source));
#endif
            if (!key.camelot.isEmpty()) {
                m_trackData->setKeyData(key.camelot, key.evidence);
                m_trackData->markKeyAnalysis(input.options);
            }
        }
        return cooperateWithAudio();
    }

    m_trackData->reportAnalysisProgress(featureStart, true);
    if (!cooperateWithAudio())
        return false;

    if (input.analyzeBeatGrid || input.analyzePhrases) {
        m_trackData->reportStage(text("Computing rhythm and timbre features"));
        analysis::AnalysisFeatureExtractor::Options featOpts;
        featOpts.frameSize = 2048;
        // 512 samples gives the grid a roughly 12 ms temporal resolution at
        // 44.1 kHz (instead of ~23 ms) and avoids basing a long track's tempo
        // solely on its intro.
        featOpts.hopSize = 512;
        featOpts.maxDurationSec = 0.0;
        analysis::AnalysisFeatureExtractor featureExtractor(featOpts);
        const auto options = input.options.normalized();
        analysis::TempoEstimator tempoEstimator({options.minBpm, options.maxBpm, 70.0, 180.0});
        analysis::BeatTracker beatTracker;
        analysis::BeatGridFitter gridFitter;
        analysis::DownbeatDetector downbeatDetector;

        auto features = featureExtractor.extract(reader, &thread, featureProgress, input.backgroundWorkPaused);
        if (threadShouldExit()) return false;
        if (!cooperateWithAudio()) return false;

        m_trackData->reportAnalysisProgress(featureEnd, true);

        const bool neuralHandled = tryNeuralGrid(features, featureEnd, .88 - featureEnd);
        if (!cooperateWithAudio()) return false;
        if (analyzeGrid && !neuralHandled) {
            m_trackData->reportStage(text("Classic DSP · Calculating tempo and beatgrid"));
            const auto tempo = tempoEstimator.estimate(features);

            struct CandidateGrid final {
                double bpm = 0.0;
                double tempoPrior = 0.0;
                double combined = -1.0;
                analysis::BeatTrackingResult tracked;
                analysis::BeatGridFitResult fitted;
            };
            const auto evaluateCandidate = [&](double candidateBpm, double tempoPrior) {
                CandidateGrid candidate;
                candidate.bpm = candidateBpm;
                candidate.tempoPrior = tempoPrior;
                candidate.tracked = beatTracker.track(features, candidateBpm);
                double refinedBpm = candidateBpm;
                if (candidate.tracked.beats.size() >= 8) {
                    const double span = candidate.tracked.beats.back().positionSec
                        - candidate.tracked.beats.front().positionSec;
                    const double observedBpm = span > 0.0
                        ? (static_cast<double>(candidate.tracked.beats.size() - 1) * 60.0) / span
                        : 0.0;
                    // Regression only corrects feature-hop quantisation.  It may
                    // not fold a metrical ratio into another pulse interpretation.
                    if (observedBpm > 0.0
                        && std::abs(observedBpm - candidateBpm) / candidateBpm < 0.08)
                        refinedBpm = observedBpm;
                }
                candidate.fitted = gridFitter.fit(features, candidate.tracked.beats, refinedBpm);
                candidate.combined = 0.68 * candidate.fitted.confidence
                                   + 0.12 * candidate.fitted.phaseScore
                                   + 0.12 * candidate.tracked.confidence
                                   + 0.08 * candidate.tempoPrior;
                return candidate;
            };

            CandidateGrid selected;
            // Metric alternatives now enter TempoEstimator explicitly.  Grid
            // verification remains the deciding signal, which prevents a preferred
            // BPM range from silently rewriting half, double or triplet pulse.
            // Keep the bounded six-candidate budget from the previous pipeline:
            // ratio alternatives compete for those slots, but cannot turn a deck
            // analysis into an unbounded background DSP job.
            const int candidateCount = std::max(1, std::min<int>(6, tempo.candidates.size()));
            for (int candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex) {
                if (!cooperateWithAudio()) return false;
                m_trackData->reportAnalysisProgress(
                    std::max(m_trackData->analysisProgress(), 0.79 + (static_cast<double>(candidateIndex) / static_cast<double>(candidateCount)) * 0.09),
                    true);
                const double candidateBpm = tempo.candidates.empty()
                    ? tempo.bpm
                    : tempo.candidates[static_cast<size_t>(candidateIndex)].bpm;
                const double tempoPrior = tempo.candidates.empty()
                    ? 1.0
                    : std::clamp(tempo.candidates[static_cast<size_t>(candidateIndex)].score
                                 / std::max(0.001, tempo.candidates.front().score), 0.0, 1.0);
                auto candidate = evaluateCandidate(candidateBpm, tempoPrior);
                if (candidate.combined > selected.combined)
                    selected = std::move(candidate);
            }

            // A detected 127.94 BPM can create visible multi-minute drift against
            // an intentional 128.00 master grid.  Verify nearby whole/half BPMs
            // using exactly the same tracker/fitter evidence; never snap merely
            // because an attractive integer is close.  The margin is conservative
            // so noise cannot replace an equally good continuous estimate.
            if (selected.bpm > 0.0) {
                if (!cooperateWithAudio()) return false;
                const double snapped = std::round(selected.bpm * 2.0) * 0.5;
                if (std::abs(snapped - selected.bpm) <= 0.18 && snapped > 0.0) {
                    auto verified = evaluateCandidate(snapped, selected.tempoPrior);
                    constexpr double kIntegerVerificationMargin = 0.01;
                    if (verified.combined >= selected.combined + kIntegerVerificationMargin)
                        selected = std::move(verified);
                }
            }

            auto tracked = std::move(selected.tracked);
            auto fitted = std::move(selected.fitted);
            const double bestCombinedGridScore = selected.combined;
            const double selectedTempoPrior = selected.tempoPrior;

            auto downbeat = downbeatDetector.detectAndAnnotate(features, fitted.beats);
            const auto validation = analysis::validateBeatGrid(fitted.beats, fitted.bpm, duration);
            if (!validation.ok)
                qWarning() << "[WaveformAnalyzer] Beatgrid validation:" << validation.message;

            const bool gridPublishable = validation.ok
                && fitted.confidence >= 0.18f
                && tracked.confidence >= 0.10f
                && bestCombinedGridScore >= 0.16;
            if (!gridPublishable) {
                qWarning() << "[WaveformAnalyzer] Suppressing low-confidence beatgrid"
                           << "fit=" << fitted.confidence
                           << "tracked=" << tracked.confidence
                           << "combined=" << bestCombinedGridScore;
                fitted.beats.clear();
                fitted.grid = {};
                fitted.firstBeatSample = 0;
            }

            TrackData::ConfidenceInfo confidence;
            confidence.bpmConfidence = static_cast<float>(std::clamp(
                0.45 * static_cast<double>(tempo.confidence) * selectedTempoPrior
                    + 0.55 * static_cast<double>(fitted.confidence),
                0.0, 1.0));
            confidence.beatConfidence = tracked.confidence;
            confidence.downbeatConfidence = downbeat.confidence;
            confidence.gridConfidence = fitted.confidence;

            if (!fitted.beats.empty()) {
                fitted.firstBeatSample = static_cast<qint64>(
                    std::llround(fitted.beats.front().positionSec * sampleRate));
            }

            const double finalBpm = fitted.bpm > 0.0 ? fitted.bpm : tempo.bpm;
            if (finalBpm > 0.0) {
                if (gridPublishable || !m_trackData->hasBeatGrid()) {
                    m_trackData->setBpmData(finalBpm,
                                            fitted.firstBeatSample,
                                            sampleRate,
                                            std::move(fitted.beats),
                                            confidence,
                                            std::move(fitted.grid));
                    if (gridPublishable) {
                        m_trackData->markBeatAnalysis(classicOptions);
                        if (neuralRequested)
                            m_trackData->markHybridFallback(input.options);
                    }
                }

                QString candidateLog;
                const int show = std::min<int>(5, tempo.candidates.size());
                for (int i = 0; i < show; ++i) {
                    const double relConfidence = tempo.candidates.empty()
                        ? 0.0
                        : std::clamp(tempo.candidates[static_cast<size_t>(i)].score
                                     / std::max(0.001, tempo.candidates.front().score), 0.0, 1.0);
                    candidateLog += QStringLiteral("%1(%2,%3) ")
                        .arg(tempo.candidates[static_cast<size_t>(i)].bpm, 0, 'f', 2)
                        .arg(relConfidence, 0, 'f', 2)
                        .arg(tempo.candidates[static_cast<size_t>(i)].source);
                }

                const bool downbeatTrusted = downbeat.confidence >= 0.42f;
                qDebug() << "[WaveformAnalyzer] Internal rhythm analysis"
                         << "version=" << analysis::kCurrentAnalysisVersion
                         << "bpm=" << finalBpm
                         << "selectedOffsetSec=" << fitted.selectedOffsetSec
                         << "stableRegion=" << fitted.stableRegionStartSec << "->" << fitted.stableRegionEndSec
                         << "phaseScore=" << fitted.phaseScore
                         << "bpmConf=" << confidence.bpmConfidence
                         << "beatConf=" << confidence.beatConfidence
                         << "downbeatConf=" << confidence.downbeatConfidence
                         << "downbeatTrusted=" << downbeatTrusted
                         << "gridConf=" << confidence.gridConfidence
                         << "gridType=" << (fitted.grid.type == TrackData::BeatGridType::DynamicTempo ? "dynamic" : "constant")
                         << "candidates=" << candidateLog;
            }
            reportClassic(gridPublishable);
        }

        if (input.analyzePhrases) {
            if (!cooperateWithAudio()) return false;
            analyzeStructure(features);
        }
    }

    if (threadShouldExit()) return false;

    m_trackData->reportAnalysisProgress(0.91, true);

    // -------------------------------------------------------------------------
    // Stage 5: Key detection via libKeyFinder.
    //
    // We feed the entire track as a mono downmix (first ~90 s is sufficient for
    // accuracy) into KeyFinder::KeyFinder::keyOfAudio(). libKeyFinder handles
    // its own chromagram + Krumhansl-Schmuckler internally; we just map the
    // returned key_t enum to Camelot Wheel notation.
    // -------------------------------------------------------------------------
    if (input.analyzeKey) {
        m_trackData->reportStage(text("Detecting key"));
        // Limit to the first 90 seconds to keep analysis fast.
        const double maxKeySeconds = 90.0;
        const juce::int64 keySamples = std::min(
            totalSamples,
            static_cast<juce::int64>(maxKeySeconds * sampleRate));

        KeyFinder::AudioData kfAudio;
        kfAudio.setChannels(1);
        kfAudio.setFrameRate(static_cast<unsigned int>(sampleRate));
        kfAudio.addToFrameCount(static_cast<unsigned int>(keySamples));

        const int kfBlockSize = 8192;
        juce::AudioBuffer<float> kfReadBuf(static_cast<int>(reader.numChannels), kfBlockSize);

        for (juce::int64 offset = 0; offset < keySamples; offset += kfBlockSize) {
            if (threadShouldExit()) break;
            if (!cooperateWithAudio()) break;

            const int toRead = static_cast<int>(
                std::min(static_cast<juce::int64>(kfBlockSize), keySamples - offset));

            // Both channels: reading with useReaderRightChan = false makes JUCE
            // duplicate the left channel, so the "mono downmix" below was the
            // left channel alone and a right-panned harmonic never reached the
            // key estimator.
            reader.read(&kfReadBuf, 0, toRead, offset, true, true);

            const int numCh2 = static_cast<int>(reader.numChannels);
            for (int s = 0; s < toRead; ++s) {
                float mono = 0.0f;
                for (int ch = 0; ch < numCh2; ++ch)
                    mono += kfReadBuf.getReadPointer(ch)[s];
                mono /= static_cast<float>(numCh2);
                kfAudio.setSample(static_cast<unsigned int>(offset + s), mono);
            }
        }

        if (!threadShouldExit()) {
            if (!cooperateWithAudio()) return false;
            // Camelot Wheel mapping for key_t (0=A_MAJOR … 23=A_FLAT_MINOR, 24=SILENCE).
            // Order matches KeyFinder::key_t enum in constants.h.
            static const char* kCamelot[25] = {
                "11B",  // A_MAJOR
                "8A",   // A_MINOR
                "6B",   // B_FLAT_MAJOR
                "3A",   // B_FLAT_MINOR
                "1B",   // B_MAJOR
                "10A",  // B_MINOR
                "8B",   // C_MAJOR
                "5A",   // C_MINOR
                "3B",   // D_FLAT_MAJOR
                "12A",  // D_FLAT_MINOR
                "10B",  // D_MAJOR
                "7A",   // D_MINOR
                "5B",   // E_FLAT_MAJOR
                "2A",   // E_FLAT_MINOR
                "12B",  // E_MAJOR
                "9A",   // E_MINOR
                "7B",   // F_MAJOR
                "4A",   // F_MINOR
                "2B",   // G_FLAT_MAJOR
                "11A",  // G_FLAT_MINOR
                "9B",   // G_MAJOR
                "6A",   // G_MINOR
                "4B",   // A_FLAT_MAJOR
                "1A",   // A_FLAT_MINOR
                ""      // SILENCE
            };

            try {
                KeyFinder::KeyFinder kf;
                KeyFinder::key_t key = kf.keyOfAudio(kfAudio);
                QString camelot = (key < 25) ? QString::fromLatin1(kCamelot[key]) : QString();
                if (!camelot.isEmpty()) {
                    m_trackData->setKeyData(camelot);
                    m_trackData->markKeyAnalysis(input.options);
                }
            } catch (const std::exception& e) {
                qWarning() << "[WaveformAnalyzer] libKeyFinder error:" << e.what();
            }
        }
    }

    m_trackData->reportAnalysisProgress(0.97, true);

    return !thread.threadShouldExit();
}

} // namespace analysis_internal
