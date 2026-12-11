#include "LibraryDatabase.h"
#include "PlaylistFiles.h"
#include "RekordboxUsbImport.h"
#include "RekordboxXml.h"
#include "TrackIdentity.h"

#include <QDebug>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <functional>

using namespace brockdj::library;

namespace {

struct ParsedRekordbox {
    bool ok = false;
    QString error;
    RekordboxXmlLibrary library;
};

constexpr double kGridSampleRate = 44100.0;

} // namespace

// Writes the Rekordbox grid as a locked grid without flagging the track as
// analysed: the batch analyser still produces waveform, key and phrases, and
// its persistence path leaves a locked grid untouched.
static bool importRekordboxGrid(QSqlDatabase& db, const QString& trackId, const RekordboxXmlTrack& track)
{
    const QList<RekordboxBeat> beats = track.beats.isEmpty()
        ? expandRekordboxBeats(track.tempos, track.durationSec) : track.beats;
    if (beats.size() < 2)
        return false;

    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT COALESCE(is_analyzed,0), COALESCE(beatgrid_locked_by_user,0), COALESCE(beatgrid_user_modified,0)"
        " FROM Tracks WHERE id = :id"));
    q.bindValue(QStringLiteral(":id"), trackId);
    if (!q.exec() || !q.next() || q.value(0).toInt() || q.value(1).toInt() || q.value(2).toInt())
        return false;

    bool dynamic = false;
    for (const RekordboxXmlTempo& node : track.tempos)
        dynamic |= std::abs(node.bpm - track.tempos.first().bpm) > 0.01;
    const double bpm = track.bpm > 0.0 ? track.bpm : beats.first().bpm;

    q.prepare(QStringLiteral(
        "UPDATE Tracks SET bpm = :bpm, first_beat_sample = :first, analysis_sample_rate = :rate,"
        " beatgrid_type = :type, beatgrid_locked_by_user = 1, beatgrid_user_modified = 0 WHERE id = :id"));
    q.bindValue(QStringLiteral(":bpm"), bpm);
    q.bindValue(QStringLiteral(":first"), static_cast<qint64>(std::llround(beats.first().positionSec * kGridSampleRate)));
    q.bindValue(QStringLiteral(":rate"), kGridSampleRate);
    q.bindValue(QStringLiteral(":type"), dynamic ? QStringLiteral("dynamic") : QStringLiteral("constant"));
    q.bindValue(QStringLiteral(":id"), trackId);
    if (!q.exec())
        return false;

    for (const char* table : {"BeatGridMarkers", "TempoNodes"}) {
        q.prepare(QStringLiteral("DELETE FROM %1 WHERE track_id = :id").arg(QLatin1String(table)));
        q.bindValue(QStringLiteral(":id"), trackId);
        q.exec();
    }

    q.prepare(QStringLiteral(
        "INSERT INTO BeatGridMarkers(track_id,beat_index,position_sec,is_downbeat,bar_number,beat_in_bar,"
        "confidence,user_modified,locked_by_user) VALUES (:id,:idx,:pos,:down,:bar,:inbar,1.0,0,1)"));
    int bar = 0;
    for (int i = 0; i < beats.size(); ++i) {
        if (beats[i].beatInBar == 1)
            ++bar;
        q.bindValue(QStringLiteral(":id"), trackId);
        q.bindValue(QStringLiteral(":idx"), i);
        q.bindValue(QStringLiteral(":pos"), beats[i].positionSec);
        q.bindValue(QStringLiteral(":down"), beats[i].beatInBar == 1 ? 1 : 0);
        q.bindValue(QStringLiteral(":bar"), bar);
        q.bindValue(QStringLiteral(":inbar"), beats[i].beatInBar);
        q.exec();
    }

    q.prepare(QStringLiteral(
        "INSERT INTO TempoNodes(track_id,node_index,position_sec,bpm,confidence) VALUES (:id,:idx,:pos,:bpm,1.0)"));
    for (int i = 0; i < track.tempos.size(); ++i) {
        q.bindValue(QStringLiteral(":id"), trackId);
        q.bindValue(QStringLiteral(":idx"), i);
        q.bindValue(QStringLiteral(":pos"), track.tempos[i].positionSec);
        q.bindValue(QStringLiteral(":bpm"), track.tempos[i].bpm);
        q.exec();
    }
    return true;
}

bool LibraryDatabase::importRekordboxXml(const QString& fileUrlOrPath)
{
    const QString path = localPathFromUrlOrPath(fileUrlOrPath);
    if (path.isEmpty() || !beginHealthTask(QStringLiteral("rekordbox")))
        return false;

    auto* watcher = new QFutureWatcher<ParsedRekordbox>(this);
    connect(watcher, &QFutureWatcher<ParsedRekordbox>::finished, this, [this, watcher] {
        const ParsedRekordbox parsed = watcher->result();
        watcher->deleteLater();
        if (!parsed.ok || !m_db.isOpen()) {
            finishHealthTask({{QStringLiteral("ok"), false},
                              {QStringLiteral("error"), parsed.error.isEmpty()
                                   ? QStringLiteral("Bibliothek nicht verfügbar") : parsed.error}});
            return;
        }
        finishHealthTask(applyRekordboxLibrary(parsed.library, QStringLiteral("RB XML")));
    });
    watcher->setFuture(QtConcurrent::run([path] {
        ParsedRekordbox parsed;
        parsed.ok = readRekordboxXml(path, parsed.library, &parsed.error);
        return parsed;
    }));
    return true;
}

bool LibraryDatabase::importRbUsb(const QString& mountPath, const QString& destination)
{
    const QString target = localPathFromUrlOrPath(destination);
    if (mountPath.isEmpty() || target.isEmpty() || !beginHealthTask(QStringLiteral("rbUsb")))
        return false;

    auto* watcher = new QFutureWatcher<ParsedRbUsb>(this);
    connect(watcher, &QFutureWatcher<ParsedRbUsb>::finished, this, [this, watcher] {
        const ParsedRbUsb parsed = watcher->result();
        watcher->deleteLater();
        if (!parsed.error.isEmpty()) {
            finishHealthTask({{QStringLiteral("ok"), false}, {QStringLiteral("error"), parsed.error}});
            return;
        }
        QVariantMap result = applyRekordboxLibrary(parsed.library, QStringLiteral("RB USB"));
        if (result.value(QStringLiteral("ok")).toBool()) {
            parsed.audioDirectory->setAutoRemove(false);
            result.insert(QStringLiteral("audioDirectory"), parsed.audioDirectory->path());
            result.insert(QStringLiteral("skipped"), parsed.skipped);
            result.insert(QStringLiteral("withoutAnalysis"), parsed.withoutAnalysis);
            result.insert(QStringLiteral("indexWarning"), parsed.indexWarning);
            result.insert(QStringLiteral("writeRestriction"), parsed.writeRestriction);
        }
        finishHealthTask(result);
    });
    watcher->setFuture(QtConcurrent::run([mountPath, target] { return stageRbUsbImport(mountPath, target); }));
    return true;
}

QVariantMap LibraryDatabase::applyRekordboxLibrary(const RekordboxXmlLibrary& library, const QString& folderName)
{
    int added = 0, updated = 0, cues = 0, loops = 0, grids = 0, playlists = 0, missingFiles = 0;
    QHash<QString, QString> idByKey;    // Rekordbox TrackID / path -> BrockDJ track id

    if (!m_db.transaction())
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_db.lastError().text()}};
    for (const RekordboxXmlTrack& track : library.tracks) {
        if (track.path.isEmpty() || track.path.contains(QStringLiteral("://")))
            continue;
        if (!QFileInfo(track.path).isFile())
            ++missingFiles;

        QString trackId = trackIdForFilePath(track.path);
        if (trackId.isEmpty()) {
            const QString title = track.title.isEmpty() ? QFileInfo(track.path).completeBaseName() : track.title;
            trackId = generateTrackId(track.artist, title, track.durationSec, track.path);
            if (!addTrack(trackId, title, track.artist, track.durationSec, track.path, track.bitrateKbps,
                          track.genre, track.album, track.comment, track.dateAdded))
                continue;
            ++added;
        } else {
            ++updated;
        }
        idByKey.insert(track.key, trackId);
        idByKey.insert(track.path, trackId);

        // Only fill what BrockDJ does not know yet; never override user edits.
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral(
            "UPDATE Tracks SET"
            " rating = CASE WHEN COALESCE(rating,0) = 0 THEN :rating ELSE rating END,"
            " color = CASE WHEN COALESCE(color,'') = '' THEN :color ELSE color END,"
            " play_count = MAX(COALESCE(play_count,0), :plays),"
            " genre = CASE WHEN COALESCE(genre,'') = '' THEN :genre ELSE genre END,"
            " album = CASE WHEN COALESCE(album,'') = '' THEN :album ELSE album END,"
            " comment = CASE WHEN COALESCE(comment,'') = '' THEN :comment ELSE comment END,"
            " key = CASE WHEN COALESCE(key,'') = '' THEN :key ELSE key END,"
            " bpm = CASE WHEN COALESCE(bpm,0) <= 0 THEN :bpm ELSE bpm END"
            " WHERE id = :id"));
        q.bindValue(QStringLiteral(":rating"), track.rating);
        q.bindValue(QStringLiteral(":color"), track.color);
        q.bindValue(QStringLiteral(":plays"), track.playCount);
        q.bindValue(QStringLiteral(":genre"), track.genre);
        q.bindValue(QStringLiteral(":album"), track.album);
        q.bindValue(QStringLiteral(":comment"), track.comment);
        q.bindValue(QStringLiteral(":key"), track.musicalKey);
        q.bindValue(QStringLiteral(":bpm"), track.bpm);
        q.bindValue(QStringLiteral(":id"), trackId);
        if (!q.exec())
            qWarning() << "[LibraryDatabase] Rekordbox meta:" << q.lastError().text();

        QSet<int> usedCues;
        for (const QVariant& cue : cuePointsForTrack(trackId))
            usedCues.insert(cue.toMap().value(QStringLiteral("index")).toInt());
        QSet<int> usedLoops;
        for (const QVariant& loop : savedLoopsForTrack(trackId))
            usedLoops.insert(loop.toMap().value(QStringLiteral("index")).toInt());
        const auto freeSlot = [](QSet<int>& used, int preferred) {
            int slot = preferred >= 0 && !used.contains(preferred) ? preferred : -1;
            for (int i = 0; slot < 0 && i < 8; ++i)
                if (!used.contains(i))
                    slot = i;
            if (slot >= 0)
                used.insert(slot);
            return slot;
        };

        const QString performanceKey = QStringLiteral("performance/local:") + trackId;
        auto performance = QJsonDocument::fromJson(getSetting(performanceKey).toUtf8()).object();
        auto memoryCues = performance.value(QStringLiteral("memoryCues")).toArray().toVariantList();
        const auto initialMemoryCount = memoryCues.size();
        bool mainCueSet = mainCuePointForTrack(trackId) >= 0.0;
        for (const RekordboxXmlMark& mark : track.marks) {
            const QString color = mark.color.isEmpty() ? QStringLiteral("#2ECC71") : mark.color;
            if (mark.loop) {
                const int slot = freeSlot(usedLoops, mark.hotCueIndex);
                if (slot >= 0 && upsertSavedLoop(trackId, slot, mark.startSec, mark.endSec, mark.name, color))
                    ++loops;
            } else if (mark.hotCueIndex >= 0) {
                if (!usedCues.contains(mark.hotCueIndex)) {
                    usedCues.insert(mark.hotCueIndex);
                    if (upsertCuePoint(trackId, mark.hotCueIndex, mark.startSec, mark.name, color))
                        ++cues;
                }
            } else {
                if (!mainCueSet)
                    mainCueSet = upsertMainCuePoint(trackId, mark.startSec);
                if (memoryCues.size() < 32 && std::none_of(memoryCues.cbegin(), memoryCues.cend(),
                        [&](const auto& cue) {
                            return std::abs(cue.toMap().value(QStringLiteral("positionSec")).toDouble()
                                            - mark.startSec) < 0.01;
                        })) {
                    memoryCues.append(QVariantMap{{QStringLiteral("positionSec"), mark.startSec},
                                                  {QStringLiteral("label"), mark.name},
                                                  {QStringLiteral("color"), color}});
                }
            }
        }
        if (memoryCues.size() != initialMemoryCount) {
            std::sort(memoryCues.begin(), memoryCues.end(), [](const QVariant& a, const QVariant& b) {
                return a.toMap().value(QStringLiteral("positionSec")).toDouble()
                    < b.toMap().value(QStringLiteral("positionSec")).toDouble();
            });
            performance.insert(QStringLiteral("memoryCues"), QJsonArray::fromVariantList(memoryCues));
            setSetting(performanceKey, QString::fromUtf8(QJsonDocument(performance).toJson(QJsonDocument::Compact)));
        }
        if (importRekordboxGrid(m_db, trackId, track))
            ++grids;
        emit trackMetaChanged(trackId);
    }

    if (!library.playlists.isEmpty()) {
        const QString root = createPlaylist(folderName, QString());
        std::function<void(const RekordboxXmlNode&, const QString&)> addNode;
        addNode = [&](const RekordboxXmlNode& node, const QString& parentId) {
            const QString id = createPlaylist(node.name.isEmpty() ? QStringLiteral("Playlist") : node.name, parentId);
            if (id.isEmpty())
                return;
            ++playlists;
            for (const RekordboxXmlNode& child : node.children)
                addNode(child, id);
            for (const QString& key : node.trackKeys)
                if (const QString trackId = idByKey.value(key); !trackId.isEmpty())
                    addTrackToPlaylist(id, trackId);
        };
        if (!root.isEmpty())
            for (const RekordboxXmlNode& node : library.playlists)
                addNode(node, root);
    }
    if (!m_db.commit()) {
        const QString error = m_db.lastError().text();
        m_db.rollback();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
    }

    if (missingFiles > 0)
        QMetaObject::invokeMethod(this, [this] { scanMissingFiles(); }, Qt::QueuedConnection);
    emit playlistsChanged();

    return {{QStringLiteral("ok"), true},
            {QStringLiteral("tracks"), library.tracks.size()},
            {QStringLiteral("added"), added},
            {QStringLiteral("updated"), updated},
            {QStringLiteral("cues"), cues},
            {QStringLiteral("loops"), loops},
            {QStringLiteral("grids"), grids},
            {QStringLiteral("folderName"), folderName},
            {QStringLiteral("playlists"), playlists},
            {QStringLiteral("missingFiles"), missingFiles}};
}

QString LibraryDatabase::prepareRbPlaylistExport(const QString& playlistId, const QString& playlistName,
                                                 RekordboxXmlLibrary& library) const
{
    const auto rows = getPlaylistTracks(playlistId);
    if (rows.isEmpty())
        return QStringLiteral("Wähle eine lokale Playlist mit mindestens einem Track.");
    return prepareRbExport(rows, playlistName, library);
}

QString LibraryDatabase::prepareRbTrackExport(const QString& trackId, RekordboxXmlLibrary& library) const
{
    QSqlQuery query(m_db);
    query.prepare(
        "SELECT t.id, t.title, t.artist, t.duration_sec, t.bpm, t.key,"
        "       t.bitrate_kbps, t.is_analyzed, COALESCE(l.file_path,''),"
        "       COALESCE(t.genre,''), COALESCE(t.album,''), COALESCE(t.comment,''),"
        "       COALESCE(t.rating,0), COALESCE(t.energy,0), COALESCE(t.color,''),"
        "       COALESCE(t.notes,''), COALESCE(t.play_count,0),"
        "       COALESCE(t.last_played,0), COALESCE(t.date_added,0), '' AS library_status"
        " FROM Tracks t LEFT JOIN Locations l ON t.id = l.track_id"
        " WHERE t.id = :id ORDER BY l.file_path");
    query.bindValue(QStringLiteral(":id"), trackId);
    if (!query.exec())
        return query.lastError().text();

    QVariantList rows;
    while (query.next())
        rows.append(buildTrackMap(query));
    if (rows.isEmpty())
        return QStringLiteral("Der Titel ist nicht mehr in der lokalen Sammlung.");
    return prepareRbExport(rows, rows.first().toMap().value(QStringLiteral("title")).toString(), library);
}

QString LibraryDatabase::prepareRbExport(const QVariantList& rows, const QString& playlistName,
                                          RekordboxXmlLibrary& library) const
{
    RekordboxXmlNode playlist;
    playlist.name = playlistName.isEmpty() ? QStringLiteral("BrockDJ") : playlistName;
    QHash<QString, QString> audioByTrack;
    for (const auto& row : rows) {
        const auto fields = row.toMap();
        const QString id = fields.value(QStringLiteral("trackId")).toString();
        if (audioByTrack.contains(id))
            continue;
        const QFileInfo audio(fields.value(QStringLiteral("filePath")).toString());
        if (audio.isFile())
            audioByTrack.insert(id, audio.canonicalFilePath());
    }

    QSet<QString> exportedTracks;
    for (const auto& row : rows) {
        const auto fields = row.toMap();
        const QString id = fields.value(QStringLiteral("trackId")).toString();
        if (id.isEmpty())
            return QStringLiteral("Ein Playlist-Eintrag hat keine Track-ID.");
        if (exportedTracks.contains(id))
            continue;
        RekordboxXmlTrack track;
        track.key = QString::number(library.tracks.size() + 1);
        track.path = audioByTrack.value(id);
        track.title = fields.value(QStringLiteral("title")).toString();
        if (track.path.isEmpty())
            return QStringLiteral("Audiodatei fehlt: %1").arg(track.title);
        track.artist = fields.value(QStringLiteral("artist")).toString();
        track.album = fields.value(QStringLiteral("album")).toString();
        track.genre = fields.value(QStringLiteral("genre")).toString();
        track.comment = fields.value(QStringLiteral("comment")).toString();
        track.musicalKey = fields.value(QStringLiteral("key")).toString();
        track.color = fields.value(QStringLiteral("color")).toString();
        track.durationSec = fields.value(QStringLiteral("durationSec")).toInt();
        track.bitrateKbps = fields.value(QStringLiteral("bitrateKbps")).toInt();
        track.rating = fields.value(QStringLiteral("rating")).toInt();
        track.playCount = fields.value(QStringLiteral("playCount")).toInt();
        track.dateAdded = fields.value(QStringLiteral("dateAdded")).toLongLong();
        track.bpm = fields.value(QStringLiteral("bpm")).toDouble();

        AnalysisSnapshot snapshot;
        if (tryGetAnalysisData(id, &snapshot) && snapshot.bpm > 0) {
            const auto& grid = snapshot.beatGrid;
            if (grid.empty() && snapshot.sampleRate > 0 && snapshot.firstBeatSample >= 0) {
                track.tempos.append({snapshot.firstBeatSample / snapshot.sampleRate, snapshot.bpm, 1});
            } else {
                const bool dynamic = snapshot.beatGridInfo.type == TrackData::BeatGridType::DynamicTempo;
                for (std::size_t i = 0; i < grid.size(); ++i) {
                    if (grid[i].positionSec < 0 || !grid[i].isBeat)
                        continue;
                    double bpm = snapshot.bpm;
                    if (dynamic && i + 1 < grid.size()) {
                        const double delta = grid[i + 1].positionSec - grid[i].positionSec;
                        if (delta > 0)
                            bpm = 60.0 / delta;
                    }
                    track.beats.append({grid[i].positionSec, grid[i].beatInBar, bpm});
                    if (dynamic || track.tempos.isEmpty())
                        track.tempos.append({grid[i].positionSec, bpm, grid[i].beatInBar});
                }
            }
        }

        const auto performance = QJsonDocument::fromJson(
            getSetting(QStringLiteral("performance/local:") + id).toUtf8()).object();
        const double mainCue = mainCuePointForTrack(id);
        bool mainCueExported = false;
        for (const auto& cue : performance.value(QStringLiteral("memoryCues")).toArray()) {
            const auto mark = cue.toObject();
            const double position = mark.value(QStringLiteral("positionSec")).toDouble(-1);
            if (position < 0.0)
                continue;
            RekordboxXmlMark exported{mark.value(QStringLiteral("label")).toString(), position, -1.0, -1, false,
                                     mark.value(QStringLiteral("color")).toString()};
            if (!mainCueExported && std::abs(position - mainCue) < 0.01) {
                track.marks.prepend(std::move(exported));
                mainCueExported = true;
            } else {
                track.marks.append(std::move(exported));
            }
        }
        if (mainCue >= 0.0 && !mainCueExported)
            track.marks.prepend(RekordboxXmlMark{{}, mainCue, -1.0, -1, false, {}});
        QSet<int> occupiedPads;
        for (const auto& value : cuePointsForTrack(id)) {
            const auto cue = value.toMap();
            const int slot = cue.value(QStringLiteral("index")).toInt();
            occupiedPads.insert(slot);
            track.marks.append({cue.value(QStringLiteral("label")).toString(),
                                cue.value(QStringLiteral("positionSec")).toDouble(), -1.0, slot, false,
                                cue.value(QStringLiteral("color")).toString()});
        }
        for (const auto& value : savedLoopsForTrack(id)) {
            const auto loop = value.toMap();
            const int slot = loop.value(QStringLiteral("index")).toInt();
            track.marks.append({loop.value(QStringLiteral("label")).toString(),
                                loop.value(QStringLiteral("inSec")).toDouble(),
                                loop.value(QStringLiteral("outSec")).toDouble(),
                                occupiedPads.contains(slot) ? -1 : slot, true,
                                loop.value(QStringLiteral("color")).toString()});
        }
        exportedTracks.insert(id);
        playlist.trackKeys.append(track.key);
        library.tracks.append(std::move(track));
    }
    library.playlists.append(std::move(playlist));
    return {};
}

QString LibraryDatabase::exportRbPlaylistXml(const QString& playlistId, const QString& playlistName,
                                              const QString& fileUrlOrPath)
{
    QString path = localPathFromUrlOrPath(fileUrlOrPath);
    if (path.isEmpty())
        return QStringLiteral("Wähle einen Dateinamen.");
    if (!path.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive))
        path += QStringLiteral(".xml");
    RekordboxXmlLibrary library;
    if (const auto error = prepareRbPlaylistExport(playlistId, playlistName, library); !error.isEmpty())
        return error;
    QString error;
    if (!writeRekordboxXml(path, library, &error))
        return error.isEmpty() ? QStringLiteral("RB-XML konnte nicht gespeichert werden.") : error;
    return {};
}
