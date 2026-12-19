#include "EngineLibrary.h"
#include "ContainedMediaPath.h"

#include <QMap>
#include <QScopeGuard>
#include <utility>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace brockdj::engineusb {

// Only read the playlist and metadata tables. Never run schema updates or
// decode untrusted performance blobs while discovering removable media.
rekordbox::DeviceSource::Result read(const QString& root, const QString& deviceId)
{
    rekordbox::DeviceSource::Result result;
    auto& index = result.index;
    index.kind = rekordbox::DeviceLibraryKind::EngineDj;
    index.mountPath = root;
    index.deviceId = deviceId;
    index.metadataWriteRestriction = QStringLiteral("Engine DJ · read only");
    const auto path = library::resolveContainedMediaPath(root, databasePath);
    if (path.isEmpty()) {
        result.error = QStringLiteral("Engine DJ database unavailable");
        return result;
    }

    const auto connection = QUuid::createUuid().toString();
    const auto cleanup = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    db.setDatabaseName(path);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=500"));
    if (!db.open() || !db.transaction()) {
        result.error = db.lastError().text();
        return result;
    }
    QSqlQuery query(db);
    query.setForwardOnly(true);
    const auto failed = [&] {
        result.error = QStringLiteral("Engine DJ: ") + query.lastError().text();
        return result;
    };
    if (!query.exec(QStringLiteral("SELECT id,path,title,artist,album,genre,comment,length,"
                                   "coalesce(nullif(bpmAnalyzed,0),bpm),bitrate,rating "
                                   "FROM Track WHERE id > 0 AND path <> '' ORDER BY id")))
        return failed();
    while (query.next()) {
        rekordbox::Track t;
        t.id = query.value(0).toUInt();
        if (!t.id || index.trackById.contains(t.id))
            continue;
        t.sourceAwareId = QStringLiteral("engine:%1:%2").arg(deviceId).arg(t.id);
        auto relative = query.value(1).toString().replace(u'\\', u'/');
        t.relativeAudioPath = QDir::cleanPath(QStringLiteral("Engine Library/") + relative);
        t.audioPath = library::resolveContainedMediaPath(root, t.relativeAudioPath);
        if (t.audioPath.isEmpty())
            t.audioPathError = QStringLiteral("Engine DJ audio file unavailable");
        t.title = query.value(2).toString();
        if (t.title.isEmpty())
            t.title = QFileInfo(relative).completeBaseName();
        t.artist = query.value(3).toString();
        t.album = query.value(4).toString();
        t.genre = query.value(5).toString();
        t.comment = query.value(6).toString();
        t.durationSec = query.value(7).toDouble();
        t.bpm = query.value(8).toDouble();
        t.bitrateKbps = query.value(9).toInt();
        t.rating = qBound(0, query.value(10).toInt() / 20, 5);
        index.trackById.insert(t.id, index.tracks.size());
        index.trackBySourceAwareId.insert(t.sourceAwareId, index.tracks.size());
        index.tracks.append(std::move(t));
    }
    if (query.lastError().isValid() || !query.exec(QStringLiteral(
            "SELECT id,title,parentListId,nextListId,coalesce(isPersisted,1) "
            "FROM Playlist WHERE id>0 ORDER BY id")))
        return failed();

    // Both playlist order and membership order are linked lists. Follow each
    // link once. Keep disconnected or cyclic rows accessible in stable ID order.
    struct Chain {
        QMap<quint64, quint64> links;

        QList<quint64> ordered() {
            QSet<quint64> successors;
            for (auto next : std::as_const(links))
                successors.insert(next);
            QList<quint64> ids;
            const auto follow = [&](quint64 id) {
                while (links.contains(id)) {
                    ids.append(id);
                    id = links.take(id);
                }
            };
            for (auto id : links.keys())
                if (!successors.contains(id))
                    follow(id);
            while (!links.isEmpty())
                follow(links.firstKey());
            return ids;
        }
    };
    QHash<quint64, Chain> siblings;
    QHash<quint64, qsizetype> rows;
    while (query.next()) {
        rekordbox::Playlist list;
        list.id = query.value(0).toULongLong();
        list.name = query.value(1).toString();
        list.parentId = query.value(2).toULongLong();
        siblings[list.parentId].links.insert(list.id, query.value(3).toULongLong());
        if (!query.value(4).toBool())
            continue;
        rows.insert(list.id, index.playlists.size());
        index.playlists.append(std::move(list));
    }
    for (auto& chain : siblings) {
        quint32 order = 1;
        for (auto id : chain.ordered())
            if (rows.contains(id))
                index.playlists[rows.value(id)].sortOrder = order++;
    }
    // A parent includes inherited copies of its children's entries. Only
    // expose direct members from the database actually on this drive.
    if (query.lastError().isValid() || !query.exec(QStringLiteral(
            "SELECT listId,id,trackId,nextEntityId,coalesce(membershipReference,0),"
            "databaseUuid=(SELECT uuid FROM Information LIMIT 1) "
            "FROM PlaylistEntity ORDER BY listId,id")))
        return failed();

    Chain members;
    QHash<quint64, quint32> tracks;
    quint64 listId = 0;
    const auto flush = [&] {
        const auto ids = members.ordered();
        if (rows.contains(listId)) {
            auto& target = index.playlists[rows.value(listId)].trackIds;
            for (auto id : ids)
                if (tracks.contains(id))
                    target.append(tracks.value(id));
        }
        tracks.clear();
    };
    while (query.next()) {
        const auto current = query.value(0).toULongLong();
        if (current != listId)
            flush();
        listId = current;
        const auto id = query.value(1).toULongLong();
        const auto track = query.value(2).toUInt();
        members.links.insert(id, query.value(3).toULongLong());
        if (!query.value(4).toLongLong() && query.value(5).toBool() && index.trackById.contains(track))
            tracks.insert(id, track);
    }
    flush();
    if (query.lastError().isValid())
        return failed();
    for (auto& list : index.playlists) {
        QSet<quint64> seen{list.id};
        auto parent = list.parentId;
        while (parent && rows.contains(parent) && !seen.contains(parent) && seen.size() < 32) {
            seen.insert(parent);
            parent = index.playlists.at(rows.value(parent)).parentId;
        }
        if (parent)
            list.parentId = 0;
        if (list.parentId)
            index.playlists[rows.value(list.parentId)].folder = true;
    }
    // BrockDJ folders cannot themselves be played. Preserve direct tracks
    // from a mixed Engine parent in a first child with the parent's name.
    const auto count = index.playlists.size();
    for (qsizetype i = 0; i < count; ++i) {
        auto& parent = index.playlists[i];
        if (parent.folder && !parent.trackIds.isEmpty()) {
            rekordbox::Playlist direct;
            direct.id = parent.id | (quint64(1) << 63);
            direct.parentId = parent.id;
            direct.name = parent.name;
            direct.trackIds = std::move(parent.trackIds);
            index.playlists.append(std::move(direct));
        }
    }
    result.ok = true;
    return result;
}

}
