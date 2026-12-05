#include "library/devices/rekordbox/LocalRbDatabase.h"
#include "library/MusicalKeyNotation.h"
#include "library/devices/rekordbox/RekordboxSqlCipher.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimeZone>
#include <QUrl>
#include <algorithm>
#include <limits>

namespace rekordbox {

namespace {
qint64 dateAddedEpoch(QString value)
{
    value = value.trimmed();
    if (value.size() == 10) {
        const auto day = QDate::fromString(value, Qt::ISODate);
        return day.isValid() ? day.startOfDay(QTimeZone::utc()).toSecsSinceEpoch() : 0;
    }
    if (value.size() > 10 && value.at(10) == u' ')
        value[10] = u'T';
    if (value.size() > 10 && !value.endsWith(u'Z', Qt::CaseInsensitive)
        && value.indexOf(u'+', 10) < 0 && value.indexOf(u'-', 10) < 0)
        value += u'Z';
    const auto parsed = QDateTime::fromString(value, Qt::ISODateWithMs);
    return parsed.isValid() ? parsed.toSecsSinceEpoch() : 0;
}
}

QString LocalRbDatabase::defaultPath()
{
    return QDir::home().filePath(QStringLiteral("Library/Pioneer/rekordbox/master.db"));
}

void LocalRbDatabase::resolveMedia(const QString& database, Track& track)
{
    const auto root = QFileInfo(database).absoluteDir().filePath(QStringLiteral("share"));
    // The DAT entry also names the EXT/2EX siblings when the DAT itself is missing.
    track.analysisPath = track.relativeAnalysisPath.isEmpty() ? QString{}
        : DeviceSource::resolveContainedPath(root, track.relativeAnalysisPath, false);
    track.artworkPath = track.relativeArtworkPath.isEmpty() ? QString{}
        : DeviceSource::resolveContainedPath(root, track.relativeArtworkPath);
    if (track.audioPath.isEmpty() || !QFileInfo(track.audioPath).isFile()
        || !QFileInfo(track.audioPath).isReadable()) {
        track.audioPath.clear();
        track.audioPathError = QStringLiteral("Audio file is missing or unreadable: ") + track.relativeAudioPath;
    }
}

LocalRbDatabase::Result LocalRbDatabase::readOnly(const QString& path, const QByteArray& passphrase,
                                                  const QString& from, const QString& to) const
{
    return read(path, passphrase, from, to, nullptr);
}

LocalRbDatabase::Result LocalRbDatabase::readPlaylist(const QString& path, const QByteArray& passphrase,
                                                      const Playlist& playlist) const
{
    return read(path, passphrase, {}, {}, &playlist);
}

LocalRbDatabase::Result LocalRbDatabase::read(const QString& path, const QByteArray& passphrase,
                                              const QString& from, const QString& to,
                                              const Playlist* playlist) const
{
    Result result;
    const auto fail = [&result](Status status, const char* message) {
        result.status = status;
        result.error = QString::fromUtf8(message);
        result.index = {};
        result.members.clear();
        return std::move(result);
    };
    const QFileInfo info(path);
    if (info.exists() && !info.isFile())
        return fail(Status::Invalid, "Database path is not a regular file");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return info.exists() || file.error() == QFileDevice::PermissionsError
            ? fail(Status::Inaccessible, "Database is not readable")
            : fail(Status::Missing, "No local database found");
    const auto header = file.read(16);
    if (header.size() != 16 || file.size() < 512)
        return fail(Status::Invalid, "Invalid database file");
    const bool encrypted = header != QByteArray("SQLite format 3\0", 16);
    result.format = encrypted ? QStringLiteral("SQLCipher 4") : QStringLiteral("SQLite");
    file.close();
#ifndef BROCKDJ_HAVE_SQLCIPHER
    return fail(Status::Unsupported, "This build does not provide SQLCipher");
#else
    const auto* api = detail::sqlCipherApi();
    if (!api)
        return fail(Status::Unsupported, "SQLCipher could not be loaded");
    if (encrypted && passphrase.isEmpty())
        return fail(Status::KeyRequired, "Encrypted or unrecognized database; SQLCipher passphrase required");
    sqlite3* raw = nullptr;
    const int openStatus = api->sqlite3_open_v2(QFile::encodeName(info.absoluteFilePath()).constData(),
        &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
    const std::unique_ptr<sqlite3, decltype(api->sqlite3_close)> db(raw, api->sqlite3_close);
    if (openStatus != SQLITE_OK)
        return fail(Status::Inaccessible, "Unable to open the database read-only");
    api->sqlite3_busy_timeout(raw, 350);
    const auto exec = [&](const char* sql) {
        return api->sqlite3_exec(raw, sql, nullptr, nullptr, nullptr);
    };
    if (encrypted) {
        // SQLCipher 4 defaults: 4096-byte pages, SHA-512 HMAC/KDF, 256000 iterations.
        if (passphrase.contains('\0') || exec("PRAGMA cipher_compatibility = 4") != SQLITE_OK)
            return fail(Status::Unsupported, "Unsupported SQLCipher profile");
        char* key = api->sqlite3_mprintf("PRAGMA key = %Q", passphrase.constData());
        if (!key)
            return fail(Status::Inaccessible, "Unable to configure the database connection");
        const int status = exec(key);
        api->sqlite3_free(key);
        if (status != SQLITE_OK)
            return fail(Status::Invalid, "Unable to apply SQLCipher passphrase");
    }
    if (exec("PRAGMA query_only=ON; PRAGMA trusted_schema=OFF; PRAGMA temp_store=MEMORY; BEGIN") != SQLITE_OK)
        return fail(Status::Inaccessible, "Unable to establish a read-only database snapshot");

    using Statement = std::unique_ptr<sqlite3_stmt, decltype(api->sqlite3_finalize)>;
    int sqlStatus = SQLITE_OK;
    const auto prepare = [&](const char* sql) {
        sqlite3_stmt* statement = nullptr;
        sqlStatus = api->sqlite3_prepare_v2(raw, sql, -1, &statement, nullptr);
        return Statement(statement, api->sqlite3_finalize);
    };
    const auto databaseError = [&]() {
        switch (sqlStatus & 0xff) {
        case SQLITE_BUSY: case SQLITE_LOCKED:
            return fail(Status::Busy, "Database is busy; try refreshing");
        case SQLITE_READONLY: case SQLITE_CANTOPEN: case SQLITE_IOERR:
            return fail(Status::Inaccessible, "Database snapshot is inaccessible; check permissions and WAL sidecars");
        case SQLITE_NOTADB: case SQLITE_CORRUPT:
            return fail(Status::Invalid, "Invalid database or incorrect SQLCipher passphrase");
        default:
            return fail(Status::Unsupported, "Unsupported local database schema");
        }
    };
    const auto text = [&](sqlite3_stmt* row, int column) {
        const auto* value = api->sqlite3_column_text(row, column);
        return value ? QString::fromUtf8(reinterpret_cast<const char*>(value),
            api->sqlite3_column_bytes(row, column)) : QString{};
    };
    const auto ready = [&] {
        result.status = Status::Ready;
        result.ok = true;
        return std::move(result);
    };
    if (playlist) {
        if (playlist->folder || playlist->localMembershipId.isEmpty())
            return fail(Status::Unsupported, "Not a browsable local playlist");
        const auto members = prepare(playlist->localHistorySession
            ? "SELECT s.ContentID FROM djmdSongHistory s JOIN djmdHistory p ON p.ID=s.HistoryID "
              "JOIN djmdContent c ON c.ID=s.ContentID AND c.rb_local_deleted=0 "
              "WHERE s.HistoryID=?1 AND s.rb_local_deleted=0 AND p.rb_local_deleted=0 "
              "AND p.Attribute=0 ORDER BY s.TrackNo,s.ID"
            : "SELECT s.ContentID FROM djmdSongPlaylist s JOIN djmdPlaylist p ON p.ID=s.PlaylistID "
              "JOIN djmdContent c ON c.ID=s.ContentID AND c.rb_local_deleted=0 "
              "WHERE s.PlaylistID=?1 AND s.rb_local_deleted=0 AND p.rb_local_deleted=0 "
              "AND p.Attribute=0 ORDER BY s.TrackNo,s.ID");
        if (!members)
            return databaseError();
        const auto id = playlist->localMembershipId.toUtf8();
        sqlStatus = api->sqlite3_bind_text(members.get(), 1, id.constData(), id.size(), SQLITE_TRANSIENT);
        if (sqlStatus != SQLITE_OK)
            return databaseError();
        while ((sqlStatus = api->sqlite3_step(members.get())) == SQLITE_ROW) {
            const auto trackId = text(members.get(), 0).toUInt();
            if (trackId)
                result.members.append(trackId);
        }
        return sqlStatus == SQLITE_DONE ? ready() : databaseError();
    }
    const auto schema = prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='djmdContent'");
    if (!schema || (sqlStatus = api->sqlite3_step(schema.get())) != SQLITE_ROW)
        return databaseError();
    const auto readColumns = [&](const char* sql) {
        QSet<QByteArray> columns;
        const auto statement = prepare(sql);
        if (statement) {
            while ((sqlStatus = api->sqlite3_step(statement.get())) == SQLITE_ROW)
                columns.insert(text(statement.get(), 1).toUtf8().toLower());
        }
        return columns;
    };
    const auto content = readColumns("PRAGMA table_info(djmdContent)");
    if (sqlStatus != SQLITE_DONE)
        return databaseError();
    if (!content.contains("id") || !content.contains("title") || !content.contains("folderpath")
        || !content.contains("rb_local_deleted"))
        return fail(Status::Unsupported, "Unsupported local track schema");
    const auto pathMap = [&](QString value) {
        value.replace(u'\\', u'/');
        if (!from.isEmpty() && !to.isEmpty()) {
            QString prefix = QDir::cleanPath(QString(from).replace(u'\\', u'/'));
            if (!prefix.endsWith(u'/')) prefix += u'/';
            if (value.startsWith(prefix))
                return QDir(to).absoluteFilePath(value.mid(prefix.size()));
        }
        return QDir::isAbsolutePath(value) ? QDir::cleanPath(value) : QString{};
    };
    auto& index = result.index;
    index.kind = DeviceLibraryKind::LocalRb;
    index.mountPath = info.absoluteFilePath();
    index.deviceId = QStringLiteral("local-rb:") + QString::fromLatin1(
        QCryptographicHash::hash(index.mountPath.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto field = [&](const QByteArray& name) -> QByteArray {
        return content.contains(name.toLower()) ? "c." + name : QByteArray("NULL");
    };
    QByteArray joins;
    int lookupError = SQLITE_OK;
    const auto lookup = [&](const char* pragma, const QByteArray& join, const QByteArray& resultColumn,
                            const QByteArray& resultName, bool foreignKeyPresent) -> QByteArray {
        if (!foreignKeyPresent || lookupError != SQLITE_OK)
            return "NULL";
        const auto columns = readColumns(pragma);
        if (sqlStatus != SQLITE_DONE)
            lookupError = sqlStatus;
        if (!columns.contains("id") || !columns.contains(resultColumn))
            return "NULL";
        joins += join;
        return resultName;
    };
    const auto artist = lookup("PRAGMA table_info(djmdArtist)", " LEFT JOIN djmdArtist a ON a.ID=c.ArtistID",
                               "name", "a.Name", content.contains("artistid"));
    const auto albumColumns = readColumns("PRAGMA table_info(djmdAlbum)");
    if (sqlStatus != SQLITE_DONE)
        return databaseError();
    const bool hasAlbum = content.contains("albumid") && albumColumns.contains("id");
    if (hasAlbum)
        joins += " LEFT JOIN djmdAlbum l ON l.ID=c.AlbumID";
    const auto albumArtist = lookup("PRAGMA table_info(djmdArtist)", " LEFT JOIN djmdArtist aa ON aa.ID=l.AlbumArtistID",
                                    "name", "aa.Name", hasAlbum && albumColumns.contains("albumartistid"));
    const auto genre = lookup("PRAGMA table_info(djmdGenre)", " LEFT JOIN djmdGenre g ON g.ID=c.GenreID",
                              "name", "g.Name", content.contains("genreid"));
    const auto key = lookup("PRAGMA table_info(djmdKey)", " LEFT JOIN djmdKey k ON k.ID=c.KeyID",
                            "scalename", "k.ScaleName", content.contains("keyid"));
    const auto color = lookup("PRAGMA table_info(djmdColor)", " LEFT JOIN djmdColor co ON co.ID=c.ColorID",
                              "colorcode", "co.ColorCode", content.contains("colorid"));
    const auto label = lookup("PRAGMA table_info(djmdLabel)", " LEFT JOIN djmdLabel lb ON lb.ID=c.LabelID",
                              "name", "lb.Name", content.contains("labelid"));
    if (lookupError != SQLITE_OK) {
        sqlStatus = lookupError;
        return databaseError();
    }
    const QList<QByteArray> fields{
        "c.ID", "c.Title", artist, hasAlbum && albumColumns.contains("name") ? "l.Name" : "NULL",
        genre, key, field("Commnt"), field("BPM"), field("Length"), field("BitRate"), field("Rating"),
        color, "c.FolderPath", field("AnalysisDataPath"), field("ImagePath"), albumArtist, label,
        field("DateCreated"), field("TrackNo"), field("ReleaseYear"), field("DJPlayCount"), field("SampleRate"),
    };
    QByteArray trackSql("SELECT ");
    for (qsizetype i = 0; i < fields.size(); ++i) {
        if (i)
            trackSql += ',';
        trackSql += fields.at(i);
    }
    trackSql += " FROM djmdContent c" + joins + " WHERE c.rb_local_deleted=0 ORDER BY c.ID";
    const auto tracks = prepare(trackSql.constData());
    if (!tracks) return databaseError();
    while ((sqlStatus = api->sqlite3_step(tracks.get())) == SQLITE_ROW) {
        auto* row = tracks.get();
        const auto externalId = text(row, 0);
        bool valid = false;
        Track track;
        track.id = externalId.toUInt(&valid);
        if (!valid || !track.id || index.trackById.contains(track.id))
            return fail(Status::Unsupported, "Unsupported or duplicate track identifier");
        track.sourceAwareId = index.deviceId + u':' + externalId;
        track.title = text(row, 1);
        track.artist = text(row, 2);
        track.album = text(row, 3);
        track.genre = text(row, 4);
        track.key = text(row, 5);
        if (const auto key = brockdj::library::canonicalCamelotKey(track.key); !key.isEmpty())
            track.key = key;
        track.comment = text(row, 6);
        track.bpm = api->sqlite3_column_double(row, 7) / 100.0;
        track.durationSec = api->sqlite3_column_double(row, 8);
        track.bitrateKbps = api->sqlite3_column_int(row, 9);
        track.rating = std::clamp(api->sqlite3_column_int(row, 10), 0, 5);
        track.color = DeviceIdentityReader::colorHex(DeviceIdentityReader::colorFromType(
            api->sqlite3_column_int(row, 11)));
        track.relativeAudioPath = text(row, 12);
        track.audioPath = pathMap(track.relativeAudioPath);
        track.fileFormat = QFileInfo(track.relativeAudioPath).suffix().toUpper();
        track.relativeAnalysisPath = text(row, 13);
        track.relativeArtworkPath = text(row, 14);
        track.albumArtist = text(row, 15);
        track.label = text(row, 16);
        track.dateAdded = dateAddedEpoch(text(row, 17));
        track.trackNumber = api->sqlite3_column_int(row, 18);
        track.releaseYear = api->sqlite3_column_int(row, 19);
        track.playCount = api->sqlite3_column_int(row, 20);
        track.sampleRate = api->sqlite3_column_int(row, 21);
        index.trackById.insert(track.id, index.tracks.size());
        index.trackBySourceAwareId.insert(track.sourceAwareId, index.tracks.size());
        index.tracks.append(std::move(track));
    }
    if (sqlStatus != SQLITE_DONE) return databaseError();
    const auto playlists = prepare("SELECT ID,ParentID,Seq,Name,Attribute FROM djmdPlaylist "
        "WHERE rb_local_deleted=0 AND Attribute IN (0,1) ORDER BY Seq,ID");
    if (!playlists) return databaseError();
    QHash<QString, qsizetype> playlistById;
    QSet<quint32> playlistIds;
    while ((sqlStatus = api->sqlite3_step(playlists.get())) == SQLITE_ROW) {
        auto* row = playlists.get();
        const auto externalId = text(row, 0);
        const auto id = externalId.toUInt();
        if (!id || playlistIds.contains(id)) return fail(Status::Unsupported, "Unsupported playlist identifier");
        playlistIds.insert(id);
        playlistById.insert(externalId, index.playlists.size());
        index.playlists.append(Playlist{id, text(row, 1).toUInt(),
            static_cast<quint32>(std::max(0, api->sqlite3_column_int(row, 2))),
            api->sqlite3_column_int(row, 4) == 1, text(row, 3), {}, externalId});
    }
    if (sqlStatus != SQLITE_DONE) return databaseError();
    const auto readCounts = [&](const char* sql, const auto& byId, auto& entries) {
        const auto counts = prepare(sql);
        if (!counts)
            return false;
        while ((sqlStatus = api->sqlite3_step(counts.get())) == SQLITE_ROW) {
            const auto entry = byId.constFind(text(counts.get(), 0));
            if (entry != byId.cend() && !entries[*entry].folder)
                entries[*entry].localTrackCount = api->sqlite3_column_int64(counts.get(), 1);
        }
        return sqlStatus == SQLITE_DONE;
    };
    if (!readCounts("SELECT s.PlaylistID,count(*) FROM djmdSongPlaylist s "
                    "JOIN djmdContent c ON c.ID=s.ContentID AND c.rb_local_deleted=0 "
                    "WHERE s.rb_local_deleted=0 GROUP BY s.PlaylistID",
                    playlistById, index.playlists))
        return databaseError();
    const auto historyTables = prepare("SELECT COUNT(*) FROM sqlite_master WHERE type='table' "
                                       "AND name IN ('djmdHistory','djmdSongHistory')");
    if (!historyTables || (sqlStatus = api->sqlite3_step(historyTables.get())) != SQLITE_ROW)
        return databaseError();
    if (api->sqlite3_column_int(historyTables.get(), 0) == 2) {
        constexpr quint64 historyRootId = quint64{1} << 32;
        const auto histories = prepare("SELECT ID,Name,DateCreated FROM djmdHistory "
            "WHERE rb_local_deleted=0 AND Attribute=0 ORDER BY DateCreated DESC,Seq,ID");
        if (!histories) return databaseError();
        QHash<QString, qsizetype> historyById;
        QSet<quint32> historyIds;
        QVector<Playlist> history;
        while ((sqlStatus = api->sqlite3_step(histories.get())) == SQLITE_ROW) {
            const auto externalId = text(histories.get(), 0);
            bool valid = false;
            const auto id = externalId.toUInt(&valid);
            if (!valid || !id || historyIds.contains(id))
                return fail(Status::Unsupported, "Unsupported history identifier");
            historyIds.insert(id);
            auto name = text(histories.get(), 1);
            if (name.isEmpty()) name = text(histories.get(), 2);
            historyById.insert(externalId, history.size());
            history.append(Playlist{historyRootId + id, historyRootId,
                static_cast<quint32>(history.size()), false, std::move(name), {}, externalId, 0, true});
        }
        if (sqlStatus != SQLITE_DONE) return databaseError();
        if (!history.isEmpty()) {
            if (!readCounts("SELECT s.HistoryID,count(*) FROM djmdSongHistory s "
                            "JOIN djmdContent c ON c.ID=s.ContentID AND c.rb_local_deleted=0 "
                            "WHERE s.rb_local_deleted=0 GROUP BY s.HistoryID", historyById, history))
                return databaseError();
            index.playlists.append(Playlist{historyRootId, 0, std::numeric_limits<quint32>::max(),
                true, QCoreApplication::translate("LocalRbDatabase", "History"), {}});
            index.playlists.append(std::move(history));
        }
    }
    return ready();
#endif
}

} // namespace rekordbox
