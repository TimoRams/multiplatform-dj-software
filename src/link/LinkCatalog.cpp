#include "LinkCatalog.h"
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QSqlRecord>
#include <QUuid>

namespace djlink {
void Export::readGrid(const QString& database)
{
    if (database.isEmpty() || libraryId.isEmpty())
        return;
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=150");
        db.setDatabaseName(database);
        if (db.open()) {
            QSqlQuery query(db);
            query.setForwardOnly(true);
            query.prepare("SELECT position_sec,beat_in_bar FROM BeatGridMarkers WHERE track_id=? AND position_sec >= 0 ORDER BY beat_index LIMIT 65536");
            query.addBindValue(libraryId);
            QList<QPair<double,int>> markers;
            if (query.exec()) {
                while (query.next())
                    markers.append({query.value(0).toDouble(), query.value(1).toInt()});
                if (!query.lastError().isValid())
                    setGrid(markers);
            }
        }
    }
    QSqlDatabase::removeDatabase(connection);
}

quint32 LinkCatalog::Index::add(const QString& name, quint32 track)
{
    const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
    auto& id = orderedIds[key];
    if (!id) {
        groups.append(Group{name.isEmpty() ? QStringLiteral("Unknown") : name, {}});
        id = quint32(groups.size());
    }
    groups[id - 1].tracks.append(track);
    return id;
}

bool LinkCatalog::read(const QString& path)
{
    const auto connection = QUuid::createUuid().toString();
    const bool success = [&] {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1500");
        db.setDatabaseName(path);
        if (!db.open() || !db.transaction())
            return false;
        QSqlQuery q(db);
        q.setForwardOnly(true);
        const auto schema = db.record("Tracks");
        QString fields = "SELECT t.id,l.id,l.file_path,t.title,t.artist,t.duration_sec,t.bpm";
        for (const QString& name : {QStringLiteral("key"), QStringLiteral("album"), QStringLiteral("genre")})
            fields += schema.contains(name) ? ",t." + name : QStringLiteral(",NULL");
        if (!q.exec(fields + " FROM Tracks t JOIN Locations l ON t.id=l.track_id ORDER BY t.title COLLATE NOCASE,l.id"))
            return false;
        ids.clear();
        const QHash<QString,int> formats{{"mp3",1},{"m4a",4},{"flac",5},{"wav",11},{"aif",12},{"aiff",12}};
        while (q.next()) {
            if (QThread::currentThread()->isInterruptionRequested())
                return false;
            const auto key = q.value(0).toString();
            const auto number = q.value(1).toLongLong();
            const QFileInfo f(q.value(2).toString());
            const auto ext = f.suffix().toLower();
            if (ids.contains(key) || number <= 0 || number > 0x7fffffff || !formats.contains(ext)
                || !f.isAbsolute() || f.isSymLink() || !f.isFile() || !f.isReadable()
                || f.size() <= 0 || f.size() > 0xffffffffll)
                continue;
            const auto normalized = f.canonicalFilePath();
            if (normalized.isEmpty())
                continue;
            const auto id = quint32(number);
            auto title = q.value(3).toString();
            if (title.isEmpty())
                title = f.completeBaseName();
            Export song{id, normalized, title.left(160), q.value(4).toString().left(160),
                qBound(0, q.value(5).toInt(), 65535), qRound(qBound(0.,q.value(6).toDouble(),655.)*100),
                formats.value(ext), "BrockDJ-" + QByteArray::number(id) + "." + ext.toLatin1()};
            song.libraryId = key;
            song.musicalKey = q.value(7).toString().left(32);
            song.album = q.value(8).toString().left(160);
            song.genre = q.value(9).toString().left(100);
            song.artist = song.artist.trimmed();
            song.album = song.album.trimmed();
            song.artistId = artists.add(song.artist, id);
            song.albumId = albums.add(song.album, id);
            songs.insert(id, song);
            aliases.insert(song.alias, id);
            sizes.insert(id, f.size());
            ordered.append(id);
            ids.insert(key,id);
        }
        // Older libraries may lack one or more of these optional tables.
        if (q.exec("SELECT track_id,cue_index,position_sec,label,color FROM CuePoints "
                   "WHERE cue_index BETWEEN 0 AND 7 AND position_sec IS NOT NULL ORDER BY track_id,cue_index")) {
            while (q.next()) {
                auto song = songs.find(ids.value(q.value(0).toString()));
                if (song != songs.end())
                    song->addCue(q.value(1).toInt() + 1, q.value(2).toDouble(), 0,
                                 q.value(3).toString(), q.value(4).toString());
            }
        }
        if (q.exec("SELECT track_id,in_sec,out_sec,label,color FROM SavedLoops WHERE out_sec > in_sec ORDER BY track_id,loop_index")) {
            while (q.next()) {
                auto song = songs.find(ids.value(q.value(0).toString()));
                if (song != songs.end())
                    song->addCue(0, q.value(1).toDouble(), q.value(2).toDouble(),
                                 q.value(3).toString(), q.value(4).toString());
            }
        }
        if (q.exec("SELECT substr(key,19),value FROM Meta WHERE key LIKE 'performance/local:%'")) {
            while (q.next()) {
                auto song = songs.find(ids.value(q.value(0).toString()));
                if (song == songs.end())
                    continue;
                const auto data = QJsonDocument::fromJson(q.value(1).toByteArray()).object().toVariantMap();
                song->addPerformance(data.value("memoryCues").toList(), data.value("loops").toList());
            }
        }
        if (songs.isEmpty() || !q.exec("SELECT id,name,parent_id FROM Playlists ORDER BY sort_order,name,id"))
            return false;
        QHash<QString,quint32> listIds;
        QStringList parents;
        while (q.next()) {
            lists.append({q.value(1).toString().left(160),0,{}});
            listIds.insert(q.value(0).toString(),lists.size());
            parents.append(q.value(2).toString());
        }
        for (int i=0; i<lists.size(); ++i) {
            lists[i].parent = listIds.value(parents[i]);
            folders.insert(lists[i].parent);
        }
        if (!q.exec("SELECT playlist_id,track_id FROM PlaylistItems ORDER BY playlist_id,position,track_id"))
            return false;
        while (q.next()) {
            if (QThread::currentThread()->isInterruptionRequested())
                return false;
            const auto list = listIds.value(q.value(0).toString());
            const auto id = ids.value(q.value(1).toString());
            if (id && list)
                lists[list-1].tracks.append(id);
        }
        return db.commit();
    }();
    QSqlDatabase::removeDatabase(connection);
    return success;
}

const Export* LinkCatalog::track(quint32 id) const
{
    const auto it = songs.constFind(id);
    return it == songs.cend() ? nullptr : &it.value();
}

const Export* LinkCatalog::lookup(QByteArrayView args, quint32 procedure) const
{
    if (args.size() < 32)
        return nullptr;
    if (procedure == 4 && args.size() >= 36) {
        const auto n = word(args,32);
        if (n > 256 || args.size() < 36+n)
            return nullptr;
        auto name = args.sliced(36,n).toByteArray();
        name.replace(QByteArray(1,0),QByteArray{});
        if (name.startsWith('/'))
            name.remove(0,1);
        return track(aliases.value(name));
    }
    return track(word(args,0));
}

QFile* LinkCatalog::open(const Export& song)
{
    if (auto* current = files.object(song.id))
        return current;
    QFileInfo info(song.path);
    if (!info.isFile() || info.isSymLink() || info.canonicalFilePath() != song.path)
        return nullptr;
    auto file = std::make_unique<QFile>(song.path);
    if (!file->open(QIODevice::ReadOnly) || file->size() != sizes.value(song.id))
        return nullptr;
    files.insert(song.id,file.release());
    return files.object(song.id);
}

QByteArray LinkCatalog::reply(const Message& m, CatalogMenu& menu) const
{
    auto send = [&](quint16 type, QVariantList args) { return Message{m.id,type,args}.encode(); };
    auto key = [&](int i) { return m.args.value(i).toUInt(); };
    auto row = [](quint32 id, int type, const QString& text, int position = 0) {
        return QVariantList{0,id,2*int(text.size()+1),text,2,QString{},type,0,0,position,0,0};
    };
    const Export empty;
    if (m.type == 0x3000) {
        if (menu.tracks.isEmpty())
            return empty.reply(m,menu.rows,0);
        const quint32 start=key(1), count=key(2);
        if (start > menu.tracks.size() || count > 1024)
            return send(0x4003,{m.type});
        auto out = send(0x4001,{1,start});
        for (quint32 i=start; i<start+count && i<menu.tracks.size(); ++i) {
            const auto* song = track(menu.tracks.at(i));
            auto fields = row(song->id,4,song->title,i+1);
            fields[7]=0x01000000;
            fields[8]=song->id; // Artwork lookup key
            fields[10]=song->format>=5 ? 257 : 256;
            out += send(0x4101,fields);
        }
        return out + send(0x4201,{});
    }
    if (m.type == 0x3100)
        return send(0x4000,{m.type,int(menu.tracks.indexOf(key(1)))});
    if (m.type == 0x2002 || m.type == 0x2102 || m.type == 0x2602) {
        menu = {};
        const auto* song = track(key(1));
        return song ? song->reply(m,menu.rows,sizes.value(song->id)) : send(0x4000,{m.type,0});
    }
    if (m.type == 0x2104 || m.type == 0x2b04 || m.type == 0x2504) {
        if (const auto* song = track(key(1)))
            return song->reply(m, menu.rows, sizes.value(song->id));
    }
    if (m.type < 0x1000 || m.type >= 0x2000)
        return empty.reply(m,menu.rows,0);
    menu = {};
    switch (m.type) {
    case 0x1000:
        menu.rows = {row(2, 0x81, "ARTIST"), row(3, 0x82, "ALBUM"), row(4, 0x83, "TRACK"),
            row(5, 0x84, "PLAYLIST"), row(18, 0x91, "SEARCH")};
        break;
    case 0x1002: // Artists
    case 0x1003: // Albums
    case 0x1102: { // Albums by artist
        const bool byArtist = m.type == 0x1102;
        const auto& index = m.type == 0x1002 ? artists : albums;
        QSet<quint32> selected;
        if (byArtist) {
            const auto* artist = artists.find(key(2));
            if (!artist)
                break;
            for (const auto id : artist->tracks)
                selected.insert(track(id)->albumId);
            if (selected.size() > 1)
                menu.rows.append(row(0xffffffffu, 0xa0, "ALL"));
        }
        for (const auto id : index.orderedIds) {
            if (byArtist && !selected.contains(id))
                continue;
            auto fields = row(id, m.type == 0x1002 ? 7 : 2, index.find(id)->name);
            fields[8] = id;
            menu.rows.append(fields);
        }
        break;
    }
    case 0x1103:
        if (const auto* album = albums.find(key(2)))
            menu.tracks = album->tracks;
        break;
    case 0x1202:
        if (const auto* artist = artists.find(key(2))) {
            for (const auto id : artist->tracks)
                if (key(3) == 0xffffffffu || track(id)->albumId == key(3))
                    menu.tracks.append(id);
        }
        break;
    case 0x1004:
        menu.tracks=ordered;
        break;
    case 0x1200:
        if (m.args.size()<3 || !key(2))
            menu.tracks=ordered;
        else if (track(key(2)))
            menu.tracks.append(key(2));
        break;
    case 0x1105: {
        const auto list = key(2);
        if (key(3)==1) {
            // A BrockDJ playlist may have both children and tracks.
            if (list && list<=lists.size() && !lists.at(list-1).tracks.isEmpty())
                menu.rows.append(row(list,8,lists.at(list-1).name,1));
            for (int i=0; i<lists.size(); ++i)
                if (lists[i].parent==list)
                    menu.rows.append(row(i+1,folders.contains(i+1)?1:8,lists[i].name,menu.rows.size()+1));
        } else if (list && list<=lists.size())
            menu.tracks=lists.at(list-1).tracks;
        break;
    }
    case 0x1300:
    case 0x1500: {
        const auto text=m.args.value(3).toString().trimmed();
        for (auto id : ordered) {
            const auto* song=track(id);
            if (song->title.contains(text,Qt::CaseInsensitive) || song->artist.contains(text,Qt::CaseInsensitive)
                || song->album.contains(text,Qt::CaseInsensitive))
                menu.tracks.append(id);
        }
        break;
    }
    default:
        return send(0x4003,{m.type});
    }
    return send(0x4000,{m.type,int(menu.rows.size()+menu.tracks.size())});
}
}
