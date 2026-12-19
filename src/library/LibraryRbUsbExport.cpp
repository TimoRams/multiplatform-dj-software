#include "library/usb/PlayerUsbExport.h"
#include "library/devices/ContainedMediaPath.h"
#include "library/devices/rekordbox/RekordboxAnalysisWriter.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include "library/devices/EngineLibrary.h"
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
        if (entry.startsWith(QStringLiteral(".brockdj-rb-export-"), Qt::CaseInsensitive))
            return QStringLiteral("Unvollständiger Export auf dem Stick. Bitte zuerst die Sicherung prüfen.");
    }
    if (rekordbox::AnalysisWriter::hasPendingTransaction(root.path()))
        return QStringLiteral("Offene USB-Änderungen. Bitte zuerst wiederherstellen.");
    return {};
}

} // namespace

namespace brockdj::library {
namespace {
QByteArray digest(const QString& path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || file.error() != QFile::NoError)
        return {};
    return hash.result();
}

bool matches(const QVector<rekordbox::Playlist>& lists, const RekordboxXmlLibrary& library)
{
    if (lists.size() != library.playlists.size())
        return false;
    for (const auto& wanted : library.playlists) {
        const auto found = std::ranges::find(lists, wanted.name, &rekordbox::Playlist::name);
        if (found == lists.end() || found->trackIds.size() != wanted.trackKeys.size())
            return false;
        for (qsizetype i = 0; i < found->trackIds.size(); ++i)
            if (found->trackIds[i] != wanted.trackKeys[i].toUInt())
                return false;
    }
    return true;
}

} // namespace

QString stageAndPublishUsb(const QString& mountPath, const RekordboxXmlLibrary& selection,
                           bool engine, bool update, const std::function<QString(const QString&)>& checkMount)
{
    const QDir root(mountPath);
    const auto folder = engine ? QStringLiteral("Engine Library") : QStringLiteral("PIONEER");
    const auto engineMarker = QStringLiteral("Engine Library/.brockdj-v1");
    const auto pdb = QStringLiteral("PIONEER/rekordbox/export.pdb");
    const auto modern = QStringLiteral("PIONEER/rekordbox/exportLibrary.db");
    const QStringList indexes = engine ? QStringList{engineusb::databasePath} : QStringList{pdb, modern};
    const auto unsafe = QStringLiteral("Nur passende, von BrockDJ erstellte Player-Libraries können ergänzt werden.");
    const auto changed = QStringLiteral("Die Library wurde während des Exports geändert. Bitte erneut versuchen.");
    if (selection.playlists.size() > 1 || (update && selection.playlists.isEmpty()))
        return unsafe;
    if (auto error = checkMount({}); !error.isEmpty())
        return error;
    if (root.exists(folder) != update || root.exists("Contents") != update)
        return unsafe;
    QTemporaryDir stage(root.filePath(".brockdj-rb-export-XXXXXX"));
    if (!stage.isValid())
        return stage.errorString();

    rekordbox::DeviceIndex previous;
    RekordboxXmlLibrary plan;
    QHash<QString, QByteArray> revisions;
    const auto revision = [&](const QString& name) -> QByteArray {
        const auto file = root.filePath(name);
        if (QFileInfo(file).isSymLink() || resolveContainedMediaPath(mountPath, name).isEmpty()
            || QFileInfo(file + "-wal").size() || QFileInfo(file + "-journal").size())
            return {};
        return digest(file);
    };
    if (update) {
        for (const auto& name : indexes) {
            revisions[name] = revision(name);
            if (revisions[name].isEmpty() || !QDir().mkpath(QFileInfo(stage.filePath(name)).path())
                || !QFile::copy(root.filePath(name), stage.filePath(name)))
                return unsafe;
        }
        auto current = engine ? engineusb::read(mountPath, "export")
                              : rekordbox::DeviceSource{}.readIndexReadOnly(mountPath, "export");
        if (!current.ok)
            return current.error;
        previous = std::move(current.index);
        // Older BrockDJ exports can be recognized by their numbered media paths.
        // An empty Engine collection has no such provenance.
        if (engine && previous.tracks.isEmpty() && !QFileInfo(root.filePath(engineMarker)).isFile())
            return unsafe;
        if (!engine && (previous.kind != rekordbox::DeviceLibraryKind::DeviceLibraryPlus
            || rekordbox::DeviceIdentityReader{}.readReadOnly(mountPath).name != "BrockDJ"))
            return unsafe;
        QSet<QString> names;
        for (const auto& list : previous.playlists) {
            if (list.parentId || list.folder || list.id != quint64(plan.playlists.size()+1)
                || names.contains(list.name.toCaseFolded()))
                return unsafe;
            names.insert(list.name.toCaseFolded());
            RekordboxXmlNode node;
            node.name = list.name;
            for (auto id : list.trackIds)
                node.trackKeys.append(QString::number(id));
            plan.playlists.append(node);
        }
        if (!engine) {
            const auto legacy = rekordbox::PdbReader{}.readReadOnly(stage.filePath(pdb));
            if (!legacy.ok || !matches(legacy.playlists, plan) || legacy.tracks.size() != previous.tracks.size())
                return unsafe;
        }
    }

    // Reuse a track only on exact audio file equality. Narrow by size first.
    QMultiHash<qint64, quint32> candidates;
    for (const auto& track : previous.tracks) {
        const auto path = QDir::fromNativeSeparators(root.relativeFilePath(track.audioPath));
        if (track.id == 0 || track.id > previous.tracks.size() || track.audioPath.isEmpty()
            || !(engine ? path.startsWith(QStringLiteral("Contents/%1-").arg(track.id))
                        : path.startsWith("Contents/BrockDJ/") && !track.analysisPath.isEmpty()))
            return unsafe;
        candidates.insert(QFileInfo(track.audioPath).size(), track.id);
    }
    QHash<quint32, QByteArray> hashes;
    if (!selection.playlists.isEmpty()) {
        RekordboxXmlNode list;
        list.name = selection.playlists.first().name;
        for (const auto& song : selection.tracks) {
            quint32 id = 0;
            const auto sameSize = candidates.values(QFileInfo(song.path).size());
            if (!sameSize.isEmpty()) {
                const auto hash = digest(song.path);
                if (hash.isEmpty())
                    return QStringLiteral("Quelldatei nicht lesbar: %1").arg(song.title);
                for (auto candidate : sameSize) {
                    if (!hashes.contains(candidate))
                        hashes[candidate] = digest(previous.tracks.at(previous.trackById.value(candidate)).audioPath);
                    if (hashes.value(candidate) == hash) {
                        id = candidate;
                        break;
                    }
                }
            }
            if (!id) {
                plan.tracks.append(song);
                id = previous.tracks.size() + plan.tracks.size();
            }
            if (!list.trackKeys.contains(QString::number(id)))
                list.trackKeys.append(QString::number(id));
        }
        const auto found = std::ranges::find(plan.playlists, list.name, &RekordboxXmlNode::name);
        // Engine updates only the selected list, leaving other database rows untouched.
        if (engine && found != plan.playlists.end()) {
            plan.playlists.erase(found);
            plan.playlists.append(list);
        } else if (found == plan.playlists.end())
            plan.playlists.append(list);
        else
            *found = list;
    }
    const auto error = engine
        ? engineusb::writeStaged(stage.path(), plan, update ? previous.tracks.size() : -1)
        : rekordbox::writeUsbLibrary(stage.path(), plan, update ? &previous : nullptr);
    if (!error.isEmpty())
        return error;
    if (engine && !update) {
        QFile marker(stage.filePath(engineMarker));
        if (!marker.open(QIODevice::NewOnly | QIODevice::WriteOnly) || marker.write("BrockDJ", 7) != 7 || !marker.flush())
            return QStringLiteral("Engine-Library konnte nicht gekennzeichnet werden.");
    }
    const auto check = engine ? engineusb::read(stage.path(), "export")
                              : rekordbox::DeviceSource{}.readIndexReadOnly(stage.path(), "export", false);
    const auto total = previous.tracks.size() + plan.tracks.size();
    if (!check.ok || check.index.tracks.size() != total || !matches(check.index.playlists, plan))
        return QStringLiteral("Die exportierten Tracks oder Playlists konnten nicht bestätigt werden.");
    for (const auto& t : check.index.tracks)
        if (t.id > previous.tracks.size() && (t.audioPath.isEmpty() || (!engine && t.analysisPath.isEmpty())))
            return QStringLiteral("Der exportierte Titel ist unvollständig.");
    if (!engine) {
        const auto legacy = rekordbox::PdbReader{}.readReadOnly(stage.filePath(pdb));
        if (!legacy.ok || legacy.tracks.size() != total || !matches(legacy.playlists, plan)
            || check.index.kind != rekordbox::DeviceLibraryKind::DeviceLibraryPlus)
            return QStringLiteral("Die beiden rekordbox-Datenbanken stimmen nicht überein.");
    }
    if (const auto message = checkMount(QFileInfo(stage.path()).fileName()); !message.isEmpty())
        return message;
    for (const auto& name : std::as_const(indexes))
        if (update && revisions.value(name) != revision(name))
            return changed;

    // Publish new media first. Keep original indexes inside the stage until
    // all replacements have succeeded. Roll back in reverse order on failure.
    QList<QPair<QString, QString>> moves;
    auto move = [&](const QString& from, const QString& to) {
        for (auto path = QFileInfo(to).absolutePath(); path != root.absolutePath();) {
            if (QFileInfo(path).isSymLink() || QFileInfo(path).absolutePath() == path)
                return false;
            path = QFileInfo(path).absolutePath();
        }
        if (QFileInfo::exists(to) || !QDir().mkpath(QFileInfo(to).path()) || !QDir().rename(from, to))
            return false;
        moves.append({from, to});
        return true;
    };
    auto publish = [&] {
        if (!update)
            return move(stage.filePath("Contents"), root.filePath("Contents"))
                && move(stage.filePath(folder), root.filePath(folder));
        QDirIterator files(stage.path(), QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const auto path = files.next();
            const auto relative = QDir(stage.path()).relativeFilePath(path);
            if (indexes.contains(relative))
                continue;
            if (!relative.startsWith("Contents/") && !relative.startsWith("PIONEER/USBANLZ/"))
                return false;
            if (!move(path, root.filePath(relative)))
                return false;
        }
        for (const auto& name : indexes)
            if (!move(root.filePath(name), stage.filePath("old/" + name))
                || !move(stage.filePath(name), root.filePath(name)))
                return false;
        return true;
    };
    if (!publish()) {
        bool restored = true;
        for (auto i = moves.crbegin(); i != moves.crend(); ++i)
            restored &= QDir().rename(i->second, i->first);
        if (!restored) {
            stage.setAutoRemove(false);
            return QStringLiteral("Wiederherstellung unvollständig. Sicherung aufbewahren: %1").arg(stage.path());
        }
        return QStringLiteral("Export abgebrochen. Bereits vorhandene Dateien bleiben erhalten.");
    }
    return {};
}

} // namespace brockdj::library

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

bool LibraryDatabase::exportEngineUsb(const QString& playlistId, const QString& playlistName,
                                       const QString& trackId, const QString& mountPath)
{
    return exportRbUsbSelection(playlistId, playlistName, trackId, mountPath, true);
}

bool LibraryDatabase::createPlayerUsb(const QString& mountPath, bool engine)
{
    return exportRbUsbSelection({}, {}, {}, mountPath, engine, true);
}

bool LibraryDatabase::exportRbUsbSelection(const QString& playlistId, const QString& playlistName,
                                            const QString& trackId, const QString& mountPath, bool engine, bool createOnly)
{
    if (mountPath.isEmpty() || (!engine && !rbUsbExportAvailable()) || !beginHealthTask(QStringLiteral("rbUsbExport")))
        return false;
    brockdj::library::RekordboxXmlLibrary library;
    const auto error = createOnly ? QString{} : trackId.isEmpty() ? prepareRbPlaylistExport(playlistId, playlistName, library)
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
    watcher->setFuture(QtConcurrent::run([mountPath, engine, createOnly, library = std::move(library)] {
        const QDir root(mountPath);
        const QStorageInfo volume(root.absolutePath());
        const bool update = !createOnly && root.exists(engine ? "Engine Library" : "PIONEER");
        const auto check = [&](const QString& stage) -> QString {
            const QStorageInfo current(root.absolutePath());
            if (current.device() != volume.device())
                return QStringLiteral("Das Ziel-Laufwerk wurde gewechselt.");
            if (!update && (root.exists("Engine Library") || root.exists("PIONEER") || root.exists("Contents")))
                return QStringLiteral("Auf dem Ziel befinden sich bereits Library-Dateien.");
            return validateTarget(root, current, stage);
        };
        const auto message = brockdj::library::stageAndPublishUsb(mountPath, library, engine, update, check);
        if (!message.isEmpty())
            return exportFailure(message);
        return QVariantMap{{"ok", true}, {"engine", engine}, {"created", createOnly},
                           {"mountPath", mountPath}, {"tracks", library.tracks.size()}};
    }));
    return true;
}
