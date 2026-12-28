#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QSqlDatabase>
#include <array>
#include <vector>
#include <QTimer>
#include <QVariantList>
#include <QHash>
#include <QList>
#include <vector>
#include <memory>

#include "domain/TrackData.h"
#include "domain/DomainTypes.h"
#include "library/persistence/DatabaseWorker.h"
#include "analysis/AnalysisTypes.h"

class LibraryTableModel;
class LibraryFolderSync;
namespace brockdj::library { struct RekordboxXmlLibrary; }

class LibraryDatabase : public QObject
{
    Q_OBJECT

public:
    struct AnalysisSnapshot {
        double bpm = 0.0;
        QString key;
        bool isAnalyzed = false;
        qint64 firstBeatSample = 0;
        double sampleRate = 44100.0;
        int analysisVersion = 0;
        analysis::AnalysisSectionVersions sectionVersions;
        bool hasSectionVersions = false;
        QString beatFingerprint, keyFingerprint;
        QVariantMap keyEvidence;
        TrackData::ConfidenceInfo confidence;
        TrackData::BeatGridInfo beatGridInfo;
        std::vector<TrackData::BeatMarker> beatGrid;
    };

    explicit LibraryDatabase(QObject* parent = nullptr);
    ~LibraryDatabase() override;

    bool open();

    // Insert or update a track + its file location.
    Q_INVOKABLE bool addTrack(const QString& trackId,
                              const QString& title,
                              const QString& artist,
                              int durationSec,
                              const QString& filePath,
                              int bitrateKbps = 0,
                              const QString& genre = {},
                              const QString& album = {},
                              const QString& comment = {},
                              qint64 dateAdded = 0);

    bool tryGetAnalysisData(const QString& trackId, AnalysisSnapshot* out) const;
    enum class AnalysisWriter { Deck, Library, ManualGrid };
    static QString trackStatusSql();
    bool libraryAnalysisPending(const QString& trackId) const;
    bool requestAnalysisPersistence(const QString& trackId,
                                    const analysis::AnalysisResult& result,
                                    AnalysisWriter writer = AnalysisWriter::Deck, quint64* requestId = nullptr);

    // Segment JSON helpers for DB storage and QML bridge.
    static QString trackSegmentsToJson(const std::vector<TrackSegment>& segments);
    static QVariantList trackSegmentsJsonToVariantList(const QString& json);

    Q_INVOKABLE bool updateTrackSegments(const QString& trackId,
                                         const std::vector<TrackSegment>& segments);
    Q_INVOKABLE QVariantList trackSegmentsForTrack(const QString& trackId) const;

    // Hotcue persistence (8 slots per track, index 0..7).
    Q_INVOKABLE bool upsertCuePoint(const QString& trackId,
                                    int cueIndex,
                                    double positionSec,
                                    const QString& label,
                                    const QString& colorHex);
    Q_INVOKABLE bool deleteCuePoint(const QString& trackId, int cueIndex);
    Q_INVOKABLE QVariantList cuePointsForTrack(const QString& trackId) const;

    // Saved loop persistence (8 slots per track, index 0..7).
    Q_INVOKABLE bool upsertSavedLoop(const QString& trackId,
                                     int loopIndex,
                                     double inSec,
                                     double outSec,
                                     const QString& label,
                                     const QString& colorHex);
    Q_INVOKABLE bool deleteSavedLoop(const QString& trackId, int loopIndex);
    Q_INVOKABLE QVariantList savedLoopsForTrack(const QString& trackId) const;

    // Main CUE persistence (single point per track, seconds, <0 means unset).
    Q_INVOKABLE bool upsertMainCuePoint(const QString& trackId, double positionSec);
    Q_INVOKABLE double mainCuePointForTrack(const QString& trackId) const;

    // Retrieve the track_id for a given file path (returns empty string if not found).
    Q_INVOKABLE QString trackIdForFilePath(const QString& filePath) const;

    // Every file location with the data needed to recognise the same recording elsewhere.
    struct SyncLocation {
        QString trackId;
        QString path;
        QString artist;
        QString title;
        int durationSec = 0;
    };
    [[nodiscard]] QList<SyncLocation> allLocationsForSync() const;
    // Moves one file location to a new path. Cues, grid, playlists and the cached waveform stay
    // with the track. False when the old path is unknown or the new path already belongs to a track.
    bool relocateLocation(const QString& oldPath, const QString& newPath);
    // Wraps many writes in one transaction. Only for short, synchronous use on the main thread.
    bool beginBulkWrite() { return m_db.isOpen() && m_db.transaction(); }
    void endBulkWrite() { if (!m_db.commit()) m_db.rollback(); }

    // Adds music from watched folders automatically and finds moved files again (off by default).
    Q_PROPERTY(QObject* folderSync READ folderSyncObject CONSTANT)
    [[nodiscard]] QObject* folderSyncObject() const;

    // ── Per-track user metadata ────────────────────────────────────────────
    Q_INVOKABLE bool setTrackRating(const QString& trackId, int rating);   // 0–5
    Q_INVOKABLE bool setTrackEnergy(const QString& trackId, int energy);   // 0–5
    Q_INVOKABLE bool setTrackColor(const QString& trackId, const QString& colorHex);
    Q_INVOKABLE bool setTrackNotes(const QString& trackId, const QString& notes);
    // Edit text fields in the library only (the audio file is never written). `fields` may hold
    // title, artist, album, genre and comment; unknown keys are ignored, an empty title is kept as is.
    Q_INVOKABLE bool updateTrackMetadata(const QString& trackId, const QVariantMap& fields);
    // Batch variants: one transaction and one change notification for the whole selection.
    // `fields` may also hold rating and energy (0-5) and color ("" or "#RRGGBB").
    // Return the number of tracks changed, or -1 when nothing was written.
    Q_INVOKABLE int updateTracksMetadata(const QStringList& trackIds, const QVariantMap& fields);
    Q_INVOKABLE int addTagToTracks(const QStringList& trackIds, const QString& tagId);
    // Returns map with: rating, energy, color, notes, title, artist, genre, album, comment, playCount, lastPlayed, dateAdded
    Q_INVOKABLE QVariantMap getTrackMeta(const QString& trackId) const;

    // ── Tag system ─────────────────────────────────────────────────────────
    // Returns new tag id, or empty on failure.
    Q_INVOKABLE QString createTag(const QString& name, const QString& colorHex = "#888888");
    Q_INVOKABLE bool deleteTag(const QString& tagId);
    Q_INVOKABLE bool renameTag(const QString& tagId, const QString& newName);
    Q_INVOKABLE bool setTagColor(const QString& tagId, const QString& colorHex);
    // Returns [{id, name, color}, ...]
    Q_INVOKABLE QVariantList getAllTags() const;
    Q_INVOKABLE bool addTagToTrack(const QString& trackId, const QString& tagId);
    Q_INVOKABLE bool removeTagFromTrack(const QString& trackId, const QString& tagId);
    // Returns [{id, name, color}, ...]
    Q_INVOKABLE QVariantList getTagsForTrack(const QString& trackId) const;
    // Returns full track maps (same format as getPlaylistTracks) for tag.
    Q_INVOKABLE QVariantList getTracksForTag(const QString& tagId) const;
    Q_INVOKABLE bool isTagOnTrack(const QString& trackId, const QString& tagId) const;

    // ── Favorites ─────────────────────────────────────────────────────────
    Q_INVOKABLE bool addToFavorites(const QString& trackId);
    Q_INVOKABLE bool removeFromFavorites(const QString& trackId);
    Q_INVOKABLE bool isFavorite(const QString& trackId) const;
    Q_INVOKABLE QVariantList getFavoriteTracks() const;
    // Id, title, artist of every track (title falls back to the file name): the index of the request page.
    [[nodiscard]] std::vector<std::array<QString, 3>> trackTitleList() const;

    // ── Prepare Crate ──────────────────────────────────────────────────────
    Q_INVOKABLE bool addToPrepareCrate(const QString& trackId);
    Q_INVOKABLE bool removeFromPrepareCrate(const QString& trackId);
    Q_INVOKABLE bool clearPrepareCrate();
    Q_INVOKABLE QVariantList getPrepareCrateTracks() const;
    Q_INVOKABLE bool savePrepareCrateAsPlaylist(const QString& name);
    Q_INVOKABLE bool setPrepareCratePosition(const QString& trackId, int position);

    // ── Track Queue ────────────────────────────────────────────────────────
    Q_INVOKABLE bool enqueueTrack(const QString& trackId);
    Q_INVOKABLE bool dequeueTrack(const QString& trackId);
    Q_INVOKABLE bool clearQueue();
    Q_INVOKABLE QVariantList getQueueTracks() const;
    Q_INVOKABLE bool setQueuePosition(const QString& trackId, int position);

    // ── Play History ───────────────────────────────────────────────────────
    Q_INVOKABLE bool logPlay(const QString& trackId);
    // period: "today" | "week" | "month" | "all"
    // Returns one row per real play event:
    // [{historyId, playedAt, trackId, title, artist, bpm, key, playCount, lastPlayed, filePath, ...}, ...]
    Q_INVOKABLE QVariantList getPlayHistory(const QString& period = "all") const;

    // ── Smart Collections ──────────────────────────────────────────────────
    // rulesJson: [{field, op, value}, ...] — see evaluateSmartCollection for ops.
    // Returns new collection id, or empty on failure.
    Q_INVOKABLE QString createSmartCollection(const QString& name, const QString& rulesJson);
    Q_INVOKABLE bool deleteSmartCollection(const QString& id);
    Q_INVOKABLE bool updateSmartCollection(const QString& id, const QString& name, const QString& rulesJson);
    // Returns [{id, name, rulesJson}, ...]
    Q_INVOKABLE QVariantList getAllSmartCollections() const;
    // Evaluate rules and return matching tracks (same map format as getPlaylistTracks).
    Q_INVOKABLE QVariantList evaluateSmartCollection(const QString& rulesJson) const;

    // ── Playlist management ────────────────────────────────────────────────
    // Returns new playlist id, or empty string on failure.
    Q_INVOKABLE QString createPlaylist(const QString& name,
                                       const QString& parentId = QString());
    Q_INVOKABLE bool deletePlaylist(const QString& playlistId);
    Q_INVOKABLE bool renamePlaylist(const QString& playlistId, const QString& newName);
    // Update the drag-reorder sort position of a playlist.
    Q_INVOKABLE bool setPlaylistSortOrder(const QString& playlistId, int sortOrder);

    // Returns list of {id, name, parentId, sortOrder, trackCount} maps.
    Q_INVOKABLE QVariantList getAllPlaylists() const;

    Q_INVOKABLE bool addTrackToPlaylist(const QString& playlistId, const QString& trackId);
    Q_INVOKABLE bool removeTrackFromPlaylist(const QString& playlistId, const QString& trackId);
    Q_INVOKABLE bool setPlaylistTrackPosition(const QString& playlistId, const QString& trackId, int newPosition);
    // Returns list of full track maps {trackId, title, artist, durationSec, bpm, key,
    // bitrateKbps, isAnalyzed, filePath, genre, album, rating, energy, color, notes, playCount} ordered by position.
    Q_INVOKABLE QVariantList getPlaylistTracks(const QString& playlistId) const;
    Q_INVOKABLE QVariantList getAllTrackAnalysisItems(bool includeAnalyzed = false) const;
    // One row per track (title, artist, album, genre, key, comment, bpm, durationSec,
    // bitrateKbps, rating, color, path) for BROCKDJ Link library sharing.
    [[nodiscard]] QVariantList linkCatalog() const;
    // What a linked player needs to play `path` without analysing it: metadata, beat grid
    // (from the first audible beat on), hot cues and saved loops. Empty if the file is unknown
    // or not analysed.
    [[nodiscard]] QVariantMap linkAnalysisForPath(const QString& path) const;
    Q_INVOKABLE QVariantList getPlaylistAnalysisItems(const QString& playlistId,
                                                      bool includeAnalyzed = false) const;
    Q_INVOKABLE bool isTrackInPlaylist(const QString& playlistId, const QString& trackId) const;
    Q_INVOKABLE int getPlaylistTrackCount(const QString& playlistId) const;
    // Playlist files (M3U/M3U8, PLS, XSPF). Paths may be file:// URLs.
    // Export returns an empty string on success, otherwise an error message.
    Q_INVOKABLE QString exportPlaylistToFile(const QString& playlistId, const QString& fileUrlOrPath);
    // Creates a playlist named after the file; files not yet in the library
    // are added from their tags. Returns {ok, playlistId, name, imported,
    // added, missing, error}.
    Q_INVOKABLE QVariantMap importPlaylistFile(const QString& fileUrlOrPath,
                                               const QString& parentId = QString());
    // Move a playlist to a new parent (empty string = top level).
    Q_INVOKABLE bool setPlaylistParent(const QString& playlistId, const QString& newParentId);

    // Browse helpers for AIO library navigation ({name, trackCount} or {path, label, trackCount}).
    Q_INVOKABLE QVariantList getDistinctArtists() const;
    Q_INVOKABLE QVariantList getDistinctAlbums() const;
    Q_INVOKABLE QVariantList getDistinctKeys() const;
    Q_INVOKABLE QVariantList getLibrarySourceRoots() const;

    // ── Generic settings (stored in Meta table) ────────────────────────────
    Q_INVOKABLE QString getSetting(const QString& key, const QString& defaultValue = {}) const;
    Q_INVOKABLE bool    setSetting(const QString& key, const QString& value);

    // ── Remove track from library (DB + waveform cache) ────────────────────
    Q_INVOKABLE bool removeTrackFromLibrary(const QString& trackId);

    // ── Collection health (LibraryHealth.cpp) ──────────────────────────────
    // Counts per check (see CollectionHealth.h) without ignored tracks, plus
    // "<check>Ignored", "total" and "lastMissingScan" (Unix secs, 0 = never).
    Q_PROPERTY(bool healthBusy READ healthBusy NOTIFY healthBusyChanged)
    [[nodiscard]] bool healthBusy() const { return !m_healthTask.isEmpty(); }
    Q_INVOKABLE QVariantMap collectionHealthSummary() const;
    Q_INVOKABLE bool setHealthIssueIgnored(const QString& trackId, const QString& check, bool ignored);
    Q_INVOKABLE bool isHealthIssueIgnored(const QString& trackId, const QString& check) const;
    Q_INVOKABLE int clearHealthIgnores(const QString& check);
    // Background jobs; each ends with healthTaskFinished(task, result).
    // Returns false when another health job is running.
    Q_INVOKABLE void scanMissingFilesIfDue();
    Q_INVOKABLE bool scanMissingFiles();                                   // "scan"
    Q_INVOKABLE bool relinkTrackFile(const QString& trackId, const QString& oldPath,
                                     const QString& replacementUrl);
    Q_INVOKABLE bool relocateMissingTracks(const QString& folderUrlOrPath); // "relocate"
    Q_INVOKABLE bool refreshTagsFromFiles();                               // "tags"
    // Drops tracks whose every location is missing (and not ignored).
    Q_INVOKABLE int removeMissingTracks();
    // Imports a Rekordbox collection XML (LibraryRekordboxImport.cpp), task
    // "rekordbox". Result: {ok, error, tracks, added, updated, cues, loops,
    // grids, playlists, missingFiles}.
    Q_INVOKABLE bool importRekordboxXml(const QString& fileUrlOrPath);
    Q_INVOKABLE bool importRbUsb(const QString& mountPath, const QString& destination);
    Q_INVOKABLE QString exportRbPlaylistXml(const QString& playlistId, const QString& playlistName,
                                            const QString& fileUrlOrPath);
    Q_INVOKABLE bool rbUsbExportAvailable() const;
    Q_INVOKABLE bool exportRbUsb(const QString& playlistId, const QString& playlistName,
                                 const QString& mountPath);
    Q_INVOKABLE bool exportRbUsbTrack(const QString& trackId, const QString& mountPath);
    Q_INVOKABLE bool createPlayerUsb(const QString& mountPath, bool engine);
    Q_INVOKABLE bool exportEngineUsb(const QString& playlistId, const QString& playlistName,
                                     const QString& trackId, const QString& mountPath);
    bool rbUsbExportInProgressAt(const QString& mountPath) const;

    // Human-readable mirrored database status for the exit dialog.
    Q_PROPERTY(QString mirroredDatabaseStatus READ mirroredDatabaseStatus NOTIFY mirroredDatabaseStatusChanged)
    Q_INVOKABLE QString mirroredDatabaseStatus() const;
    Q_INVOKABLE QDateTime lastManualBackupTime() const;

    // True only when the previous session ended uncleanly *and* had pending library
    // writes — not on a normal Ctrl+C exit with no DB mutations.
    Q_PROPERTY(bool recoveryWarningNeeded READ recoveryWarningNeeded NOTIFY recoveryWarningNeededChanged)
    [[nodiscard]] bool recoveryWarningNeeded() const { return m_recoveryWarningNeeded; }
    Q_INVOKABLE QString recoveryWarningMessage() const;

    // Flush pending DB work and close the connection for clean shutdown.
    Q_INVOKABLE void shutdown(bool syncBackup = false);
    Q_INVOKABLE void requestQuickCheck();
    bool requestLibraryPage(QString sql, QVariantMap bindings, std::uint64_t generation);

    // Wire up the table model so it auto-refreshes after mutations.
    void setTableModel(LibraryTableModel* model);
    Q_INVOKABLE void playerEditStored(const QString& trackId, bool grid)
    {
        scheduleBackupSync();
        if (grid) {
            emit libraryAnalysisStored(trackId);
            emit analysisUpdated(trackId);
        } else {
            emit playerCuesStored(trackId);
            emit trackCuesChanged(trackId);
        }
    }

signals:
    void trackAdded(const QString& trackId);
    void libraryAnalysisStored(const QString& trackId);
    void libraryAnalysisPersistenceFinished(quint64 requestId, bool success, const QString& error);
    void analysisUpdated(const QString& trackId);
    void playerCuesStored(const QString& trackId);
    void trackCuesChanged(const QString& trackId);
    void mirroredDatabaseStatusChanged();
    void recoveryWarningNeededChanged();
    void playlistsChanged();
    void trackRemovedFromLibrary(const QString& trackId);
    void trackMetaChanged(const QString& trackId);
    void favoritesChanged();
    void crateChanged();
    void queueChanged();
    void historyChanged();
    void tagsChanged();
    void smartCollectionsChanged();
    void libraryPageReady(std::uint64_t generation, const QVariantList& rows,
                          const QString& error);
    void healthBusyChanged();
    void collectionHealthChanged();
    void healthTaskFinished(const QString& task, const QVariantMap& result);

private:
    bool createSchema();
    void scheduleTableModelRefresh();
    void scheduleBackupSync();
    void markSessionDirty();
    void assessPreviousSessionRecovery();
    void startDeferredBackupSync();
    void collectDatabaseWorkerResults();
    bool isHealthyDatabaseFile(const QString& path) const;
    void performMirrorSelfCheck();
    bool restorePrimaryFromBackup();
    bool copyDatabaseFile(const QString& sourcePath, const QString& targetPath) const;
    void clearDatabaseConnection();

    // Helper: build a full track-map from a positioned SELECT row.
    QVariantMap buildTrackMap(const QSqlQuery& q) const;

    bool beginHealthTask(const QString& task);
    void finishHealthTask(const QVariantMap& result);
    QVariantMap applyRekordboxLibrary(const brockdj::library::RekordboxXmlLibrary& library,
                                     const QString& folderName);
    QString prepareRbPlaylistExport(const QString& playlistId, const QString& playlistName,
                                     brockdj::library::RekordboxXmlLibrary& library) const;
    QString prepareRbTrackExport(const QString& trackId, brockdj::library::RekordboxXmlLibrary& library) const;
    QString prepareRbExport(const QVariantList& rows, const QString& playlistName,
                            brockdj::library::RekordboxXmlLibrary& library) const;
    bool exportRbUsbSelection(const QString& playlistId, const QString& playlistName,
                              const QString& trackId, const QString& mountPath, bool engine = false, bool createOnly = false);

    QSqlDatabase m_db;
    LibraryFolderSync* m_folderSync = nullptr;
    QString m_healthTask;
    QString m_rbUsbExportMount;
    LibraryTableModel* m_tableModel = nullptr;
    QString m_dbPath;
    QString m_backupDbPath;
    QString m_activeDbPath;
    QString m_manualBackupDbPath;
    QString m_lastRecoveryEvent;
    QTimer m_backupSyncTimer;
    QTimer m_databaseWorkerResultTimer;
    std::unique_ptr<DatabaseWorker> m_databaseWorker;
    std::uint64_t m_nextDatabaseRequestId = 1;
    std::uint64_t m_backupRequestId = 0;
    std::uint64_t m_quickCheckRequestId = 0;
    QHash<std::uint64_t, QString> m_pendingAnalysisWrites;
    QHash<std::uint64_t, QString> m_pendingLibraryWrites;
    bool m_primaryMirrorDegraded = false;
    bool m_backupMirrorDegraded = false;
    bool m_tableModelRefreshPending = false;
    bool m_backupSyncRunning = false;
    bool m_shutdownComplete = false;
    bool m_sessionDirty = false;
    bool m_recoveryWarningNeeded = false;

    static constexpr int kSchemaVersion = 20;
};
