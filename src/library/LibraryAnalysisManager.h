#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QTimer>
#include <QStringList>
#include <deque>
#include <memory>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "TrackData.h"
#include "waveform/WaveformAnalyzer.h"

class LibraryDatabase;

class LibraryAnalysisManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(int total READ total NOTIFY progressChanged)
    Q_PROPERTY(int completed READ completed NOTIFY progressChanged)
    Q_PROPERTY(int failed READ failed NOTIFY progressChanged)
    Q_PROPERTY(int skipped READ skipped NOTIFY progressChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(double currentProgress READ currentProgress NOTIFY progressChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY progressChanged)
    Q_PROPERTY(QString currentStage READ currentStage NOTIFY progressChanged)
    Q_PROPERTY(QString currentEngine READ currentEngine NOTIFY progressChanged)
    Q_PROPERTY(QString beatResult READ beatResult NOTIFY progressChanged)
    Q_PROPERTY(QString lastResult READ lastResult NOTIFY progressChanged)

public:
    explicit LibraryAnalysisManager(QObject* parent = nullptr);
    ~LibraryAnalysisManager() override;

    void setLibraryDatabase(LibraryDatabase* db);
    void setStemCacheDirectoryProvider(std::function<QString()> provider) { m_stemCacheDirectory = std::move(provider); }

    [[nodiscard]] bool running() const { return m_running; }
    [[nodiscard]] int total() const { return m_total; }
    [[nodiscard]] int completed() const { return m_completed; }
    [[nodiscard]] int failed() const { return m_failed; }
    [[nodiscard]] int skipped() const { return m_skipped; }
    [[nodiscard]] double progress() const;
    [[nodiscard]] double currentProgress() const { return m_currentProgress; }
    [[nodiscard]] QString currentTitle() const { return m_currentTitle; }
    [[nodiscard]] QString currentStage() const { return m_status.stage; }
    [[nodiscard]] QString currentEngine() const { return m_running ? analysis::beatEngineName(m_current.options.beatEngine) : QString{}; }
    [[nodiscard]] QString beatResult() const { return m_status.beatResult; }
    [[nodiscard]] QString lastResult() const { return m_lastResult; }

    Q_INVOKABLE void analyzeAll(bool includeAnalyzed = false);
    Q_INVOKABLE void analyzePlaylist(const QString& playlistId, bool includeAnalyzed = false);
    Q_INVOKABLE void analyzeTrack(const QString& trackId,
                                  const QString& filePath,
                                  const QString& title = QString(), const QString& engine = QString());
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearLastResult();

signals:
    void stateChanged();
    void progressChanged();
    void waveformInvalidationStarted(const QString& filePath);
    void waveformInvalidationFinished(const QString& filePath);

private:
    struct QueueItem {
        QString trackId;
        QString filePath;
        QString title;
        QStringList locations;
        analysis::AnalysisOptions options;
    };

    void enqueue(const QVariantList& items, bool reanalyze, bool batch, const QString& engine = {});
    void persistenceFinished(quint64 requestId, bool success, const QString& error);
    void startNext();
    void finishCurrent(bool completed, const QString& error = {});
    void drainAnalysisMailbox();

    LibraryDatabase* m_db = nullptr;
    std::function<QString()> m_stemCacheDirectory;
    juce::AudioFormatManager m_formatManager;

    std::deque<QueueItem> m_queue;
    QueueItem m_current;
    int m_total = 0;
    int m_completed = 0;
    int m_failed = 0;
    int m_skipped = 0;
    bool m_batch = false;
    bool m_reanalyze = false;
    bool m_hadAutomaticGrid = false;
    double m_currentProgress = 0.0;
    bool m_running = false;
    bool m_cancelRequested = false;
    QString m_currentTitle;
    analysis::AnalysisStatus m_status;
    QString m_lastResult;
    QString m_submittedBeatFingerprint;
    quint64 m_pendingWrite = 0;

    std::unique_ptr<TrackData> m_trackData;
    std::unique_ptr<WaveformAnalyzer> m_analyzer;
    std::shared_ptr<AnalyzerResultMailbox> m_analysisMailbox;
    QTimer m_resultDrainTimer;
    WaveformAnalyzer::AnalysisGeneration m_currentGeneration = 0;
    std::uint64_t m_jobGeneration = 0;
};
