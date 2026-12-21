#include "WaveformAnalyzer.h"
#include "internal/WaveformEnvelopePass.h"
#include "analysis/internal/AnalysisOrchestrator.h"
#include "WaveformCache.h"
#include "analysis/internal/AnalysisWorkingData.h"
#include "stems/Utf8Path.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QDebug>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

// Cap concurrent full-track analyses (BPM/key/beatgrid over the whole file are
// CPU-heavy). Derived from the host core count so it scales with hardware: a
// 4-core ARM64 board runs one at a time (leaving cores for audio + UI), while a
// many-core x86 desktop allows several. Cached on first use.
int maxConcurrentAnalyses()
{
    const unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0)
        return 1;
    // Only very large hosts can safely run two sequential full-track analyses
    // while leaving predictable headroom for two live decks, cache decoding,
    // Qt and the render thread.
    return hw < 16 ? 1 : 2;
}

void lowerAnalysisThreadPriority()
{
#ifdef __linux__
    const pid_t tid = static_cast<pid_t>(syscall(SYS_gettid));
    (void)setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 15);
#endif
}

std::mutex g_analysisSlotsMutex;
std::condition_variable g_analysisSlotsCv;
int g_activeAnalyses = 0;

class AnalysisSlot
{
public:
    explicit AnalysisSlot(juce::Thread& owner)
    {
        static const int kMaxConcurrentAnalyses = maxConcurrentAnalyses();
        while (!owner.threadShouldExit()) {
            std::unique_lock<std::mutex> lock(g_analysisSlotsMutex);
            if (g_activeAnalyses < kMaxConcurrentAnalyses) {
                ++g_activeAnalyses;
                m_acquired = true;
                return;
            }

            g_analysisSlotsCv.wait_for(lock, std::chrono::milliseconds(50));
        }
    }

    ~AnalysisSlot()
    {
        if (!m_acquired)
            return;

        {
            std::lock_guard<std::mutex> lock(g_analysisSlotsMutex);
            g_activeAnalyses = std::max(0, g_activeAnalyses - 1);
        }
        g_analysisSlotsCv.notify_one();
    }

    bool acquired() const { return m_acquired; }

private:
    bool m_acquired = false;
};

class AnalysisCompletionNotifier
{
public:
    AnalysisCompletionNotifier(WaveformAnalyzer& analyzer,
                               WaveformAnalyzer::AnalysisGeneration generation,
                               QString filePath)
        : m_analyzer(analyzer), m_generation(generation), m_filePath(std::move(filePath)) {}

    ~AnalysisCompletionNotifier()
    {
        m_analyzer.notifyCompletion(m_completed, m_generation, m_filePath, std::move(m_result));
    }

    void markCompleted(WaveformAnalyzer::ResultPtr result)
    { m_result = std::move(result); m_completed = static_cast<bool>(m_result); }

private:
    WaveformAnalyzer& m_analyzer;
    WaveformAnalyzer::AnalysisGeneration m_generation;
    QString m_filePath;
    bool m_completed = false;
    WaveformAnalyzer::ResultPtr m_result;
};

} // namespace

WaveformAnalyzer::WaveformAnalyzer(juce::AudioFormatManager* formatManager, int pointsPerSecond)
    : juce::Thread("WaveformAnalyzerThread"), m_formatManager(formatManager), m_pointsPerSecond(pointsPerSecond)
{
}

WaveformAnalyzer::~WaveformAnalyzer()
{
    shutdownAndJoin();
}

WaveformAnalyzer::AnalysisGeneration WaveformAnalyzer::startAnalysis(const QString& filePath,
                                                                     double seekHintSec,
                                                                     std::uint64_t trackGeneration,
                                                                     analysis::AnalysisResult seed,
                                                                     analysis::AnalysisOptions options,
                                                                     bool reanalyzeExisting,
                                                                     bool analyzePhrases,
                                                                     analysis::vocal::StemSource vocalStems)
{
    shutdownAndJoin();
    const auto newGeneration = queueAnalysis(filePath, seekHintSec, trackGeneration,
        std::move(seed), options, reanalyzeExisting, analyzePhrases, std::move(vocalStems));
    startQueuedAnalysisIfIdle();
    return newGeneration;
}

WaveformAnalyzer::AnalysisGeneration WaveformAnalyzer::queueAnalysis(
    const QString& filePath, double seekHintSec, std::uint64_t trackGeneration,
    analysis::AnalysisResult seed, analysis::AnalysisOptions options,
    bool reanalyzeExisting, bool analyzePhrases, analysis::vocal::StemSource vocalStems)
{
    requestCancel();
    vocalStems.file = brockdj::stems::pathFromUtf8(filePath.toStdString());
    m_pending = Request{filePath, trackGeneration, std::move(seed), options.normalized(),
                        reanalyzeExisting, analyzePhrases, std::move(vocalStems)};
    m_seekHintSec.store(seekHintSec, std::memory_order_relaxed);
    m_jobState.store(AnalysisJobState::Queued, std::memory_order_release);
    return generation();
}

void WaveformAnalyzer::startQueuedAnalysisIfIdle()
{
    if (!m_pending || isThreadRunning())
        return;
#if defined(__linux__)
    // The fallback marks itself idle only after run() has returned.
    if (m_fallbackWorker.joinable())
        m_fallbackWorker.join();
#endif
    auto request = std::move(*m_pending);
    m_pending.reset();
    const auto newGeneration = generation();
    m_runGeneration = newGeneration;
    m_filePath = std::move(request.filePath);
    m_trackGeneration = request.trackGeneration;
    m_seed = std::move(request.seed);
    m_options = request.options;
    m_reanalyzeExisting = request.reanalyzeExisting;
    m_analyzePhrases = request.analyzePhrases;
    m_vocalStems = std::move(request.vocalStems);
    ProgressCallback progress;
    { std::lock_guard<std::mutex> lock(m_callbackMutex); progress = m_progressCallback; }
    if (progress) progress(0.0, true, newGeneration);
    if (!launchWorker()) {
        qWarning() << "[WaveformAnalyzer] Could not launch analysis worker for" << m_filePath;
        notifyCompletion(false, newGeneration, m_filePath, {});
    }
}

bool WaveformAnalyzer::launchWorker()
{
    if (startThread(juce::Thread::Priority::background)) return true;
#if defined(__linux__)
    // JUCE can fail to create the worker when explicit scheduler attributes
    // are denied. Inherit the normal policy and lower priority inside run().
    m_fallbackRunning.store(true, std::memory_order_release);
    try {
        m_fallbackWorker = std::thread([this] {
            try {
                juce::Thread::setCurrentThreadName(getThreadName());
                run();
            } catch (const std::exception& error) {
                qWarning() << "[WaveformAnalyzer] Analysis worker failed:" << error.what();
            } catch (...) {
                qWarning() << "[WaveformAnalyzer] Analysis worker failed with an unknown exception";
            }
            m_fallbackRunning.store(false, std::memory_order_release);
        });
        return true;
    } catch (const std::system_error& error) {
        m_fallbackRunning.store(false, std::memory_order_release);
        qWarning() << "[WaveformAnalyzer] Inherited-scheduler thread failed:" << error.what();
    }
#endif
    return false;
}

bool WaveformAnalyzer::isThreadRunning() const noexcept
{
#if defined(__linux__)
    if (m_fallbackRunning.load(std::memory_order_acquire)) return true;
#endif
    return juce::Thread::isThreadRunning();
}

bool WaveformAnalyzer::waitForThreadToExit(int timeoutMs) const
{
#if defined(__linux__)
    if (m_fallbackWorker.joinable()) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (m_fallbackRunning.load(std::memory_order_acquire)) {
            if (timeoutMs >= 0 && std::chrono::steady_clock::now() >= deadline) return false;
            juce::Thread::sleep(2);
        }
        return true;
    }
#endif
    return juce::Thread::waitForThreadToExit(timeoutMs);
}

void WaveformAnalyzer::setSeekHint(double positionSec)
{
    m_seekHintSec.store(positionSec, std::memory_order_relaxed);
}

void WaveformAnalyzer::setWaveformDemand(
    const waveform::WaveformDemand& demand)
{
    if (!demand.valid())
        return;
    {
        std::lock_guard lock(m_demandMutex);
        m_waveformDemand = demand;
    }
    m_seekHintSec.store(demand.playheadSec, std::memory_order_relaxed);
    m_realtimeInteractionActive.store(
        demand.scratching, std::memory_order_release);
}

bool WaveformAnalyzer::shouldPauseBackgroundWork() noexcept
{
    constexpr double kMaxContinuousPauseMs = 250.0;
    constexpr double kGrantedWorkMs = 50.0;
    if (!m_backgroundWorkPaused.load(std::memory_order_acquire)) {
        m_pressurePauseStartedMs.store(0.0, std::memory_order_relaxed);
        return false;
    }
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now < m_pressureGrantUntilMs.load(std::memory_order_relaxed))
        return false;
    const double started = m_pressurePauseStartedMs.load(std::memory_order_relaxed);
    if (started <= 0.0) {
        m_pressurePauseStartedMs.store(now, std::memory_order_relaxed);
        return true;
    }
    if (now - started < kMaxContinuousPauseMs)
        return true;
    m_pressurePauseStartedMs.store(0.0, std::memory_order_relaxed);
    m_pressureGrantUntilMs.store(now + kGrantedWorkMs, std::memory_order_relaxed);
    return false;
}

waveform::WaveformDemand WaveformAnalyzer::waveformDemandSnapshot() const
{
    std::lock_guard lock(m_demandMutex);
    return m_waveformDemand;
}

void WaveformAnalyzer::requestCancel() noexcept
{
    m_pending.reset();
    m_generation.fetch_add(1, std::memory_order_acq_rel);
    m_jobState.store(AnalysisJobState::CancelRequested, std::memory_order_release);
    signalThreadShouldExit();
    g_analysisSlotsCv.notify_all();
}

void WaveformAnalyzer::shutdownAndJoin()
{
    if (m_pending)
        requestCancel();
#if defined(__linux__)
    if (m_fallbackWorker.joinable()) {
        if (m_fallbackRunning.load(std::memory_order_acquire))
            requestCancel();
        m_fallbackWorker.join();
        return;
    }
#endif
    if (!juce::Thread::isThreadRunning())
        return;

    requestCancel();
    // TrackData and the format manager are raw, owner-held dependencies. Their
    // owner must never destroy or reuse them while run() can still access them.
    stopThread(-1);
}

void WaveformAnalyzer::setCompletionCallback(CompletionCallback callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_completionCallback = std::move(callback);
}

void WaveformAnalyzer::setProgressCallback(ProgressCallback callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_progressCallback = std::move(callback);
}

void WaveformAnalyzer::setStatusCallback(StatusCallback callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_statusCallback = std::move(callback);
}

void WaveformAnalyzer::setChunkCallback(ChunkCallback callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_chunkCallback = std::move(callback);
}

void WaveformAnalyzer::setOverviewCallback(OverviewCallback callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_overviewCallback = std::move(callback);
}

void WaveformAnalyzer::notifyCompletion(bool completed,
                                        AnalysisGeneration completedGeneration,
                                        const QString& completedFilePath,
                                        ResultPtr result)
{
    const bool current = completedGeneration == generation();
    const bool accepted = completed && current && !threadShouldExit();
    if (current)
        m_jobState.store(accepted ? AnalysisJobState::Finished
                                  : (threadShouldExit() ? AnalysisJobState::CancelRequested
                                                        : AnalysisJobState::Failed),
                         std::memory_order_release);

    CompletionCallback callback;
    ProgressCallback progress;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        callback = m_completionCallback;
        progress = m_progressCallback;
    }

    if (progress) progress(accepted ? 1.0 : 0.0, false, completedGeneration);

    if (callback)
        callback(accepted, completedGeneration, completedFilePath,
                 accepted ? std::move(result) : ResultPtr{});
}


void WaveformAnalyzer::run()
{
    lowerAnalysisThreadPriority();
    const auto runGeneration = m_runGeneration;
    const QString runFilePath = m_filePath;
    AnalysisCompletionNotifier completion(*this, runGeneration, runFilePath);
    if (threadShouldExit() || runGeneration != generation())
        return;
    m_jobState.store(AnalysisJobState::Running, std::memory_order_release);

    const QFileInfo info(runFilePath);
    analysis::AnalysisIdentity identity;
    identity.canonicalFilePath = info.canonicalFilePath();
    if (identity.canonicalFilePath.isEmpty())
        identity.canonicalFilePath = info.absoluteFilePath();
    identity.trackGeneration = m_trackGeneration;
    identity.fileSize = static_cast<std::uint64_t>(std::max<qint64>(0, info.size()));
    identity.fileModifiedMs = info.lastModified().toMSecsSinceEpoch();
    identity.analysisVersion = analysis::kCurrentAnalysisVersion;
    identity.requestGeneration = runGeneration;
    identity.optionsFingerprint = m_options.fingerprint();
    if (threadShouldExit())
        return;

    ProgressCallback progress;
    StatusCallback status;
    ChunkCallback chunks;
    OverviewCallback overview;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        progress = m_progressCallback;
        status = m_statusCallback;
        chunks = m_chunkCallback;
        overview = m_overviewCallback;
    }
    analysis::AnalysisWorkingData working([progress, runGeneration](double value, bool active) {
        if (progress) progress(value, active, runGeneration);
    }, [status, runGeneration](const analysis::AnalysisStatus& update) {
        if (status) status(update, runGeneration);
    });
    working.reportStage(QCoreApplication::translate("TrackAnalysis", "Checking waveform cache"));
    auto seed = m_seed;
    if (!seed.preparedWaveformLines && (!seed.spectralWaveform || seed.spectralWaveform->isEmpty())) {
        WaveformCache::Payload cached;
        if (WaveformCache::loadForFile(runFilePath, m_pointsPerSecond, &cached)) {
            seed.totalExpected = cached.totalExpected;
            seed.globalMaxPeak = cached.globalMaxPeak;
            seed.waveform = std::make_shared<const QVector<TrackData::WaveformBin>>(std::move(cached.waveform));
            seed.spectralWaveform = std::make_shared<const QVector<TrackData::SpectralWaveformPoint>>(std::move(cached.spectral));
            seed.overviewWaveform = std::make_shared<const QVector<TrackData::RgbWaveformFrame>>(std::move(cached.overview));
            seed.peakMip = std::make_shared<const QVector<TrackData::PeakFrame>>(std::move(cached.peakMip));
            seed.preparedWaveformLines = std::move(cached.preparedLines);
        }
    }
    working.seed(seed);

    if (threadShouldExit())
        return;
    working.reportStage(QCoreApplication::translate("TrackAnalysis", "Opening audio file"));
    const juce::File file(runFilePath.toStdString());
    if (!file.existsAsFile()) return;

    std::unique_ptr<juce::AudioFormatReader> reader(m_formatManager->createReaderFor(file));
    if (!reader && file.hasFileExtension(".mp0"))
        reader.reset(m_formatManager->createReaderFor(file.createInputStream()));
    if (!reader) {
        qWarning() << "[WaveformAnalyzer] Could not read audio for" << runFilePath;
        return;
    }

    const juce::int64 totalSamples = reader->lengthInSamples;
    const double      sampleRate   = reader->sampleRate;
    const double      duration     = totalSamples / sampleRate;
    const int         numPoints    = static_cast<int>(duration * m_pointsPerSecond);
    const int spectralPoints = static_cast<int>(
        std::ceil(duration * TrackData::SPECTRAL_POINTS_PER_SECOND));
    constexpr double kLegacyWaveformMaximumDurationSec = 10.0 * 60.0;
    const bool retainLegacyWaveform = duration
        <= kLegacyWaveformMaximumDurationSec;

    if (numPoints <= 0) return;

    // Cached waveform from disk — skip the expensive Pass 1+2 and only run BPM/key.
    const int existingRgb      = working.getSpectralWaveformSize();
    const int existingExpected = working.getTotalExpected();
    const auto preparedSeed = working.preparedWaveformLines();
    const bool havePreparedWaveform = preparedSeed
        && preparedSeed->totalLineCount >= static_cast<std::uint32_t>(numPoints * 0.95);
    const bool haveFullWaveform = havePreparedWaveform
        || (existingExpected >= static_cast<int>(numPoints * 0.95)
            && existingRgb >= static_cast<int>(spectralPoints * 0.95));

    if (!haveFullWaveform) {
        working.reportStage(QCoreApplication::translate("TrackAnalysis", "Calculating waveform"));
        // Instant full-track preview so the deck overview never starts blank.
        if (working.getOverviewWaveformData().isEmpty()) {
            auto preview = buildInstantOverview(reader.get(), TrackData::kOverviewBins);
            if (!preview.isEmpty()) {
                if (overview)
                    overview(runGeneration, numPoints, preview);
                working.setOverviewWaveformData(std::move(preview));
            }
        }
        working.clearWaveformData();
        working.setTotalExpected(numPoints);
    } else if (working.getOverviewWaveformData().isEmpty()) {
        working.setOverviewWaveformData(
            TrackData::downsampleOverview(working.getSpectralWaveformData()));
    } else {
        working.reportAnalysisProgress(0.05, true);
    }

    if (!haveFullWaveform && retainLegacyWaveform)
        working.reserve(numPoints);
    if (!haveFullWaveform && !retainLegacyWaveform)
        working.initializePreparedWaveformLines(numPoints);

    std::unique_ptr<AnalysisSlot> backgroundSlot;
    if (!haveFullWaveform) {
        const waveform_internal::EnvelopePassInput envelopeInput{
            *reader,
            &working,
            *this,
            m_pointsPerSecond,
            m_seekHintSec.load(std::memory_order_relaxed),
            [this]() { return m_seekHintSec.load(std::memory_order_relaxed); },
            [this]() { return waveformDemandSnapshot(); },
            [this]() {
                return m_realtimeInteractionActive.load(std::memory_order_acquire);
            },
            [this]() { return shouldPauseBackgroundWork(); },
            [this, &backgroundSlot]() {
                backgroundSlot = std::make_unique<AnalysisSlot>(*this);
                return backgroundSlot->acquired();
            },
            totalSamples,
            sampleRate,
            numPoints,
            retainLegacyWaveform,
            [chunks, runGeneration](int firstBin, int totalBins,
                                    QVector<TrackData::WaveformBin> waveform,
                                    int firstSpectralBin, int totalSpectralBins,
                                    QVector<TrackData::SpectralWaveformPoint> spectral,
                                    WaveformNormalizationState state) {
                if (chunks)
                    chunks(runGeneration, firstBin, totalBins,
                           std::move(waveform), firstSpectralBin,
                           totalSpectralBins, std::move(spectral), state);
            },
        };
        if (!waveform_internal::runEnvelopePass(envelopeInput))
            return;

        // Persist the finished waveform immediately. BPM/key/phrase analysis
        // can take considerably longer and does not alter these vectors; tying
        // cache creation to that later stage meant closing or switching the
        // deck lost an otherwise complete waveform.
        WaveformCache::Payload waveformPayload;
        waveformPayload.pointsPerSecond = m_pointsPerSecond;
        const int spectralRatio = std::max(1, static_cast<int>(std::lround(
            static_cast<double>(m_pointsPerSecond)
            / TrackData::SPECTRAL_POINTS_PER_SECOND)));
        waveformPayload.spectralPointsPerSecond =
            m_pointsPerSecond / spectralRatio;
        waveformPayload.totalExpected = working.getTotalExpected();
        waveformPayload.globalMaxPeak = working.getGlobalMaxPeak();
        waveformPayload.waveform = working.getWaveformData();
        waveformPayload.spectral = working.getSpectralWaveformData();
        waveformPayload.overview = working.getOverviewWaveformData();
        waveformPayload.peakMip = working.getPeakMipData();
        waveformPayload.preparedLines = working.preparedWaveformLines();
        if (!WaveformCache::saveForFile(m_filePath, waveformPayload)) {
            qWarning() << "[WaveformAnalyzer] Failed to write waveform cache for" << m_filePath;
        } else {
            qDebug() << "[WaveformAnalyzer] Waveform cache written:"
                     << waveformPayload.waveform.size() << "bins,"
                     << waveformPayload.spectral.size() << "spectral frames";
        }
    }

    if (threadShouldExit()) return;

    // A fully cached waveform skips the envelope pass, so it has not acquired
    // the background gate yet. Cached visual readiness remains immediate;
    // only BPM/key/phrase work below waits for capacity.
    if (!backgroundSlot) {
        working.reportStage(QCoreApplication::translate("TrackAnalysis", "Waiting for an analysis slot"));
        backgroundSlot = std::make_unique<AnalysisSlot>(*this);
        if (!backgroundSlot->acquired())
            return;
    }

    {
        const bool refreshHybridGrid = m_analyzePhrases && !seed.beatGrid.protectedFromAnalysis()
            && m_options.needsHybridGrid(seed.beatFingerprint);
        const bool analyzeGrid = m_reanalyzeExisting || seed.bpm <= 0.0
            || (m_analyzePhrases && seed.beats.empty()) || refreshHybridGrid;
        const analysis_internal::AnalysisOrchestratorInput orchestratorInput{
            *reader,
            &working,
            *this,
            m_pointsPerSecond,
            totalSamples,
            sampleRate,
            duration,
            haveFullWaveform,
            [this]() { return shouldPauseBackgroundWork(); },
            m_options,
            analyzeGrid,
            m_reanalyzeExisting || seed.detectedKey.isEmpty(),
            m_analyzePhrases && (m_reanalyzeExisting || seed.phrases.empty()
                || !seed.sections.phraseCurrent() || analyzeGrid),
            m_vocalStems
        };
        if (!analysis_internal::runAnalysisOrchestrator(orchestratorInput))
            return;
    }

    if (!threadShouldExit()) {
        working.reportStage(QCoreApplication::translate("TrackAnalysis", "Verifying results"));
        auto completedResult = std::move(working).finish(std::move(identity));
        if (!completedResult.preparedWaveformLines
            && completedResult.spectralWaveform
            && !completedResult.spectralWaveform->isEmpty()) {
            completedResult.preparedWaveformLines = waveform::prepareWaveformLines(
                *completedResult.waveform, *completedResult.spectralWaveform);
        }
        if (!analysis::validateResult(completedResult))
            return;
        completedResult.validated = true;
        auto result = std::make_shared<const analysis::AnalysisResult>(std::move(completedResult));
        completion.markCompleted(std::move(result));
    }

}
