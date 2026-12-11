#include "LibraryDatabase.h"
#include "RekordboxXml.h"
#include "library/usb/RekordboxUsbWriter.h"
#include "library/devices/rekordbox/RekordboxDeviceSource.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace {

QVariantMap exportFailure(const QString& error)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
}

QString validateTarget(const QDir& root, const QStorageInfo& volume, const QString& ownStage = {})
{
    const auto path = QFileInfo(root.path()).canonicalFilePath();
    if (path.isEmpty() || !volume.isReady() || volume.isReadOnly()
        || path != QFileInfo(volume.rootPath()).canonicalFilePath()
        || path == QFileInfo(QStorageInfo::root().rootPath()).canonicalFilePath())
        return QStringLiteral("Wähle einen beschreibbaren USB-Stick.");

    const auto format = volume.fileSystemType().toLower();
    if (format != "fat32" && format != "fat" && format != "vfat" && format != "msdos"
        && format != "exfat" && format != "hfs" && format != "hfsplus")
        return QStringLiteral("Dieses Dateisystem ist für den Player-Export nicht freigegeben.");

    for (const auto& entry : root.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        if (entry == ownStage)
            continue;
        if (entry.compare(QStringLiteral("PIONEER"), Qt::CaseInsensitive) == 0
            || entry.compare(QStringLiteral("Contents"), Qt::CaseInsensitive) == 0
            || entry.startsWith(QStringLiteral(".brockdj-rb-export-"), Qt::CaseInsensitive))
            return QStringLiteral("Wähle einen USB-Stick ohne vorhandene Geräte-Library oder unterbrochenen Export.");
    }
    return {};
}

QString validateStagedLibrary(const QTemporaryDir& stage, qsizetype trackCount, const QString& playlistName)
{
    const auto legacy = rekordbox::PdbReader{}.readReadOnly(
        stage.filePath(QStringLiteral("PIONEER/rekordbox/export.pdb")));
    const auto modern = rekordbox::DeviceSource{}.readIndexReadOnly(stage.path(), QStringLiteral("export"));
    if (!legacy.ok || !modern.ok) {
        const QString error = !legacy.ok ? legacy.error : modern.error;
        return error.isEmpty() ? QStringLiteral("Die erzeugten Player-Datenbanken sind unlesbar.") : error;
    }
    if (modern.index.kind != rekordbox::DeviceLibraryKind::DeviceLibraryPlus
        || legacy.tracks.size() != trackCount || modern.index.tracks.size() != trackCount
        || legacy.playlists.size() != 1 || modern.index.playlists.size() != 1
        || legacy.playlists.first().name != playlistName || modern.index.playlists.first().name != playlistName
        || legacy.playlists.first().trackIds.size() != trackCount
        || legacy.playlists.first().trackIds != modern.index.playlists.first().trackIds
        || !std::all_of(modern.index.tracks.cbegin(), modern.index.tracks.cend(), [](const auto& track) {
            return !track.audioPath.isEmpty() && !track.analysisPath.isEmpty();
        }))
        return QStringLiteral("Die erzeugten Player-Datenbanken konnten nicht vollständig geprüft werden.");
    return {};
}

QVariantMap writePlayerUsb(const QString& mountPath, const brockdj::library::RekordboxXmlLibrary& library)
{
    const QDir root(mountPath);
    const QStorageInfo volume(root.absolutePath());
    if (const auto error = validateTarget(root, volume); !error.isEmpty())
        return exportFailure(error);

    QTemporaryDir stage(root.filePath(QStringLiteral(".brockdj-rb-export-XXXXXX")));
    if (!stage.isValid())
        return exportFailure(stage.errorString());

    if (const auto error = rekordbox::writeUsbLibrary(stage.path(), library); !error.isEmpty())
        return exportFailure(error);

    const auto trackCount = library.tracks.size();
    if (const auto error = validateStagedLibrary(stage, trackCount, library.playlists.first().name); !error.isEmpty())
        return exportFailure(error);

    const QStorageInfo currentVolume(root.absolutePath());
    if (currentVolume.device() != volume.device())
        return exportFailure(QStringLiteral("Der Ziel-Stick hat sich während des Exports geändert."));
    if (const auto error = validateTarget(root, currentVolume, QFileInfo(stage.path()).fileName()); !error.isEmpty())
        return exportFailure(error);

    const auto contents = root.filePath(QStringLiteral("Contents"));
    if (!QDir().rename(stage.filePath(QStringLiteral("Contents")), contents))
        return exportFailure(QStringLiteral("Der Musikordner konnte nicht veröffentlicht werden."));
    // The device database becomes visible only after its audio is in place.
    if (!QDir().rename(stage.filePath(QStringLiteral("PIONEER")), root.filePath(QStringLiteral("PIONEER")))) {
        if (!QDir().rename(contents, stage.filePath(QStringLiteral("Contents"))))
            return exportFailure(QStringLiteral("Die Geräte-Library konnte nicht veröffentlicht werden. Der kopierte Musikordner liegt noch auf dem USB-Stick."));
        return exportFailure(QStringLiteral("Die Geräte-Library konnte nicht veröffentlicht werden."));
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("tracks"), trackCount}};
}

} // namespace

bool LibraryDatabase::rbUsbExportAvailable() const
{
    return rekordbox::DeviceIdentityReader::isSupported();
}

bool LibraryDatabase::rbUsbExportInProgressAt(const QString& mountPath) const
{
#ifdef Q_OS_WIN
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
    return !m_rbUsbExportMount.isEmpty()
        && QDir::cleanPath(mountPath).compare(m_rbUsbExportMount, caseSensitivity) == 0;
}

bool LibraryDatabase::exportRbUsb(const QString& playlistId, const QString& playlistName,
                                  const QString& mountPath)
{
    return exportRbUsbSelection(playlistId, playlistName, {}, mountPath);
}

bool LibraryDatabase::exportRbUsbTrack(const QString& trackId, const QString& mountPath)
{
    return !trackId.isEmpty() && exportRbUsbSelection({}, {}, trackId, mountPath);
}

bool LibraryDatabase::exportRbUsbSelection(const QString& playlistId, const QString& playlistName,
                                            const QString& trackId, const QString& mountPath)
{
    if (mountPath.isEmpty() || !rbUsbExportAvailable() || !beginHealthTask(QStringLiteral("rbUsbExport")))
        return false;
    brockdj::library::RekordboxXmlLibrary library;
    const auto error = trackId.isEmpty() ? prepareRbPlaylistExport(playlistId, playlistName, library)
                                         : prepareRbTrackExport(trackId, library);
    if (!error.isEmpty()) {
        finishHealthTask(exportFailure(error));
        return true;
    }
    m_rbUsbExportMount = QDir::cleanPath(mountPath);
    auto* watcher = new QFutureWatcher<QVariantMap>(this);
    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        m_rbUsbExportMount.clear();
        finishHealthTask(result);
    });
    watcher->setFuture(QtConcurrent::run([mountPath, library = std::move(library)] {
        return writePlayerUsb(mountPath, library);
    }));
    return true;
}
