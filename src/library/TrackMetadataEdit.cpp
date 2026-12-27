#include "TrackMetadataEdit.h"

#include <QColor>
#include <QDebug>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>

namespace brockdj::library {

namespace {

constexpr int kMaxTextLength = 500;
constexpr int kMaxCommentLength = 4000;

bool isTextField(const QString& key)
{
    return key == QLatin1String("title") || key == QLatin1String("artist")
        || key == QLatin1String("album") || key == QLatin1String("genre")
        || key == QLatin1String("comment");
}

bool isRatingField(const QString& key)
{
    return key == QLatin1String("rating") || key == QLatin1String("energy");
}

QStringList uniqueIds(const QStringList& ids)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& id : ids) {
        if (!id.isEmpty() && !seen.contains(id)) {
            seen.insert(id);
            result.push_back(id);
        }
    }
    return result;
}

} // namespace

QVariantMap sanitizeTrackFields(const QVariantMap& fields)
{
    QVariantMap clean;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const QString& key = it.key();
        if (isTextField(key)) {
            QString text = it.value().toString().trimmed();
            const int limit = key == QLatin1String("comment") ? kMaxCommentLength : kMaxTextLength;
            if (text.size() > limit)
                text.truncate(limit);
            if (key == QLatin1String("title") && text.isEmpty())
                continue;
            clean.insert(key, text);
        } else if (isRatingField(key)) {
            bool ok = false;
            const int value = it.value().toInt(&ok);
            if (ok && value >= 0 && value <= 5)
                clean.insert(key, value);
        } else if (key == QLatin1String("color")) {
            const QString color = it.value().toString().trimmed();
            if (color.isEmpty()) {
                clean.insert(key, QString());
            } else if (color.startsWith(QLatin1Char('#')) && color.size() == 7
                       && QColor::isValidColorName(color)) {
                clean.insert(key, color.toUpper());
            }
        }
    }
    return clean;
}

int updateTrackFields(QSqlDatabase& db, const QStringList& trackIds, const QVariantMap& fields)
{
    const QVariantMap clean = sanitizeTrackFields(fields);
    const QStringList ids = uniqueIds(trackIds);
    if (!db.isOpen() || clean.isEmpty() || ids.isEmpty())
        return -1;

    // Column names come from the fixed whitelist above, never from the caller.
    QStringList assignments;
    for (auto it = clean.cbegin(); it != clean.cend(); ++it)
        assignments << QStringLiteral("%1 = ?").arg(it.key());
    const QString sql = QStringLiteral("UPDATE Tracks SET %1 WHERE id = ?").arg(assignments.join(QStringLiteral(", ")));

    if (!db.transaction())
        return -1;
    QSqlQuery query(db);
    if (!query.prepare(sql)) {
        qWarning() << "[TrackMetadataEdit] prepare:" << query.lastError().text();
        db.rollback();
        return -1;
    }
    int changed = 0;
    for (const QString& id : ids) {
        for (auto it = clean.cbegin(); it != clean.cend(); ++it)
            query.addBindValue(it.value());
        query.addBindValue(id);
        if (!query.exec()) {
            qWarning() << "[TrackMetadataEdit] update:" << query.lastError().text();
            db.rollback();
            return -1;
        }
        if (query.numRowsAffected() > 0)
            ++changed;
    }
    if (!db.commit()) {
        db.rollback();
        return -1;
    }
    return changed;
}

int addTagToTracks(QSqlDatabase& db, const QStringList& trackIds, const QString& tagId)
{
    const QStringList ids = uniqueIds(trackIds);
    if (!db.isOpen() || tagId.isEmpty() || ids.isEmpty())
        return -1;
    if (!db.transaction())
        return -1;
    QSqlQuery query(db);
    if (!query.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO TrackTags (track_id, tag_id) "
            "SELECT id, ? FROM Tracks WHERE id = ?"))) {
        qWarning() << "[TrackMetadataEdit] prepare tag:" << query.lastError().text();
        db.rollback();
        return -1;
    }
    for (const QString& id : ids) {
        query.addBindValue(tagId);
        query.addBindValue(id);
        if (!query.exec()) {
            qWarning() << "[TrackMetadataEdit] tag:" << query.lastError().text();
            db.rollback();
            return -1;
        }
    }
    if (!db.commit()) {
        db.rollback();
        return -1;
    }
    QSqlQuery count(db);
    int total = 0;
    for (const QString& id : ids) {
        count.prepare(QStringLiteral("SELECT 1 FROM TrackTags WHERE track_id = ? AND tag_id = ?"));
        count.addBindValue(id);
        count.addBindValue(tagId);
        if (count.exec() && count.next())
            ++total;
    }
    return total;
}

} // namespace brockdj::library
