#include "LibraryFolderSync.h"

#include "LibraryDatabase.h"
#include "TrackIdentity.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QStandardPaths>
#include <QUrl>
#include <QtConcurrent>

#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>

using namespace brockdj::library;

namespace {

constexpr auto kEnabledKey = "folderSync.enabled";
constexpr auto kFoldersKey = "folderSync.folders";
constexpr int kFirstScanDelayMs = 10'000;
constexpr int kDebounceMs = 4'000;
constexpr int kPeriodicMs = 10 * 60 * 1000;
constexpr int kRecentFileSec = 20;     // a file that changed this recently may still be written
constexpr int kMaxWatchedFolders = 400;
constexpr int kBulkChunk = 100;

QString fromTag(const TagLib::String& value)
{
    return QString::fromStdWString(value.toWString()).trimmed();
}

// Tags, length and bitrate of one file. A file TagLib cannot read gets a length of 0.
FoundFile readFile(const QString& path)
{
    FoundFile file;
    file.path = path;
#ifdef Q_OS_WIN
    TagLib::FileRef ref(reinterpret_cast<const wchar_t*>(path.utf16()));
#else
    TagLib::FileRef ref(path.toUtf8().constData());
#endif
    if (!ref.isNull()) {
        if (const TagLib::Tag* tag = ref.tag()) {
            file.title = fromTag(tag->title());
            file.artist = fromTag(tag->artist());
            file.album = fromTag(tag->album());
            file.genre = fromTag(tag->genre());
        }
        if (const TagLib::AudioProperties* audio = ref.audioProperties()) {
            file.durationSec = audio->lengthInSeconds();
            file.bitrateKbps = audio->bitrate();
        }
    }
    if (file.title.isEmpty())
        file.title = QFileInfo(path).completeBaseName();
    file.trackId = generateTrackId(file.artist, file.title, file.durationSec, path);
    return file;
}

QString skipKey(const QFileInfo& info, const QString& canonical)
{
    return QStringLiteral("%1|%2|%3").arg(canonical).arg(info.size()).arg(info.lastModified().toSecsSinceEpoch());
}

bool isCheckable(const QString& path)
{
    return !path.isEmpty() && !path.contains(QStringLiteral("://"));
}

} // namespace

struct LibraryFolderSync::ScanResult {
    QList<FoundFile> found;
    QList<MissingTrack> missing;
    QSet<QString> knownTrackIds;
    QSet<QString> newSkips;
    bool anyFolder = false;     // at least one watched folder exists right now
    bool recentFiles = false;   // files skipped because they were just written
};

namespace {

LibraryFolderSync::ScanResult runScan(const QStringList& folders,
                                      const QList<LibraryDatabase::SyncLocation>& locations,
                                      const QSet<QString>& skipped)
{
    LibraryFolderSync::ScanResult result;
    QStringList roots;
    for (const QString& folder : folders) {
        if (QFileInfo(folder).isDir())
            roots.append(folder);
    }
    result.anyFolder = !roots.isEmpty();
    if (!result.anyFolder)
        return result;

    QSet<QString> knownFiles;
    for (const auto& location : locations) {
        result.knownTrackIds.insert(location.trackId);
        const QFileInfo info(location.path);
        const QString canonical = info.canonicalFilePath();
        if (!canonical.isEmpty()) {
            knownFiles.insert(canonical);
        } else if (isCheckable(location.path)) {
            result.missing.push_back({location.trackId, location.path, location.artist, location.title,
                                      location.durationSec});
        }
    }

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const QString& path : listAudioFiles(roots)) {
        const QFileInfo info(path);
        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || knownFiles.contains(canonical))
            continue;
        const QString key = skipKey(info, canonical);
        if (skipped.contains(key))
            continue;
        if (now - info.lastModified().toSecsSinceEpoch() < kRecentFileSec) {
            result.recentFiles = true;
            continue;
        }
        FoundFile file = readFile(path);
        if (file.durationSec <= 0) {
            result.newSkips.insert(key);   // unreadable or empty: try again only if it changes
            continue;
        }
        result.found.push_back(file);
    }
    return result;
}

} // namespace

LibraryFolderSync::LibraryFolderSync(LibraryDatabase* database)
    : QObject(database)
    , m_db(database)
{
    m_debounce.setSingleShot(true);
    connect(&m_debounce, &QTimer::timeout, this, &LibraryFolderSync::scan);
    m_periodic.setInterval(kPeriodicMs);
    m_periodic.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_periodic, &QTimer::timeout, this, &LibraryFolderSync::scan);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (m_enabled)
            m_debounce.start(kDebounceMs);
    });
}

QString LibraryFolderSync::defaultFolder() const
{
    return QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
}

void LibraryFolderSync::databaseOpened()
{
    m_enabled = m_db->getSetting(QString::fromLatin1(kEnabledKey), QStringLiteral("0")) == QLatin1String("1");
    const QString stored = m_db->getSetting(QString::fromLatin1(kFoldersKey));
    m_folders = stored.isEmpty() ? QStringList{defaultFolder()} : stored.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    m_folders.removeAll(QString());
    emit enabledChanged();
    emit foldersChanged();
    rebuildWatcher();
    if (m_enabled) {
        m_periodic.start();
        scheduleScan(kFirstScanDelayMs);
    }
}

void LibraryFolderSync::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    saveSettings();
    emit enabledChanged();
    rebuildWatcher();
    if (m_enabled) {
        m_periodic.start();
        scheduleScan(500);
    } else {
        m_periodic.stop();
        m_debounce.stop();
        setStatus(QString());
    }
}

void LibraryFolderSync::addFolder(const QString& urlOrPath)
{
    const QUrl url(urlOrPath);
    QString path = url.isLocalFile() ? url.toLocalFile() : urlOrPath;
    path = QDir::cleanPath(path);
    if (path.isEmpty() || !QFileInfo(path).isDir())
        return;
    // A folder inside a watched folder is already covered.
    for (const QString& existing : std::as_const(m_folders)) {
        if (path == existing || path.startsWith(existing + QLatin1Char('/')))
            return;
    }
    // A new parent replaces the folders it contains.
    m_folders.removeIf([&path](const QString& existing) { return existing.startsWith(path + QLatin1Char('/')); });
    m_folders.append(path);
    saveSettings();
    emit foldersChanged();
    rebuildWatcher();
    if (m_enabled)
        scheduleScan(500);
}

void LibraryFolderSync::removeFolder(const QString& path)
{
    if (!m_folders.removeOne(path))
        return;
    saveSettings();
    emit foldersChanged();
    rebuildWatcher();
}

void LibraryFolderSync::scanNow()
{
    m_manualScan = true;
    scan();
}

void LibraryFolderSync::saveSettings()
{
    if (!m_db)
        return;
    m_db->setSetting(QString::fromLatin1(kEnabledKey), m_enabled ? QStringLiteral("1") : QStringLiteral("0"));
    m_db->setSetting(QString::fromLatin1(kFoldersKey), m_folders.join(QLatin1Char('\n')));
}

void LibraryFolderSync::rebuildWatcher()
{
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    if (!m_enabled)
        return;
    // Watching every nested folder would use up the system's change-notification slots on a
    // big collection. The folders and their direct sub folders are watched; the periodic scan
    // covers the rest.
    QStringList watched;
    for (const QString& folder : std::as_const(m_folders)) {
        if (!QFileInfo(folder).isDir())
            continue;
        watched.append(folder);
        const auto subs = QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable);
        for (const QString& sub : subs) {
            if (watched.size() >= kMaxWatchedFolders)
                break;
            watched.append(QDir(folder).filePath(sub));
        }
    }
    if (!watched.isEmpty())
        m_watcher.addPaths(watched);
}

void LibraryFolderSync::scheduleScan(int delayMs)
{
    m_debounce.start(delayMs);
}

void LibraryFolderSync::setStatus(const QString& status)
{
    if (m_status == status)
        return;
    m_status = status;
    emit statusChanged();
}

void LibraryFolderSync::setScanning(bool scanning)
{
    if (m_scanning == scanning)
        return;
    m_scanning = scanning;
    emit scanningChanged();
}

void LibraryFolderSync::scan()
{
    const bool manual = std::exchange(m_manualScan, false);
    if (!m_db || (!m_enabled && !manual) || m_folders.isEmpty())
        return;
    if (m_scanning) {
        m_rescanQueued = true;
        return;
    }
    if (m_db->healthBusy()) {      // another library task is running: try again shortly
        m_manualScan = manual;
        scheduleScan(15'000);
        return;
    }

    setScanning(true);
    setStatus(tr("Scanning music folders…"));
    const auto locations = m_db->allLocationsForSync();
    auto* watcher = new QFutureWatcher<ScanResult>(this);
    connect(watcher, &QFutureWatcher<ScanResult>::finished, this, [this, watcher] {
        const ScanResult result = watcher->result();
        watcher->deleteLater();
        finishScan(result);
    });
    watcher->setFuture(QtConcurrent::run([folders = m_folders, locations, skipped = m_skipped] {
        return runScan(folders, locations, skipped);
    }));
}

LibraryFolderSync::Applied LibraryFolderSync::applyPlan(const FolderSyncPlan& plan)
{
    Applied applied;
    for (const FolderMove& move : plan.moves) {
        if (m_db->relocateLocation(move.oldPath, move.newPath))
            ++applied.moved;
        else
            ++applied.conflicts;
    }
    // Many inserts in one transaction are much faster than one commit per track.
    for (qsizetype start = 0; start < plan.additions.size(); start += kBulkChunk) {
        const bool bulk = m_db->beginBulkWrite();
        for (qsizetype i = start; i < std::min<qsizetype>(plan.additions.size(), start + kBulkChunk); ++i) {
            const FoundFile& file = plan.additions[i];
            if (m_db->addTrack(file.trackId, file.title, file.artist, file.durationSec, file.path,
                               file.bitrateKbps, file.genre, file.album))
                ++applied.added;
            else
                ++applied.conflicts;
        }
        if (bulk)
            m_db->endBulkWrite();
    }
    return applied;
}

void LibraryFolderSync::finishScan(const ScanResult& result)
{
    setScanning(false);
    m_skipped.unite(result.newSkips);

    QString status;
    if (!result.anyFolder) {
        status = tr("None of the music folders is available right now.");
    } else {
        const FolderSyncPlan plan = planFolderSync(result.found, result.missing, result.knownTrackIds);
        // Copies of intact tracks would be looked at again every scan: remember them.
        for (const FoundFile& file : result.found) {
            const bool added = std::any_of(plan.additions.cbegin(), plan.additions.cend(),
                                           [&file](const FoundFile& f) { return f.path == file.path; });
            const bool moved = std::any_of(plan.moves.cbegin(), plan.moves.cend(),
                                           [&file](const FolderMove& m) { return m.newPath == file.path; });
            if (!added && !moved) {
                const QFileInfo info(file.path);
                m_skipped.insert(skipKey(info, info.canonicalFilePath()));
            }
        }
        const Applied applied = applyPlan(plan);
        const QString time = QLocale().toString(QTime::currentTime(), QLocale::ShortFormat);
        status = tr("Last scan %1 · %2 new · %3 found again").arg(time).arg(applied.added).arg(applied.moved);
        if (applied.conflicts > 0)
            status += tr(" · %1 skipped").arg(applied.conflicts);
    }
    setStatus(status);

    // Files that were still being written are picked up shortly after.
    if (result.recentFiles || m_rescanQueued) {
        m_rescanQueued = false;
        scheduleScan(30'000);
    }
}
