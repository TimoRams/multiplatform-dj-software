#include "library/TrackMetadataEdit.h"

#include <QCoreApplication>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>

#include <cstdlib>
#include <iostream>

using namespace brockdj::library;

namespace {

void require(bool value, const QString& message)
{
    if (!value) {
        std::cerr << "FAIL: " << message.toStdString() << '\n';
        std::exit(1);
    }
}

void exec(QSqlDatabase& db, const QString& statement)
{
    QSqlQuery q(db);
    require(q.exec(statement), statement + QStringLiteral(" -> ") + q.lastError().text());
}

QVariant value(QSqlDatabase& db, const QString& id, const QString& column)
{
    QSqlQuery q(db);
    require(q.exec(QStringLiteral("SELECT %1 FROM Tracks WHERE id = '%2'").arg(column, id)) && q.next(),
            QStringLiteral("read ") + column);
    return q.value(0);
}

int tagCount(QSqlDatabase& db, const QString& tagId)
{
    QSqlQuery q(db);
    require(q.exec(QStringLiteral("SELECT COUNT(*) FROM TrackTags WHERE tag_id = '%1'").arg(tagId)) && q.next(),
            QStringLiteral("count tags"));
    return q.value(0).toInt();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("meta-edit"));
    db.setDatabaseName(QStringLiteral(":memory:"));
    require(db.open(), QStringLiteral("open in-memory database"));
    exec(db, QStringLiteral("CREATE TABLE Tracks (id TEXT PRIMARY KEY, title TEXT, artist TEXT, album TEXT, genre TEXT, "
                            "comment TEXT, rating INTEGER, energy INTEGER, color TEXT, notes TEXT)"));
    exec(db, QStringLiteral("CREATE TABLE TrackTags (track_id TEXT, tag_id TEXT, PRIMARY KEY(track_id, tag_id))"));
    for (const char* id : {"a", "b", "c"})
        exec(db, QStringLiteral("INSERT INTO Tracks VALUES ('%1','T-%1','Art-%1','Alb','House','',0,0,'','keep')")
                     .arg(QLatin1String(id)));

    // Sanitising: whitelist, trimming, limits.
    {
        const QVariantMap clean = sanitizeTrackFields({
            {"title", "  New  "}, {"artist", ""}, {"rating", 9}, {"energy", 4}, {"color", "#ff8800"},
            {"notes", "must not pass"}, {"id", "evil"}, {"file_path", "/x"}});
        require(clean.value("title") == "New", QStringLiteral("title is trimmed"));
        require(clean.contains("artist") && clean.value("artist").toString().isEmpty(),
                QStringLiteral("an empty artist may be set"));
        require(!clean.contains("rating"), QStringLiteral("rating above 5 is dropped"));
        require(clean.value("energy").toInt() == 4, QStringLiteral("energy kept"));
        require(clean.value("color") == "#FF8800", QStringLiteral("color is normalised"));
        require(!clean.contains("notes") && !clean.contains("id") && !clean.contains("file_path"),
                QStringLiteral("unknown or protected columns are ignored"));
        require(!sanitizeTrackFields({{"title", "   "}}).contains("title"),
                QStringLiteral("an empty title is dropped"));
        require(!sanitizeTrackFields({{"color", "red"}}).contains("color"),
                QStringLiteral("a color name that is not #RRGGBB is dropped"));
        require(sanitizeTrackFields({{"comment", QString(5000, QLatin1Char('x'))}}).value("comment").toString().size() == 4000,
                QStringLiteral("comment is limited"));
    }

    // Single edit changes only the named fields of the named track.
    require(updateTrackFields(db, {"a"}, {{"title", "Renamed"}, {"genre", "Techno"}}) == 1,
            QStringLiteral("single edit"));
    require(value(db, "a", "title") == "Renamed" && value(db, "a", "genre") == "Techno",
            QStringLiteral("single edit values"));
    require(value(db, "a", "artist") == "Art-a" && value(db, "b", "title") == "T-b",
            QStringLiteral("untouched fields and tracks stay"));

    // Batch edit with duplicates and an unknown id.
    require(updateTrackFields(db, {"a", "b", "b", "missing", ""}, {{"rating", 5}, {"color", "#00FF00"}}) == 2,
            QStringLiteral("batch counts existing, distinct tracks"));
    require(value(db, "b", "rating").toInt() == 5 && value(db, "b", "color") == "#00FF00",
            QStringLiteral("batch values"));
    require(value(db, "c", "rating").toInt() == 0, QStringLiteral("unselected track unchanged"));
    require(value(db, "a", "notes") == "keep", QStringLiteral("notes untouched"));

    // Nothing valid or nothing selected writes nothing.
    require(updateTrackFields(db, {"a"}, {{"notes", "x"}, {"rating", 7}}) == -1, QStringLiteral("no valid field"));
    require(updateTrackFields(db, {}, {{"rating", 1}}) == -1, QStringLiteral("no track"));
    require(value(db, "a", "rating").toInt() == 5, QStringLiteral("rejected edit leaves data"));

    // A failing statement rolls the whole batch back.
    exec(db, QStringLiteral("CREATE TRIGGER block_c BEFORE UPDATE ON Tracks WHEN NEW.id = 'c' "
                            "BEGIN SELECT RAISE(ABORT, 'blocked'); END"));
    require(updateTrackFields(db, {"a", "c"}, {{"energy", 3}}) == -1, QStringLiteral("failing batch reports error"));
    require(value(db, "a", "energy").toInt() == 0, QStringLiteral("failing batch is rolled back"));

    // Tags.
    require(addTagToTracks(db, {"a", "b", "b", "missing"}, "t1") == 2, QStringLiteral("tag two tracks"));
    require(addTagToTracks(db, {"a", "c"}, "t1") == 2, QStringLiteral("tagging again is idempotent"));
    require(tagCount(db, "t1") == 3, QStringLiteral("no duplicate tag rows"));
    require(addTagToTracks(db, {"a"}, "") == -1, QStringLiteral("empty tag id rejected"));

    std::cout << "track_metadata_edit: all checks passed\n";
    return 0;
}
