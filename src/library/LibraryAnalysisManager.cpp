#include "audio/formats/AudioFormats.h"
#include "LibraryAnalysisManager.h"

#include "LibraryDatabase.h"
#include "app/SettingsManager.h"
#include "stems/Utf8Path.h"

#include <QDebug>
#include <QFileInfo>
#include <QMetaObject>
#include <QHash>
#include <utility>

#include <algorithm>

namespace {

// Blends the finished-job count with how far the running job has got, so the
// bar advances smoothly instead of stepping once per track. Clamped on both
// ends because callers report progress from a worker and may overshoot.
double aggregateProgress(int completed, int total, double currentProgress)
{
    if (total <= 0)
        return 0.0;

    const int finished = std::clamp(completed, 0, total);
    const double current = finished < total ? std::clamp(currentProgress, 0.0, 1.0) : 0.0;
    return std::clamp((finished + current) / static_cast<double>(total), 0.0, 1.0);
}

} // namespace

LibraryAnalysisManager::LibraryAnalysisManager(QObject* parent)
    : QObject(parent)
{
    brockdj::audio::registerAudioFormats(m_formatManager);
    m_resultDrainTimer.setInterval(33);
    connect(&m_resultDrainTimer, &QTimer::timeout,
            this, &LibraryAnalysisManager::drainAnalysisMailbox);
}

LibraryAnalysisManager::~LibraryAnalysisManager()
{
    cancel();
}

void LibraryAnalysisManager::setLibraryDatabase(LibraryDatabase* db)
{
    if (m_db == db) return;
    if (m_db) {
        cancel();
        disconnect(m_db, nullptr, this, nullptr);
    }
    m_db = db;
    if (m_db) {
        connect(m_db, &LibraryDatabase::libraryAnalysisPersistenceFinished,
                this, &LibraryAnalysisManager::persistenceFinished);
    }
}

double LibraryAnalysisManager::progress() const
{
    return aggregateProgress(m_completed, m_total, m_currentProgress);
}

void LibraryAnalysisManager::analyzeAll(bool includeAnalyzed)
{
    if (!m_db)
        return;

    enqueue(m_db->getAllTrackAnalysisItems(includeAnalyzed), includeAnalyzed, true);
}

void LibraryAnalysisManager::analyzePlaylist(const QString& playlistId, bool includeAnalyzed)
{
    if (!m_db || playlistId.isEmpty())
        return;

    enqueue(m_db->getPlaylistAnalysisItems(playlistId, includeAnalyzed), includeAnalyzed, true);
}

void LibraryAnalysisManager::analyzeTrack(const QString& trackId,
                                          const QString& filePath,
                                          const QString& title, const QString& engine)
{
    if (trackId.isEmpty() || filePath.isEmpty())
        return;

    QVariantMap item;
    item.insert(QStringLiteral("trackId"), trackId);
    item.insert(QStringLiteral("filePath"), filePath);
    item.insert(QStringLiteral("title"), title);
    enqueue({item}, true, false, engine);
}

void LibraryAnalysisManager::clearLastResult()
{
    if (m_lastResult.isEmpty()) return;
    m_lastResult.clear();
    emit progressChanged();
}

void LibraryAnalysisManager::cancel()
{
    const bool wasRunning = m_running;
    const bool hadProgress = m_total != 0 || m_completed != 0 || m_failed != 0
        || m_currentProgress != 0.0 || !m_currentTitle.isEmpty() || !m_lastResult.isEmpty();
    ++m_jobGeneration;
    m_cancelRequested = true;
    m_queue.clear();

    if (m_analyzer) {
        m_analyzer->setCompletionCallback({});
        m_analyzer->requestCancel();
        m_analyzer->shutdownAndJoin();
    }

    m_analyzer.reset();
    m_trackData.reset();
    m_resultDrainTimer.stop();
    m_analysisMailbox.reset();

    m_running = false;
    m_total = 0;
    m_completed = 0;
    m_failed = 0;
    m_skipped = 0;
    m_currentProgress = 0.0;
    m_currentTitle.clear();
    m_status = {};
    m_pendingWrite = 0;
    m_submittedBeatFingerprint.clear();
    m_lastResult.clear();
    if (wasRunning)
        emit stateChanged();
    if (hadProgress)
        emit progressChanged();
}

void LibraryAnalysisManager::enqueue(const QVariantList& items, bool reanalyze, bool batch,
                                     const QString& engine)
{
    cancel();

    m_cancelRequested = false;
    m_batch = batch;
    m_reanalyze = reanalyze;
    auto options = SettingsManager::getInstance().analysisOptions();
    if (engine == QLatin1String("small")) options.beatEngine = analysis::BeatEngine::Small;
    else if (engine == QLatin1String("full")) options.beatEngine = analysis::BeatEngine::Full;
    else if (engine == QLatin1String("classic")) options.beatEngine = analysis::BeatEngine::Classic;
    QHash<QString, std::size_t> byTrackId;
    for (const auto& value : items) {
        const auto item = value.toMap();
        const auto id = item.value(QStringLiteral("trackId")).toString();
        if (id.isEmpty())
            continue;
        const auto index = byTrackId.constFind(id);
        const auto path = item.value(QStringLiteral("filePath")).toString();
        if (index == byTrackId.cend()) {
            byTrackId.insert(id, m_queue.size());
            m_queue.push_back({id, {}, item.value(QStringLiteral("title")).toString(), {path}, options});
        } else if (!m_queue[*index].locations.contains(path)) {
            m_queue[*index].locations.push_back(path);
        }
    }

    m_total = static_cast<int>(m_queue.size());
    m_completed = 0;
    m_failed = 0;
    m_currentProgress = 0.0;
    m_currentTitle.clear();
    m_running = m_total > 0;
    if (!m_running)
        m_lastResult = tr("Keine Tracks für diese Analyse gefunden");
    emit stateChanged();
    emit progressChanged();

    if (m_running)
        startNext();
}

void LibraryAnalysisManager::startNext()
{
    if (m_cancelRequested)
        return;

    if (m_queue.empty()) {
        if (m_batch)
            m_lastResult = tr("%1 analysiert · %2 übersprungen · %3 fehlgeschlagen")
                .arg(m_completed - m_skipped - m_failed).arg(m_skipped).arg(m_failed);
        m_running = false;
        m_currentTitle.clear();
        m_status = {};
        m_analyzer.reset();
        m_trackData.reset();
        m_resultDrainTimer.stop();
        m_analysisMailbox.reset();
        emit stateChanged();
        emit progressChanged();
        return;
    }

    m_current = std::move(m_queue.front());
    m_queue.pop_front();
    for (const auto& path : std::as_const(m_current.locations)) {
        const QFileInfo file(path);
        if (file.isFile() && file.isReadable() && file.size() > 0) {
            m_current.filePath = path;
            break;
        }
    }
    m_currentProgress = 0.0;
    m_currentTitle = !m_current.title.isEmpty()
        ? m_current.title
        : QFileInfo(m_current.locations.value(0)).completeBaseName();
    if (m_current.filePath.isEmpty()) {
        ++m_skipped;
        ++m_completed;
        m_lastResult = tr("Übersprungen · keine lesbare Audiodatei · %1").arg(m_currentTitle);
        emit progressChanged();
        // Yield between skipped files so an offline drive doesn't freeze the UI.
        QTimer::singleShot(0, this, [this, generation = m_jobGeneration] {
            if (m_jobGeneration == generation)
                startNext();
        });
        return;
    }
    m_status = {tr("Analyse vorbereiten"), {}};
    emit progressChanged();

    m_trackData = std::make_unique<TrackData>();
    m_hadAutomaticGrid = false;
    if (m_db) {
        LibraryDatabase::AnalysisSnapshot snapshot;
        if (m_db->tryGetAnalysisData(m_current.trackId, &snapshot)) {
            const bool protectedGrid = snapshot.beatGridInfo.protectedFromAnalysis();
            m_hadAutomaticGrid = m_reanalyze && !protectedGrid && !snapshot.beatGrid.empty();
            if (protectedGrid) {
                m_trackData->setBpmData(snapshot.bpm, snapshot.firstBeatSample, snapshot.sampleRate,
                                       snapshot.beatGrid, snapshot.confidence, snapshot.beatGridInfo);
                auto sections = snapshot.sectionVersions;
                sections.key = sections.phrase = 0;
                m_trackData->setAnalysisProvenance(sections, snapshot.beatFingerprint, {});
            }
        }
    }
    m_analyzer = std::make_unique<WaveformAnalyzer>(
        &m_formatManager, TrackData::WAVEFORM_POINTS_PER_SECOND);

    ++m_jobGeneration;
    m_analysisMailbox = std::make_shared<AnalyzerResultMailbox>();
    const auto mailbox = m_analysisMailbox;
    m_analyzer->setProgressCallback([mailbox](double progress, bool active,
                                                  WaveformAnalyzer::AnalysisGeneration generation) {
        mailbox->publishProgress(progress, active, generation);
    });
    m_analyzer->setStatusCallback([mailbox](analysis::AnalysisStatus status, auto generation) {
        mailbox->publishStatus({std::move(status), generation});
    });
    m_analyzer->setCompletionCallback([mailbox](bool completed,
                                                  WaveformAnalyzer::AnalysisGeneration generation,
                                                  const QString& filePath,
                                                  WaveformAnalyzer::ResultPtr result) {
        mailbox->publish({completed, generation, filePath, std::move(result)});
    });
    analysis::vocal::StemSource vocalStems;
    if (m_stemCacheDirectory)
        vocalStems.cacheDirectory = brockdj::stems::pathFromUtf8(m_stemCacheDirectory().toStdString());
    m_currentGeneration = m_analyzer->startAnalysis(
        m_current.filePath, 0.0, 0, m_trackData->createAnalysisSeed(), m_current.options, m_reanalyze,
        true, std::move(vocalStems));
    m_resultDrainTimer.start();
}

void LibraryAnalysisManager::drainAnalysisMailbox()
{
    if (!m_analysisMailbox || m_pendingWrite != 0) return;

    const bool workerStopped = m_analyzer && !m_analyzer->isThreadRunning();
    const auto completion = m_analysisMailbox->take();
    bool changed = false;
    if (auto publication = m_analysisMailbox->takeStatus();
        publication && publication->generation == m_currentGeneration && publication->analysis != m_status) {
        m_status = std::move(publication->analysis);
        changed = true;
    }
    double currentProgress = 0.0;
    bool active = false;
    WaveformAnalyzer::AnalysisGeneration progressGeneration = 0;
    if (m_analysisMailbox->takeProgress(currentProgress, active, progressGeneration)
        && progressGeneration == m_currentGeneration) {
        const double nextProgress = std::clamp(currentProgress, m_currentProgress, 0.99);
        if (!qFuzzyCompare(m_currentProgress + 1.0, nextProgress + 1.0)) {
            m_currentProgress = nextProgress;
            changed = true;
        }
    }
    if (changed) emit progressChanged();

    if (completion) {
        if (completion->generation != m_currentGeneration
            || completion->filePath != m_current.filePath)
            return;
        const auto& result = completion->result;
        const QFileInfo file(completion->filePath);
        if (!file.isFile() || !file.isReadable() || file.size() <= 0) {
            ++m_skipped;
            finishCurrent(true, tr("Übersprungen · Datei nicht mehr verfügbar"));
            return;
        }
        if (completion->completed && result && m_hadAutomaticGrid && result->beats.empty()) {
            finishCurrent(false, tr("Kein neues Beatgrid erkannt · bisherige Analyse beibehalten"));
            return;
        }
        const bool queued = completion->completed && result && m_db && file.isFile()
            && static_cast<std::uint64_t>(file.size()) == result->identity.fileSize
            && file.lastModified().toMSecsSinceEpoch() == result->identity.fileModifiedMs
            && m_db->requestAnalysisPersistence(m_current.trackId, *result,
                                                LibraryDatabase::AnalysisWriter::Library, &m_pendingWrite);
        if (!queued) {
            finishCurrent(false, completion->completed ? tr("Ergebnis konnte nicht gespeichert werden")
                                                       : tr("Audiodatei konnte nicht vollständig analysiert werden"));
            return;
        }
        m_submittedBeatFingerprint = result->beatFingerprint;
        m_status.stage = tr("Analyse in der Library speichern");
        m_currentProgress = 0.99;
        emit progressChanged();
        return;
    }

    // A failed reader/validator normally publishes a negative completion. If a
    // callback is ever lost, still advance the queue once the worker stopped.
    if (workerStopped)
        finishCurrent(false);
}

void LibraryAnalysisManager::persistenceFinished(quint64 requestId, bool success, const QString& error)
{
    if (m_pendingWrite == 0 || requestId != m_pendingWrite) return;
    m_pendingWrite = 0;
    auto failure = error;
    if (success && !m_submittedBeatFingerprint.isEmpty()) {
        LibraryDatabase::AnalysisSnapshot stored;
        if (!m_db->tryGetAnalysisData(m_current.trackId, &stored)) {
            success = false;
            failure = tr("Track-Ergebnis ist nicht mehr in der Library vorhanden");
        } else if (stored.beatGridInfo.protectedFromAnalysis()) {
            m_status.beatResult = tr("Geschütztes Beatgrid beibehalten");
        } else if (stored.beatFingerprint != m_submittedBeatFingerprint) {
            success = false;
            failure = tr("Beatgrid-Herkunft konnte nicht bestätigt werden");
        }
    }
    m_submittedBeatFingerprint.clear();
    finishCurrent(success, success ? QString{} : tr("Speichern fehlgeschlagen · %1").arg(failure));
}

void LibraryAnalysisManager::finishCurrent(bool completed, const QString& error)
{
    if (m_cancelRequested)
        return;

    if (!completed) {
        ++m_failed;
        qWarning() << "[LibraryAnalysisManager] Analysis did not finish:" << m_current.filePath;
    }

    const auto result = completed && !error.isEmpty() ? error : completed
        ? (m_status.beatResult.isEmpty() ? tr("Analyse gespeichert")
            : tr("%1 · Analyse gespeichert").arg(m_status.beatResult))
        : (error.isEmpty() ? tr("Analyse fehlgeschlagen") : error);
    m_lastResult = QStringLiteral("%1 · %2").arg(result, m_currentTitle);
    m_currentProgress = 1.0;
    ++m_completed;

    if (m_analyzer)
        m_analyzer->setCompletionCallback({});
    if (m_analyzer)
        m_analyzer->shutdownAndJoin();
    m_analyzer.reset();
    m_trackData.reset();

    startNext();
}
