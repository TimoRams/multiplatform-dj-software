#pragma once

#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "library/FolderSyncPlan.h"

class LibraryDatabase;

// Optional background sync of the library with the user's music folders.
//
// When enabled it (1) adds audio files that are new in these folders to the library and
// (2) finds tracks again whose file moved or was renamed inside the folders, keeping their
// cues, grid, rating and playlists. It never deletes tracks and never changes audio files.
// Off by default; the choice and the folders are stored in the library's settings.
class LibraryFolderSync : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QStringList folders READ folders NOTIFY foldersChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    explicit LibraryFolderSync(LibraryDatabase* database);

    // Reads the stored settings and schedules the first scan.
    void databaseOpened();

    [[nodiscard]] bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);
    [[nodiscard]] QStringList folders() const { return m_folders; }
    [[nodiscard]] bool scanning() const { return m_scanning; }
    [[nodiscard]] QString status() const { return m_status; }

    Q_INVOKABLE void addFolder(const QString& urlOrPath);
    Q_INVOKABLE void removeFolder(const QString& path);
    // Scans now, also when the automatic sync is off.
    Q_INVOKABLE void scanNow();
    Q_INVOKABLE QString defaultFolder() const;

    // Applies a plan to the library. Public so the result can be checked without a scan.
    struct Applied {
        int added = 0;
        int moved = 0;
        int conflicts = 0;
    };
    Applied applyPlan(const brockdj::library::FolderSyncPlan& plan);

    // What one background scan found; filled by a worker thread without touching the database.
    struct ScanResult;

signals:
    void enabledChanged();
    void foldersChanged();
    void scanningChanged();
    void statusChanged();

private:
    void scan();
    void finishScan(const ScanResult& result);
    void saveSettings();
    void rebuildWatcher();
    void scheduleScan(int delayMs);
    void setStatus(const QString& status);
    void setScanning(bool scanning);

    LibraryDatabase* m_db = nullptr;
    bool m_enabled = false;
    QStringList m_folders;
    bool m_scanning = false;
    bool m_manualScan = false;
    bool m_rescanQueued = false;
    QString m_status;
    // Files that could not be read or are copies of intact tracks: not looked at again until
    // they change. Key: canonical path, size and modification time.
    QSet<QString> m_skipped;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QTimer m_periodic;
};
