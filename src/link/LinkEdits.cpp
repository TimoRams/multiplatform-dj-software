#include "LinkSource.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QUrl>
#include <QSqlError>
#include <QtEndian>
#include <cmath>

namespace djlink {
namespace {
bool run(QSqlQuery& q, const QString& sql, const QVariantList& values)
{
    if (!q.prepare(sql))
        return false;
    for (const auto& value : values)
        q.addBindValue(value);
    return q.exec();
}

// Compare the grid the player actually received, including bar phase. An
// offset is absolute within this share, even after several save requests.
bool shiftGrid(QSqlQuery& q, Export& item, qint16 offset, QByteArray& shifted)
{
    const auto& id = item.libraryId;
    if (item.grid.isEmpty() || std::abs(int(offset)) > 2000
        || !run(q, "SELECT analysis_sample_rate FROM Tracks WHERE id=? AND beatgrid_locked_by_user=0", {id})
        || !q.next())
        return false;
    const double rate = q.value(0).toDouble();
    if (!(rate > 0 && rate <= 768000)
        || !run(q, "SELECT position_sec,beat_in_bar,locked_by_user FROM BeatGridMarkers WHERE track_id=? ORDER BY beat_index LIMIT 65536", {id}))
        return false;
    QList<QPair<double,int>> base, current;
    while (q.next()) {
        if (q.value(2).toBool())
            return false;
        double time = q.value(0).toDouble() - item.gridOffset / 1000.;
        if (std::abs(time) < 1e-10)
            time = 0;
        base.append({time, q.value(1).toInt()});
        current.append({time + offset / 1000., q.value(1).toInt()});
    }
    if (q.lastError().isValid())
        return false;
    Export check;
    check.bpm100 = item.bpm100;
    check.setGrid(base);
    if (check.grid != item.grid || base.size() >= 65536)
        return false;
    check.setGrid(current);
    if (check.grid.isEmpty())
        return false;
    shifted = check.grid;
    if (offset == item.gridOffset)
        return true;
    const double delta = (offset - item.gridOffset) / 1000.;
    const auto samples = qRound(rate * offset / 1000.) - qRound(rate * item.gridOffset / 1000.);
    if (!run(q, "UPDATE BeatGridMarkers SET position_sec=position_sec+?,user_modified=1 WHERE track_id=?", {delta,id})
        || !run(q, "UPDATE TempoNodes SET position_sec=position_sec+? WHERE track_id=?", {delta,id})
        || !run(q, "UPDATE Tracks SET first_beat_sample=first_beat_sample+?,beatgrid_user_modified=1 WHERE id=?", {samples,id}))
        return false;
    item.gridOffset = offset;
    return true;
}

bool editCue(QSqlQuery& q, Export& item, const Message& m)
{
    const bool legacy = m.type == 0x2105;
    const bool save = m.args[2].toUInt() != 0;
    const auto bytes = m.args.value(4).toByteArray();
    if (bytes.size() < (legacy ? 36 : 56) || bytes.size() != m.args.value(3).toUInt())
        return false;
    auto u16 = [&](int pos) { return qFromLittleEndian<quint16>(bytes.constData()+pos); };
    auto u32 = [&](int pos) { return qFromLittleEndian<quint32>(bytes.constData()+pos); };
    const int slot = legacy ? u16(2) : u16(4);
    const int rate = legacy ? 150 : u16(10);
    // A hot loop cannot be represented by a BrockDJ hot cue. Never
    // silently discard its end or turn it into a different kind of marker.
    if (slot > (legacy ? 3 : 8) || (legacy ? (u32(0)&1) != 0 : bytes[6] != 1)
        || (rate != 1000 && rate != 150 && rate != 75))
        return false;
    qint64 ms = qRound64(u32(12) * 1000. / rate);
    if (legacy && m.args.size() >= 7) {
        const auto side = m.args[6].toByteArray();
        if (side.size() != m.args[5].toUInt())
            return false;
        if (side.size() >= 4 && qFromLittleEndian<quint32>(side.constData()))
            ms = qFromLittleEndian<quint32>(side.constData());
    }
    if (ms > 65535000 || ms > qint64(item.seconds)*1000 + 500)
        return false;
    QVariantMap old;
    for (const auto& entry : std::as_const(item.cues)) {
        const auto cue = entry.toMap();
        if (cue["slot"].toInt() == slot && !cue["endMs"].toInt() && (slot || cue["ms"].toInt() == ms)) {
            old = cue;
            break;
        }
    }
    if (!save && !old.isEmpty() && std::abs(old["ms"].toLongLong() - ms) > (legacy ? 7 : 0))
        return false;
    QString label = old.value("label", "").toString();
    QString color = old.value("color", "").toString();
    if (!legacy && bytes.size() >= 0x4a && u32(0x34) != 0) {
        const int length = u16(0x48), at = 0x4a + length;
        if (at > bytes.size() || length % 2)
            return false;
        if (length) {
            label.clear();
            for (int i = 0x4a; i < at && u16(i) && label.size() < 64; i += 2)
                label += QChar(u16(i));
        }
        if (slot && at+8 <= bytes.size() && u32(at) >= 4 && bytes.mid(at+5,3) != QByteArray(3,0))
            color = "#" + QString::fromLatin1(bytes.mid(at+5,3).toHex());
    }
    const auto& id = item.libraryId;
    if (slot) {
        if (!run(q, "SELECT position_sec,label,color FROM CuePoints WHERE track_id=? AND cue_index=?", {id,slot-1}))
            return false;
        if (q.next()) {
            if (old.isEmpty() || qRound64(q.value(0).toDouble()*1000) != old["ms"].toInt()
                || q.value(1).toString() != old["label"].toString() || q.value(2).toString() != old["color"].toString()
                || q.next())
                return false;
            if (save) {
                if (!run(q, "UPDATE CuePoints SET position_sec=?,label=?,color=? WHERE track_id=? AND cue_index=?",
                           {ms/1000.,label,color,id,slot-1}))
                    return false;
            } else if (!run(q, "DELETE FROM CuePoints WHERE track_id=? AND cue_index=?", {id,slot-1}))
                return false;
        } else if (!old.isEmpty()) {
            return false;
        }
        if (save && old.isEmpty() && !run(q, "INSERT INTO CuePoints(track_id,cue_index,position_sec,label,color) VALUES(?,?,?,?,?)",
                         {id,slot-1,ms/1000.,label,color}))
            return false;
    } else {
        const QString key = "performance/local:" + id;
        if (!run(q, "SELECT value FROM Meta WHERE key=?", {key}))
            return false;
        QJsonObject data;
        if (q.next()) {
            const auto doc = QJsonDocument::fromJson(q.value(0).toByteArray());
            if (!doc.isObject())
                return false;
            data = doc.object();
        }
        if (data.contains("memoryCues") && !data["memoryCues"].isArray())
            return false;
        auto list = data["memoryCues"].toArray();
        int i = 0;
        while (i < list.size() && qRound64(list.at(i)["positionSec"].toDouble(-1)*1000) < ms)
            ++i;
        const auto existing = i < list.size() ? list.at(i).toObject() : QJsonObject{};
        const bool found = qRound64(existing["positionSec"].toDouble(-1)*1000) == ms;
        if (found == old.isEmpty() || (found && (existing["label"].toString() != old["label"].toString()
            || existing["color"].toString() != old["color"].toString())))
            return false;
        if (found)
            list.removeAt(i);
        if (save) {
            if (list.size() >= 32)
                return false;
            auto cue = existing;
            cue["positionSec"] = ms/1000.;
            cue["label"] = label;
            cue["color"] = color;
            list.insert(i, cue);
        }
        data["memoryCues"] = list;
        if (!run(q, "INSERT OR REPLACE INTO Meta(key,value) VALUES(?,?)",
                 {key,QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))}))
            return false;
    }
    item.cues.removeOne(old);
    if (save) {
        const auto count = item.cues.size();
        item.addCue(slot, ms/1000., 0, label, color);
        return count < item.cues.size();
    }
    return true;
}
}

bool Export::applyEdit(const QString& database, const Message& m, QByteArray& shifted)
{
    const auto number = [](const QVariant& v) {
        return v.typeId() == QMetaType::UInt || v.typeId() == QMetaType::Int;
    };
    if (database.isEmpty() || !QFileInfo(database).isFile() || libraryId.isEmpty() || !id || m.args.value(1).toUInt() != id
        || (m.type != 0x2605 && m.type != 0x2105 && m.type != 0x2705)
        || m.args.size() < 3 || !number(m.args[0]) || !number(m.args[1]) || !number(m.args[2])
        || (m.type != 0x2605 && (!number(m.args.value(3)) || m.args.value(4).typeId() != QMetaType::QByteArray)))
        return false;
    const auto name = QUuid::createUuid().toString();
    Export next = *this;
    QByteArray updated;
    const bool committed = [&] {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        auto url = QUrl::fromLocalFile(database);
        url.setQuery("mode=rw");
        db.setDatabaseName(url.toString(QUrl::FullyEncoded));
        db.setConnectOptions("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=300");
        if (!db.open())
            return false;
        QSqlQuery q(db);
        if (!q.exec("BEGIN IMMEDIATE"))
            return false;
        bool matches = false;
        if (run(q, "SELECT file_path FROM Locations WHERE track_id=?", {libraryId})) {
            while (q.next() && !matches)
                matches = QFileInfo(q.value(0).toString()).canonicalFilePath() == path;
        }
        const bool ok = matches && (m.type == 0x2605
            ? shiftGrid(q, next, qint16(m.args[2].toUInt()), updated) : editCue(q, next, m));
        q.finish();
        if (ok && db.commit())
            return true;
        db.rollback();
        return false;
    }();
    QSqlDatabase::removeDatabase(name);
    if (committed) {
        *this = std::move(next);
        shifted = updated;
    }
    return committed;
}
}
