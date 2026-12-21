#pragma once

#include <QUrl>

#include "library/devices/rekordbox/RekordboxDeviceSource.h"

#include <QAbstractItemModel>
#include <QObject>
#include <QTimer>
#include <QFileSystemWatcher>
#include <QVariantList>
#include <QVector>

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <functional>
#include <atomic>

class QStorageInfo;

class DeviceLibraryManager final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool usbWritesPending READ usbWritesPending NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(QAbstractItemModel* trackModel READ trackModel CONSTANT)
    Q_PROPERTY(int trackCount READ trackCount NOTIFY currentTracksChanged)
    Q_PROPERTY(bool trackRowsLoading READ trackRowsLoading NOTIFY trackRowsLoadingChanged)
    Q_PROPERTY(QVariantList currentPlaylists READ currentPlaylists NOTIFY currentNavigationChanged)
    Q_PROPERTY(QVariantList currentArtists READ currentArtists NOTIFY currentNavigationChanged)
    Q_PROPERTY(QVariantList currentAlbums READ currentAlbums NOTIFY currentNavigationChanged)
    Q_PROPERTY(QVariantList currentGenres READ currentGenres NOTIFY currentNavigationChanged)
    Q_PROPERTY(QVariantList currentFolders READ currentFolders NOTIFY currentNavigationChanged)
    Q_PROPERTY(QString selectedDeviceId READ selectedDeviceId NOTIFY selectedDeviceChanged)
    Q_PROPERTY(QString selectedDeviceName READ selectedDeviceName NOTIFY selectedDeviceChanged)
    Q_PROPERTY(bool selectedDeviceReady READ selectedDeviceReady NOTIFY selectedDeviceChanged)
    Q_PROPERTY(QString selectedViewName READ selectedViewName NOTIFY currentNavigationChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterTextChanged)
    Q_PROPERTY(QString sortField READ sortField NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending NOTIFY sortChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString localRbStatus READ localRbStatus NOTIFY localRbChanged)
    Q_PROPERTY(QString localRbPath READ localRbPath NOTIFY localRbChanged)
    Q_PROPERTY(bool localRbCanRemember READ localRbCanRemember CONSTANT)
    Q_PROPERTY(bool localRbRemembered READ localRbRemembered NOTIFY localRbChanged)
    Q_PROPERTY(QString localRbStorageError READ localRbStorageError NOTIFY localRbChanged)

public:
    explicit DeviceLibraryManager(QObject* parent = nullptr);
    DeviceLibraryManager(bool automaticDiscovery, QObject* parent);
    ~DeviceLibraryManager() override;

    DeviceLibraryManager(const DeviceLibraryManager&) = delete;
    DeviceLibraryManager& operator=(const DeviceLibraryManager&) = delete;

    [[nodiscard]] QVariantList devices() const { return m_devicesView; }
    Q_INVOKABLE QVariantList currentTracks() const;
    [[nodiscard]] QAbstractItemModel* trackModel() const;
    [[nodiscard]] int trackCount() const;
    [[nodiscard]] bool trackRowsLoading() const { return m_trackRowsLoading; }
    Q_INVOKABLE QVariantMap trackAt(int row) const;
    Q_INVOKABLE int indexOfTrack(const QString& trackId) const;
    [[nodiscard]] QVariantList currentPlaylists() const;
    [[nodiscard]] QVariantList currentArtists() const;
    [[nodiscard]] QVariantList currentAlbums() const;
    [[nodiscard]] QVariantList currentGenres() const;
    [[nodiscard]] QVariantList currentFolders() const;
    [[nodiscard]] QString selectedDeviceId() const { return m_selectedDeviceId; }
    [[nodiscard]] QString selectedDeviceName() const;
    [[nodiscard]] bool selectedDeviceReady() const;
    [[nodiscard]] QString selectedViewName() const { return m_selectedViewName; }
    [[nodiscard]] QString filterText() const { return m_filterText; }
    [[nodiscard]] QString sortField() const { return m_sortField; }
    [[nodiscard]] bool sortAscending() const { return m_sortAscending; }
    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString statusMessage() const { return m_statusMessage; }

    [[nodiscard]] bool usbWritesPending() const { return m_pendingUsbWrites > 0; }
    void setUsbLibraryAccess(bool readEnabled, bool writeEnabled);
    void configureLocalRb(bool enabled, bool automaticRefresh, const QString& path,
                          const QString& from, const QString& to);
    Q_INVOKABLE void refreshLocalRb();
    void setLocalRbKeyDirectory(const QString& directory);
    Q_INVOKABLE void unlockLocalRb(const QString& passphrase, bool remember = false);
    Q_INVOKABLE void forgetLocalRbKey();
    [[nodiscard]] bool localRbCanRemember() const { return !m_localRbKeyDirectory.isEmpty(); }
    [[nodiscard]] bool localRbRemembered() const { return m_localRbRemembered; }
    [[nodiscard]] QString localRbStorageError() const { return m_localRbStorageError; }
    Q_INVOKABLE QString localRbFilePath(const QUrl& url) const { return url.toLocalFile(); }
    [[nodiscard]] QString localRbStatus() const { return m_localRbStatus; }
    [[nodiscard]] QString localRbPath() const { return m_localRbPath; }
    void requestUsbEdits(const QString& sessionId, quint64 sequence, const QVariantMap& changes);
    Q_INVOKABLE void restoreAudioFilename(const QString& trackId, const QUrl& replacement);
    Q_INVOKABLE void recoverUsbEdits(const QString& deviceId);

    // BROCKDJ Link: the track library of another BROCKDJ instance shows up as a
    // read-only source. Rows are the ones the peer lists (title, artist, ..., path).
    void setLinkLibrary(const QString& instanceId, const QString& name, const QVariantList& rows);
    void setLinkLibraryStatus(const QString& instanceId, const QString& name, const QString& status);
    void removeLinkLibrary(const QString& instanceId);
    void linkLibraryUnchanged(const QString& instanceId);
    Q_INVOKABLE void refreshLinkLibrary(const QString& deviceId);
    // Hands a track of a linked library to a player of a (possibly third) instance.
    Q_INVOKABLE void requestLinkSend(const QString& trackId, const QString& targetInstance, int targetSlot);
public slots:
    void rescanNow();
    void refreshExport(const QString& mountPath);
    QVariantList playlistsForDevice(const QString& id) const;

public:
    Q_INVOKABLE void mountDevice(const QString& deviceId);
    // Pending preparation is nullopt. An empty string means ready.
    void setEjectGuard(std::function<std::optional<QString>(const QString&, const QString&)> guard)
    { m_ejectGuard = std::move(guard); }
    Q_INVOKABLE void ejectDevice(const QString& deviceId);
    Q_INVOKABLE void chooseDevice(const QString& deviceId);
    Q_INVOKABLE void chooseTracks();
    Q_INVOKABLE void choosePlaylists();
    Q_INVOKABLE void choosePlaylist(const QString& playlistId);
    Q_INVOKABLE void chooseCategory(const QString& category, const QString& value);
    Q_INVOKABLE void setFilterText(const QString& text);
    Q_INVOKABLE void setSort(const QString& field, bool ascending);
    Q_INVOKABLE void toggleSort(const QString& field);
    Q_INVOKABLE void requestDeckLoad(const QString& sourceAwareTrackId,
                                     const QString& deckLetter);
    using DeckLoadCompletion = std::function<void(const QVariantMap&, const QString&)>;
    void requestDeckLoad(const QString& sourceAwareTrackId, const QString& deckLetter,
                         DeckLoadCompletion completion);

    // Deterministic volume snapshots for lifecycle tests. These paths are only
    // inspected; the method performs no filesystem mutations.
    void inspectTestMounts(const QStringList& mountPaths);
    void inspectTestSystemDevices(const QVariantList& devices);
    void setEjectBackendForTesting(std::function<QString(const QString&)> backend)
    { m_testEjectBackend = std::move(backend); }

signals:
    void localRbChanged();
    void audioRestoreFinished(const QString& trackId, bool success, const QString& message);
    void usbEditsFinished(const QString& sessionId, quint64 sequence, bool success, const QString& message);
    void devicesChanged();
    void currentTracksChanged();
    void trackRowsLoadingChanged();
    void currentNavigationChanged();
    void selectedDeviceChanged();
    void filterTextChanged();
    void sortChanged();
    void busyChanged();
    void statusMessageChanged();
    void deviceRemoved(const QString& deviceId);
    void deviceEjectRequested(const QString& deviceId);
    void deviceEjectFinished(const QString& deviceId, bool success);
    void deckLoadReady(const QString& deckLetter, const QVariantMap& request);
    void deckLoadFailed(const QString& deckLetter, const QString& message);
    // The user wants a track of a linked player's library on a deck: fetch the file first.
    void linkTrackRequested(const QString& instanceId, const QString& remotePath, const QString& deckLetter);
    void linkLibraryRefreshRequested(const QString& instanceId);
    void linkSendRequested(const QString& ownerInstance, const QString& remotePath,
                           const QString& targetInstance, int targetSlot);

private:
    struct DeviceState;
    struct SystemVolume;
    struct EjectOperation;
    struct UsbEditSession;
    class TrackModel;
    enum class View { Device, Tracks, Playlists, Playlist, Category };
    struct WorkerTask {
        enum class Kind { Index, LocalRb, LocalRbRows, Analysis, Edit, Recover, RestoreAudio } kind = Kind::Index;
        std::shared_ptr<UsbEditSession> editSession;
        QVariantMap changes;
        quint64 sequence = 0;
        quint64 generation = 0;
        QString deviceId;
        QString mountPath;
        QString deckLetter;
        QString trackId;
        QString replacementAudioPath;
        QByteArray passphrase;
        QString pathFrom;
        QString pathTo;
        QVector<quint32> viewTrackIds;
        std::optional<rekordbox::Playlist> localPlaylist;
        quint64 localRevision = 0;
        bool allTracks = false;
        bool allowEditSnapshot = false;
        bool engineDj = false;
        QString filter;
        QString sortField;
        bool sortAscending = true;
        bool preserveOrder = false;
        std::shared_ptr<const rekordbox::DeviceIndex> index;
        std::shared_ptr<const rekordbox::DeviceIndex> previousRowIndex;
        QVector<const rekordbox::Track*> previousRows;
    };

    void inspectStorageVolumes(const QList<QStorageInfo>& volumes);
    void inspectMountPaths(const QStringList& paths);
    void refreshSystemVolumes();
    void applySystemVolumes(QVector<SystemVolume> volumes);
    void continueEject(const std::shared_ptr<EjectOperation>& operation);
    void prepareEject(const std::shared_ptr<EjectOperation>& operation);
    void finishEject(const QStringList& deviceIds, bool success, const QString& message);
    void finishDeviceOperation(const QStringList& deviceIds, bool success,
                               const QString& message);
    void publishDevices();
    void queueIndex(const QString& deviceId);
    void updateLocalRbWatch();
    void workerLoop(bool localBrowser);
    [[nodiscard]] QString localRbKeyPath() const;
    void restoreLocalRbKey();
    void rememberLocalRbKey();
    void applyIndexResult(QString deviceId, quint64 generation,
                          rekordbox::DeviceSource::Result result);
    void applyAnalysisResult(QString deviceId, quint64 generation,
                             QString deckLetter, rekordbox::Track track,
                             std::shared_ptr<const rekordbox::DeviceIndex> sourceIndex,
                             rekordbox::AnalysisReader::Result result,
                             std::shared_ptr<UsbEditSession> editSession);
    void refreshSelectedView(const DeviceState& device, bool retainRows = false);
    void rebuildCurrentTracks();
    void clearTrackRows();
    void setTrackRowsLoading(bool loading);
    void setBusy(bool value);
    void setStatusMessage(QString value);
    [[nodiscard]] std::shared_ptr<const rekordbox::DeviceIndex> selectedIndex() const;
    [[nodiscard]] static QVariantMap trackMap(const rekordbox::Track& track,
                                             const QString& sourceId, const QString& mountPath);
    [[nodiscard]] static QVector<const rekordbox::Track*> selectTrackRows(const WorkerTask& task);

    bool m_usbReadEnabled = true;
    std::atomic<bool> m_usbReadAllowed {true};
    std::shared_ptr<std::atomic<bool>> m_usbWriteAllowed = std::make_shared<std::atomic<bool>>(false);
    QHash<QString, std::shared_ptr<UsbEditSession>> m_usbEditSessions;
    int m_pendingUsbWrites = 0;
    std::function<std::optional<QString>(const QString&, const QString&)> m_ejectGuard;
    std::function<QString(const QString&)> m_testEjectBackend;
    QHash<QString, DeviceState> m_devices;
    QHash<QString, QPair<QString, QString>> m_linkTracks; // track id -> (instance, remote path)
    QStringList m_deviceOrder;
    QVariantList m_devicesView;
    std::unique_ptr<TrackModel> m_trackModel;
    bool m_trackRowsLoading = false;
    QString m_selectedDeviceId;
    View m_selectedView = View::Device;
    quint64 m_selectedPlaylistId = 0;
    QString m_selectedCategory;
    QString m_selectedCategoryValue;
    QString m_selectedViewName = QStringLiteral("Devices");
    QString m_filterText;
    QString m_sortField = QStringLiteral("title");
    bool m_sortAscending = true;
    bool m_busy = false;
    QString m_statusMessage;
    QVector<quint32> m_viewTrackIds;
    bool m_preservePlaylistOrder = false;
    quint64 m_generation = 0;
    quint64 m_nextDeckLoad = 0;
    QHash<QString, quint64> m_latestDeckLoads;
    QHash<QString, DeckLoadCompletion> m_deckLoadCompletions;
    QTimer m_pollTimer;
    QFileSystemWatcher m_localRbWatch;
    QTimer m_localRbDebounce;
    QTimer m_localRbPoll;
    QString m_localRbPath;
    QString m_localRbStatus;
    QString m_localRbFrom;
    QString m_localRbTo;
    QByteArray m_localRbPassphrase;
    QString m_localRbKeyDirectory;
    QString m_localRbStorageError;
    bool m_localRbRemembered = false;
    bool m_localRbRememberPending = false;
    QByteArray m_localRbRevision;
    quint64 m_localRbGeneration = 0;
    quint64 m_localRbRowsGeneration = 0;
    bool m_localRbEnabled = false;
    bool m_localRbAuto = false;
    bool m_localRbRetryPending = false;
    bool m_systemRefreshPending = false;
    bool m_systemRefreshAgain = false;

    std::mutex m_workerMutex;
    std::condition_variable m_workerCondition;
    std::deque<WorkerTask> m_tasks;
    std::condition_variable m_localBrowserCondition;
    std::deque<WorkerTask> m_localBrowserTasks;
    bool m_workerStopping = false;
    std::thread m_worker;
    std::thread m_localBrowserWorker;
};
