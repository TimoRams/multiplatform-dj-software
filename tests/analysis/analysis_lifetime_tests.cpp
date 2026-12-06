#include "TrackData.h"
#include "analysis/internal/FeatureAnalysis.h"
#include "waveform/WaveformAnalyzer.h"
#include "waveform/WaveformCache.h"
#include "waveform/WaveformLineStore.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

namespace {

bool require(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool writeSilentWave(const QString& path, bool tonal = false)
{
    juce::WavAudioFormat format;
    auto stream = std::make_unique<juce::FileOutputStream>(juce::File(path.toStdString()));
    if (!stream->openedOk())
        return false;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        format.createWriterFor(stream.release(), 44100.0, 2, 16, {}, 0));
    if (!writer)
        return false;

    juce::AudioBuffer<float> silence(2, 44100);
    silence.clear();
    if (tonal) {
        for (int sample = 0; sample < 44100; ++sample) {
            const double time = sample / 44100.0;
            const float value = static_cast<float>(.15 * (std::sin(juce::MathConstants<double>::twoPi * 264 * time)
                + std::sin(juce::MathConstants<double>::twoPi * 330 * time)
                + std::sin(juce::MathConstants<double>::twoPi * 396 * time)));
            for (int c = 0; c < 2; ++c) silence.setSample(c, sample, value);
        }
    }
    for (int second = 0; second < 30; ++second) {
        if (!writer->writeFromAudioSampleBuffer(silence, 0, silence.getNumSamples()))
            return false;
    }
    return true;
}

class CountingReader final : public juce::AudioFormatReader
{
public:
    explicit CountingReader(juce::int64 samples)
        : juce::AudioFormatReader(nullptr, "counting")
    {
        sampleRate = 48000.0;
        lengthInSamples = samples;
        numChannels = 2;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples(int* const* destinations, int destinationCount,
                     int destinationOffset, juce::int64, int sampleCount) override
    {
        ++readCalls;
        for (int channel = 0; channel < destinationCount; ++channel) {
            if (destinations[channel])
                juce::zeromem(destinations[channel] + destinationOffset,
                              static_cast<size_t>(sampleCount) * sizeof(int));
        }
        return true;
    }

    int readCalls = 0;
};

} // namespace

int main(int argc, char** argv)
{
    QTemporaryDir config;
    if (!config.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    QCoreApplication app(argc, argv);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    bool ok = true;
    {
        analysis::AnalysisFeatures features;
        features.sampleRate = 100.0;
        features.hopSize = 1;
        features.durationSec = 16.0;
        constexpr std::size_t featureFrames = 1'700;
        features.rms.assign(featureFrames, 0.5f);
        features.lowEnergy.assign(featureFrames, 0.4f);
        features.onsetStrength.assign(featureFrames, 0.3f);

        // 32 markers used to make buildBlocks accept i == 16 and then read
        // marker 32 (one past the end). This is the exact boundary from the
        // production crash captured in the WaveformAnalyzer worker thread.
        std::vector<TrackData::BeatMarker> beats(32);
        for (std::size_t i = 0; i < beats.size(); ++i) {
            beats[i].positionSec = static_cast<double>(i) * 0.5;
            beats[i].isDownbeat = (i % 4) == 0;
        }
        PhraseAnalyzer phraseAnalyzer;
        const auto segments = phraseAnalyzer.analyze(features, beats, 16.0);
        ok &= require(!segments.empty(),
                      "exact 16-beat phrase boundary must stay in range");
        ok &= require(!segments.empty() && segments.front().startTime == 0.0f
                      && segments.back().endTime == 16.0f
                      && segments.front().label == QStringLiteral("Section"),
                      "flat energy should cover the full track without inventing a drop");
        const auto gridless = phraseAnalyzer.analyze(features, {}, 11.1);
        ok &= require(!gridless.empty() && gridless.front().startTime == 0.0f
                      && std::abs(gridless.back().endTime - 11.1f) < 0.001f,
                      "short tracks without a beatgrid should receive a phrase timeline");
        std::fill(features.rms.begin() + 800, features.rms.end(), 0.05f);
        std::fill(features.lowEnergy.begin() + 800, features.lowEnergy.end(), 0.02f);
        const auto shortChange = phraseAnalyzer.analyze(features, beats, 16.0);
        ok &= require(shortChange.size() == 2 && shortChange.front().endTime == 8.0f
                      && shortChange.back().endTime == 16.0f,
                      "a strong single-block change should survive the phrase analysis");
    }
    {
        AnalyzerResultMailbox mailbox;
        const auto emptyWaveform = std::make_shared<const QVector<TrackData::WaveformBin>>();
        const auto emptyRgb = std::make_shared<const QVector<TrackData::RgbWaveformFrame>>();
        for (int index = 0; index < 10; ++index) {
            mailbox.publishChunk({42, index * 128, 1280, emptyWaveform, emptyRgb});
        }
        const auto firstDrain = mailbox.takeChunks();
        const auto secondDrain = mailbox.takeChunks();
        ok &= require(firstDrain.size() == 6 && secondDrain.size() == 4,
                      "progressive mailbox must bound work per owner-thread tick");

        for (int index = 0; index < 4; ++index)
            mailbox.publishChunk({42, index * 128, 1280,
                                  emptyWaveform, emptyRgb});
        const auto playingDrain = mailbox.takeChunks({}, 1200.0, 1);
        const auto pausedDrain = mailbox.takeChunks({}, 1200.0, 6);
        ok &= require(playingDrain.size() == 1 && pausedDrain.size() == 3,
                      "playing drain must defer remaining detail to later ticks");

        // A new visible range must jump ahead of older background work, and a
        // later result for the same chunk must coalesce instead of extending a
        // FIFO queue.
        const auto oneSecondGeometry = std::make_shared<const QVector<
            TrackData::WaveformBin>>(600);
        const auto oneSecondSpectral = std::make_shared<const QVector<
            TrackData::SpectralWaveformPoint>>(150);
        for (const int firstBin : {100 * 600, 101 * 600, 1 * 600,
                                   99 * 600, 102 * 600, 0}) {
            mailbox.publishChunk({43, firstBin, 120 * 600,
                                  oneSecondGeometry, oneSecondSpectral,
                                  WaveformNormalizationState::Preview, 0,
                                  firstBin / 4, 120 * 150});
        }
        mailbox.publishChunk({43, 100 * 600, 120 * 600,
                              oneSecondGeometry, oneSecondSpectral,
                              WaveformNormalizationState::Final, 0,
                              100 * 150, 120 * 150});
        mailbox.publishChunk({43, 100 * 600, 120 * 600,
                              oneSecondGeometry, oneSecondSpectral,
                              WaveformNormalizationState::Preview, 0,
                              100 * 150, 120 * 150});
        const auto demand = waveform::makeViewportDemand(
            100.5, 1200.0, 600.0, true, false, false, 0, 43);
        const auto prioritized = mailbox.takeChunks(demand, 600.0);
        ok &= require(!prioritized.empty()
                          && prioritized.front().firstBin == 100 * 600,
                      "visible playhead chunk was delayed behind FIFO background work");
        const auto sameChunkCount = std::count_if(
            prioritized.begin(), prioritized.end(), [](const auto& chunk) {
                return chunk.firstBin == 100 * 600;
            });
        ok &= require(sameChunkCount == 1
                          && prioritized.front().normalizationState
                              == WaveformNormalizationState::Final,
                      "Preview/Final publications for one chunk were not coalesced");

        AnalyzerResultMailbox firstPaintMailbox;
        firstPaintMailbox.publishChunk({44, 0, 120 * 600,
                                        oneSecondGeometry, oneSecondSpectral,
                                        WaveformNormalizationState::Preview, 0,
                                        0, 120 * 150});
        firstPaintMailbox.publishChunk({44, 60 * 600, 120 * 600,
                                        oneSecondGeometry, oneSecondSpectral,
                                        WaveformNormalizationState::Preview, 0,
                                        60 * 150, 120 * 150});
        const auto firstPaintDemand = waveform::makeViewportDemand(
            50.5, 1200.0, 600.0, true, false, false, 0, 44);
        ok &= require(firstPaintMailbox.takeChunks(
                          firstPaintDemand, 600.0).empty(),
                      "background detail escaped before the playhead chunk");
        firstPaintMailbox.publishChunk({44, 50 * 600, 120 * 600,
                                        oneSecondGeometry, oneSecondSpectral,
                                        WaveformNormalizationState::Preview, 0,
                                        50 * 150, 120 * 150});
        const auto firstPaint = firstPaintMailbox.takeChunks(
            firstPaintDemand, 600.0);
        ok &= require(firstPaint.size() == 1
                          && firstPaint.front().firstBin == 50 * 600,
                      "first published detail did not contain the playhead");

        auto overviewSamples = std::make_shared<const QVector<
            TrackData::RgbWaveformFrame>>(512);
        mailbox.publishOverview({43, 72'000, overviewSamples});
        const auto overview = mailbox.takeOverview();
        ok &= require(overview && overview->generation == 43
                          && overview->totalBins == 72'000
                          && overview->samples == overviewSamples,
                      "instant overview did not cross the bounded owner mailbox");
        mailbox.publishOverview({43, 72'000, overviewSamples});
        mailbox.publishChunk({43, 0, 128, emptyWaveform, emptyRgb});
        mailbox.publish({true, 43, QStringLiteral("track.wav"),
                         std::make_shared<const analysis::AnalysisResult>()});
        ok &= require(mailbox.takeChunks().empty(),
                      "validated completion must discard obsolete progressive chunks");
        ok &= require(!mailbox.takeOverview(),
                      "validated completion must discard its obsolete overview publication");
        ok &= require(mailbox.take().has_value(),
                      "validated completion must remain immediately available");

        analysis::AnalysisResult neural;
        neural.beatFingerprint = QStringLiteral("electronic:beat-this-small0-test");
        neural.phrases.push_back({QStringLiteral("Intro"), 0.0f, 4.0f, {}, 1.0f});
        const auto neuralResult = std::make_shared<const analysis::AnalysisResult>(std::move(neural));
        mailbox.publish({true, 44, QStringLiteral("track.wav"), neuralResult});
        const auto preview = mailbox.take(44);
        ok &= require(preview && preview->phrasesOnly && preview->result == neuralResult,
                      "playing deck must receive the phrases without releasing the neural grid");
        ok &= require(!mailbox.take(44), "playing deck must not republish the same phrases every tick");
        const auto idleCompletion = mailbox.take();
        ok &= require(idleCompletion && !idleCompletion->phrasesOnly && idleCompletion->result == neuralResult,
                      "idle deck must still receive the full neural result");
        mailbox.publish({true, 45, QStringLiteral("track.wav"), neuralResult});
        const auto replacement = mailbox.take(45);
        ok &= require(replacement && replacement->phrasesOnly && replacement->generation == 45,
                      "a replacement generation must be able to publish its own phrases");
    }
    {
        CountingReader hourLongReader(60LL * 60LL * 48000LL);
        const auto overview = WaveformAnalyzer::buildInstantOverview(&hourLongReader, 512);
        ok &= require(overview.size() == 512,
                      "long-track instant overview must keep its fixed output size");
        ok &= require(hourLongReader.readCalls <= 512,
                      "instant overview decoder work must not grow with track duration");
    }
    {
        TrackData data;
        WaveformAnalyzer analyzer(&formats, 600);
        std::mutex completionMutex;
        std::condition_variable completionReady;
        int callbacks = 0;
        WaveformAnalyzer::AnalysisGeneration callbackGeneration = 0;
        analyzer.setCompletionCallback(
            [&](bool completed, WaveformAnalyzer::AnalysisGeneration generation, const QString&,
                WaveformAnalyzer::ResultPtr) {
                std::lock_guard lock(completionMutex);
                ok &= require(!completed, "an unreadable file must finish as failed");
                callbackGeneration = generation;
                ++callbacks;
                completionReady.notify_one();
            });

        const auto first = analyzer.startAnalysis(QStringLiteral("/not/a/track.wav"));
        {
            // Shutdown cancels queued work, so let the worker report the
            // unreadable file before asking it to stop.
            std::unique_lock lock(completionMutex);
            completionReady.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > 0; });
        }
        analyzer.shutdownAndJoin();
        ok &= require(callbacks == 1, "failed analysis must notify exactly once");
        ok &= require(callbackGeneration == first, "completion must carry its captured generation");
        ok &= require(analyzer.jobState() != WaveformAnalyzer::AnalysisJobState::Running,
                      "joined failed analysis must have a terminal state");

        const auto second = analyzer.startAnalysis(QStringLiteral("/also/not/a/track.wav"));
        analyzer.shutdownAndJoin();
        ok &= require(second > first, "repeated analysis of the same owner needs a new generation");
    }

    {
        std::mutex mutex;
        std::condition_variable changed;
        bool entered = false;
        bool release = false;
        std::vector<std::pair<WaveformAnalyzer::AnalysisGeneration, bool>> completions;
        WaveformAnalyzer analyzer(&formats);
        analyzer.setStatusCallback([&](auto, auto) {
            std::unique_lock lock(mutex);
            entered = true;
            changed.notify_all();
            changed.wait_for(lock, std::chrono::seconds(5), [&] { return release; });
        });
        analyzer.setCompletionCallback([&](bool completed, auto generation, const QString&, auto) {
            std::lock_guard lock(mutex);
            completions.emplace_back(generation, completed);
        });
        const auto first = analyzer.startAnalysis(QStringLiteral("/not/a/first.wav"));
        {
            std::unique_lock lock(mutex);
            ok &= require(changed.wait_for(lock, std::chrono::seconds(5), [&] { return entered; }),
                          "old worker must reach the held analysis stage");
        }
        const auto skipped = analyzer.queueAnalysis(QStringLiteral("/not/a/skipped.wav"),
                                                     0.0, 2, {}, {}, false, false);
        const auto latest = analyzer.queueAnalysis(QStringLiteral("/not/a/latest.wav"),
                                                    0.0, 3, {}, {}, false, false);
        analyzer.startQueuedAnalysisIfIdle();
        {
            std::lock_guard lock(mutex);
            ok &= require(analyzer.isThreadRunning() && completions.empty()
                              && analyzer.hasQueuedAnalysis() && latest > skipped && skipped > first,
                          "scheduling a replacement must return without waiting for the old worker");
            release = true;
        }
        changed.notify_all();
        ok &= require(analyzer.waitForThreadToExit(5000), "cancelled worker must exit");
        analyzer.startQueuedAnalysisIfIdle();
        ok &= require(analyzer.waitForThreadToExit(5000), "latest request must run once idle");
        analyzer.shutdownAndJoin();
        ok &= require(completions == decltype(completions){{first, false}, {latest, false}},
                      "only the retired and latest requests may complete");
        analyzer.queueAnalysis(QStringLiteral("/not/a/cancelled.wav"), 0.0, 4, {}, {}, false, false);
        analyzer.requestCancel();
        analyzer.startQueuedAnalysisIfIdle();
        ok &= require(!analyzer.isThreadRunning() && !analyzer.hasQueuedAnalysis(),
                      "eject must discard an analysis that has not started yet");
    }

    QTemporaryDir dir;
    for (const bool hasUsbOverview : {false, true}) {
        const auto path = dir.filePath(hasUsbOverview ? QStringLiteral("TEST~1.MP0")
                                                     : QStringLiteral("TEST~2.MP0"));
        const auto fixture = QStringLiteral(BROCKDJ_SOURCE_DIR "/libs/JUCE/examples/Assets/Notifications/sounds/solemn.mp3");
        ok &= require(QFile::copy(fixture, path), "copy a real MP3 under a FAT short name");
        WaveformAnalyzer analyzer(&formats, 600);
        std::mutex mutex;
        std::condition_variable ready;
        bool finished = false;
        bool publishedOverview = false;
        bool publishedDetail = false;
        analyzer.setOverviewCallback([&](auto, int, const auto& overview) {
            publishedOverview = !overview.isEmpty();
        });
        analyzer.setChunkCallback([&](auto, int, int, const auto&, int, int, const auto& spectral, auto) {
            publishedDetail |= !spectral.isEmpty();
        });
        analyzer.setCompletionCallback([&](bool, auto, const QString&, auto) {
            std::lock_guard lock(mutex);
            finished = true;
            ready.notify_one();
        });
        analysis::AnalysisResult seed;
        if (hasUsbOverview) {
            TrackData::RgbWaveformFrame frame;
            frame.peak = 0.25f;
            seed.overviewWaveform = std::make_shared<const QVector<TrackData::RgbWaveformFrame>>(8, frame);
        }
        analyzer.startAnalysis(path, 0.0, 1, std::move(seed), {}, false, false);
        {
            std::unique_lock lock(mutex);
            ready.wait_for(lock, std::chrono::seconds(10), [&] { return finished; });
        }
        analyzer.shutdownAndJoin();
        if (!finished || !publishedDetail || (!hasUsbOverview && !publishedOverview))
            std::cerr << "MP0 result: finished=" << finished << " detail=" << publishedDetail
                      << " overview=" << publishedOverview << '\n';
        ok &= require(finished && publishedDetail && (hasUsbOverview || publishedOverview),
                      "MP0 publishes overview and detail on a cold load and detail with an imported overview");
    }
    const QString wavePath = dir.filePath(QStringLiteral("cancel.wav"));
    ok &= require(dir.isValid() && writeSilentWave(wavePath), "test wave must be writable");
    if (ok) {
        WaveformAnalyzer analyzer(&formats, 600);
        std::mutex chunkMutex;
        std::condition_variable chunkReady;
        int firstRgbBin = -1;
        std::atomic<int> publishedOverviewBins{0};
        std::atomic<int> publishedOverviewTotal{0};
        analyzer.setOverviewCallback(
            [&](WaveformAnalyzer::AnalysisGeneration, int totalBins,
                QVector<TrackData::RgbWaveformFrame> overview) {
                publishedOverviewTotal.store(totalBins, std::memory_order_release);
                publishedOverviewBins.store(overview.size(), std::memory_order_release);
            });
        analyzer.setChunkCallback(
            [&](WaveformAnalyzer::AnalysisGeneration, int firstBin, int,
                QVector<TrackData::WaveformBin>,
                int, int,
                QVector<TrackData::SpectralWaveformPoint> spectral,
                WaveformNormalizationState) {
                if (spectral.isEmpty())
                    return;
                {
                    std::lock_guard lock(chunkMutex);
                    if (firstRgbBin < 0)
                        firstRgbBin = firstBin;
                }
                chunkReady.notify_one();
            });
        analyzer.setBackgroundWorkPaused(true);
        analyzer.startAnalysis(wavePath, 15.0);
        {
            std::unique_lock lock(chunkMutex);
            const bool publishedWhilePaused = chunkReady.wait_for(
                lock, std::chrono::milliseconds(100),
                [&] { return firstRgbBin >= 0; });
            ok &= require(!publishedWhilePaused,
                          "audio pressure must pause progressive waveform work");
        }
        analyzer.setBackgroundWorkPaused(false);
        {
            std::unique_lock lock(chunkMutex);
            ok &= require(chunkReady.wait_for(lock, std::chrono::seconds(5),
                                              [&] { return firstRgbBin >= 0; }),
                          "cursor-priority waveform chunk must be published promptly");
        }
        // Without a renderer demand yet, the cold-start range must still span
        // at least one complete immutable store chunk on either side. This is
        // stronger than the old fixed 0.5 s context: it guarantees that the
        // chunk containing the playhead can become READY rather than exposing
        // a partially populated detail tile.
        ok &= require(firstRgbBin
                          == (15 * 600
                              / static_cast<int>(WaveformLineStore::kChunkSize))
                              * static_cast<int>(WaveformLineStore::kChunkSize),
                      "first lazy-loaded range must be the aligned playhead chunk");
        ok &= require(publishedOverviewBins.load(std::memory_order_acquire)
                              == TrackData::kOverviewBins
                          && publishedOverviewTotal.load(std::memory_order_acquire)
                              == 30 * 600,
                      "fresh analysis did not publish one complete bounded overview first");
        analyzer.shutdownAndJoin();
    }
    if (ok) {
        WaveformAnalyzer analyzer(&formats, 600);
        std::mutex chunkMutex;
        std::condition_variable chunkReady;
        int firstRgbBin = -1;
        std::atomic<int> scratchOverviewBins{0};
        analyzer.setOverviewCallback(
            [&](WaveformAnalyzer::AnalysisGeneration, int,
                QVector<TrackData::RgbWaveformFrame> overview) {
                scratchOverviewBins.store(overview.size(),
                                          std::memory_order_release);
            });
        analyzer.setChunkCallback(
            [&](WaveformAnalyzer::AnalysisGeneration, int firstBin, int,
                QVector<TrackData::WaveformBin>,
                int, int,
                QVector<TrackData::SpectralWaveformPoint> spectral,
                WaveformNormalizationState) {
                if (spectral.isEmpty())
                    return;
                {
                    std::lock_guard lock(chunkMutex);
                    if (firstRgbBin < 0)
                        firstRgbBin = firstBin;
                }
                chunkReady.notify_one();
            });
        analyzer.setRealtimeInteractionActive(true);
        analyzer.startAnalysis(wavePath, 0.0);
        {
            std::unique_lock lock(chunkMutex);
            ok &= require(chunkReady.wait_for(lock, std::chrono::seconds(5),
                                              [&] { return firstRgbBin >= 0; }),
                          "active scratch must still receive its priority waveform chunk");
        }
        ok &= require(firstRgbBin == 0,
                      "cold-start waveform must publish from the playhead before full buffers");
        ok &= require(scratchOverviewBins.load(std::memory_order_acquire)
                              == TrackData::kOverviewBins,
                      "active scratch suppressed the always-available overview");
        analyzer.shutdownAndJoin();
    }
    if (ok) {
        const QString pressuredPath = dir.filePath(QStringLiteral("sustained-pressure.wav"));
        ok &= require(writeSilentWave(pressuredPath), "pressure fixture must be writable");
        WaveformAnalyzer analyzer(&formats, 600);
        std::mutex doneMutex;
        std::condition_variable doneCv;
        bool finished = false;
        bool completedOk = false;
        analyzer.setCompletionCallback(
            [&](bool completed, WaveformAnalyzer::AnalysisGeneration, const QString&,
                WaveformAnalyzer::ResultPtr) {
                {
                    std::lock_guard lock(doneMutex);
                    finished = true;
                    completedOk = completed;
                }
                doneCv.notify_one();
            });
        analyzer.setBackgroundWorkPaused(true);
        analyzer.startAnalysis(pressuredPath);
        {
            std::unique_lock lock(doneMutex);
            ok &= require(doneCv.wait_for(lock, std::chrono::seconds(60),
                                          [&] { return finished; })
                              && completedOk,
                          "sustained audio pressure must throttle analysis, not stall it forever");
        }
        analyzer.shutdownAndJoin();
    }
    if (ok) {
        TrackData data;
        auto analyzer = std::make_unique<WaveformAnalyzer>(&formats, 600);
        std::atomic<int> acceptedCompletions{0};
        analyzer->setCompletionCallback(
            [&](bool completed, WaveformAnalyzer::AnalysisGeneration, const QString&,
                WaveformAnalyzer::ResultPtr) {
                if (completed)
                    acceptedCompletions.fetch_add(1, std::memory_order_relaxed);
            });
        analyzer->startAnalysis(wavePath);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        analyzer->requestCancel();
        analyzer.reset(); // destructor must join before TrackData leaves scope
        ok &= require(acceptedCompletions.load(std::memory_order_relaxed) == 0,
                      "cancelled/stale generation must not be accepted as complete");
        ok &= require(!data.isAnalyzing(), "cancelled analysis must clear active progress state");
    }

    if (ok) {
        const auto tonalPath = dir.filePath("preserve.wav");
        ok &= require(writeSilentWave(tonalPath, true), "tonal preservation fixture unavailable");
        analysis::AnalysisResult seed;
        seed.bpm = 128; seed.firstBeatSample = 8820; seed.sampleRate = 44100;
        seed.beats = {{.2, true, true, 0, 1, 1, 1.0f}};
        seed.detectedKey = "8A"; seed.beatFingerprint = seed.keyFingerprint = "legacy-fixture";
        WaveformAnalyzer::ResultPtr cachedWaveform;
        for (bool explicitReanalysis : {false, true}) {
            WaveformAnalyzer analyzer(&formats, 600);
            WaveformAnalyzer::ResultPtr completedResult;
            std::atomic<int> waveformChunks{0};
            analyzer.setChunkCallback(
                [&](auto, int, int, QVector<TrackData::WaveformBin>, int, int,
                    QVector<TrackData::SpectralWaveformPoint>, WaveformNormalizationState) {
                    waveformChunks.fetch_add(1, std::memory_order_relaxed);
                });
            analyzer.setCompletionCallback([&](bool completed, auto, const QString&, auto result) {
                if (completed) completedResult = std::move(result);
            });
            analyzer.startAnalysis(tonalPath, 0, 0, seed, {}, explicitReanalysis);
            ok &= require(analyzer.waitForThreadToExit(15000), "preservation fixture timed out");
            analyzer.shutdownAndJoin();
            ok &= require(completedResult && completedResult->validated, "preservation fixture did not publish");
            if (completedResult) {
                if (!explicitReanalysis) {
                    ok &= require(completedResult->bpm == 128 && completedResult->firstBeatSample == 8820
                        && completedResult->detectedKey == "8A" && completedResult->keyFingerprint == "legacy-fixture",
                        "waveform rebuild silently replaced existing analysis");
                    cachedWaveform = completedResult;
                    ok &= require(waveformChunks.load(std::memory_order_relaxed) > 0
                                      && cachedWaveform->waveform && !cachedWaveform->waveform->isEmpty()
                                      && cachedWaveform->spectralWaveform && !cachedWaveform->spectralWaveform->isEmpty()
                                      && QFile::exists(WaveformCache::cachePathFor(tonalPath, 600))
                                      && QFile::exists(WaveformCache::renderCachePathFor(tonalPath, 600)),
                                  "fresh analysis generated and cached both waveform representations");
                } else {
                    ok &= require(completedResult->detectedKey == "8B"
                        && completedResult->keyFingerprint.startsWith("electronic-v1:"),
                        "explicit reanalysis did not replace the old key and provenance");
                    ok &= require(cachedWaveform && cachedWaveform->waveform
                                      && cachedWaveform->spectralWaveform
                                      && completedResult->waveform && completedResult->spectralWaveform
                                      && *completedResult->waveform == *cachedWaveform->waveform
                                      && *completedResult->spectralWaveform == *cachedWaveform->spectralWaveform
                                      && waveformChunks.load(std::memory_order_relaxed) == 0
                                      && QFile::exists(WaveformCache::cachePathFor(tonalPath, 600))
                                      && QFile::exists(WaveformCache::renderCachePathFor(tonalPath, 600)),
                                  "explicit reanalysis reuses the cached waveform without regenerating it");
                }
            }
        }
    }
    return ok ? 0 : 1;
}
