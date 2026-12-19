// Player database schema based on the fourfour USB writer (GPL-3.0-or-later).
#include "RekordboxUsbWriterInternal.h"
#include "library/devices/rekordbox/RekordboxSqlCipher.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <memory>

namespace rekordbox::usb {

#ifdef BROCKDJ_HAVE_SQLCIPHER
namespace {

constexpr auto schema = R"SQL(
CREATE TABLE IF NOT EXISTS content(
    content_id INTEGER PRIMARY KEY,
    title VARCHAR,
    titleForSearch VARCHAR,
    subtitle VARCHAR,
    bpmx100 INTEGER,
    length INTEGER,
    trackNo INTEGER,
    discNo INTEGER,
    artist_id_artist INTEGER,
    artist_id_remixer INTEGER,
    artist_id_originalArtist INTEGER,
    artist_id_composer INTEGER,
    artist_id_lyricist INTEGER,
    album_id INTEGER,
    genre_id INTEGER,
    label_id INTEGER,
    key_id INTEGER,
    color_id INTEGER,
    image_id INTEGER,
    djComment VARCHAR,
    rating INTEGER,
    releaseYear INTEGER,
    releaseDate VARCHAR,
    dateCreated VARCHAR,
    dateAdded VARCHAR,
    path VARCHAR,
    fileName VARCHAR,
    fileSize INTEGER,
    fileType INTEGER,
    bitrate INTEGER,
    bitDepth INTEGER,
    samplingRate INTEGER,
    isrc VARCHAR,
    djPlayCount INTEGER,
    isHotCueAutoLoadOn INTEGER,
    isKuvoDeliverStatusOn INTEGER,
    kuvoDeliveryComment VARCHAR,
    masterDbId INTEGER,
    masterContentId INTEGER,
    analysisDataFilePath VARCHAR,
    analysedBits INTEGER,
    contentLink INTEGER,
    hasModified INTEGER,
    cueUpdateCount INTEGER,
    analysisDataUpdateCount INTEGER,
    informationUpdateCount INTEGER
);

CREATE TABLE IF NOT EXISTS artist(
    artist_id INTEGER PRIMARY KEY,
    name VARCHAR,
    nameForSearch VARCHAR
);

CREATE TABLE IF NOT EXISTS album(
    album_id INTEGER PRIMARY KEY,
    name VARCHAR,
    artist_id INTEGER,
    image_id INTEGER,
    isComplation INTEGER,
    nameForSearch VARCHAR
);

CREATE TABLE IF NOT EXISTS genre(
    genre_id INTEGER PRIMARY KEY,
    name VARCHAR
);

CREATE TABLE IF NOT EXISTS label(
    label_id INTEGER PRIMARY KEY,
    name VARCHAR
);

CREATE TABLE IF NOT EXISTS key(
    key_id INTEGER PRIMARY KEY,
    name VARCHAR
);

CREATE TABLE IF NOT EXISTS color(
    color_id INTEGER PRIMARY KEY,
    name VARCHAR
);

CREATE TABLE IF NOT EXISTS image(
    image_id INTEGER PRIMARY KEY,
    path VARCHAR
);

CREATE TABLE IF NOT EXISTS cue(
    cue_id INTEGER PRIMARY KEY,
    content_id INTEGER,
    kind INTEGER,
    colorTableIndex INTEGER,
    cueComment VARCHAR,
    isActiveLoop INTEGER,
    beatLoopNumerator INTEGER,
    beatLoopDenominator INTEGER,
    inUsec INTEGER,
    outUsec INTEGER,
    in150FramePerSec INTEGER,
    out150FramePerSec INTEGER,
    inMpegFrameNumber INTEGER,
    outMpegFrameNumber INTEGER,
    inMpegAbs INTEGER,
    outMpegAbs INTEGER,
    inDecodingStartFramePosition INTEGER,
    outDecodingStartFramePosition INTEGER,
    inFileOffsetInBlock INTEGER,
    OutFileOffsetInBlock INTEGER,
    inNumberOfSampleInBlock INTEGER,
    outNumberOfSampleInBlock INTEGER
);

CREATE TABLE IF NOT EXISTS playlist(
    playlist_id INTEGER PRIMARY KEY,
    sequenceNo INTEGER,
    name VARCHAR,
    image_id INTEGER,
    attribute INTEGER,
    playlist_id_parent INTEGER
);

CREATE TABLE IF NOT EXISTS playlist_content(
    playlist_id INTEGER,
    content_id INTEGER,
    sequenceNo INTEGER
);

CREATE TABLE IF NOT EXISTS history(
    history_id INTEGER PRIMARY KEY,
    sequenceNo INTEGER,
    name VARCHAR,
    attribute INTEGER,
    history_id_parent INTEGER
);

CREATE TABLE IF NOT EXISTS history_content(
    history_id INTEGER,
    content_id INTEGER,
    sequenceNo INTEGER
);

CREATE TABLE IF NOT EXISTS hotCueBankList(
    hotCueBankList_id INTEGER PRIMARY KEY,
    sequenceNo INTEGER,
    name VARCHAR,
    image_id INTEGER,
    attribute INTEGER,
    hotCueBankList_id_parent INTEGER
);

CREATE TABLE IF NOT EXISTS hotCueBankList_cue(
    hotCueBankList_id INTEGER,
    cue_id INTEGER,
    sequenceNo INTEGER
);

CREATE TABLE IF NOT EXISTS myTag(
    myTag_id INTEGER PRIMARY KEY,
    sequenceNo INTEGER,
    name VARCHAR,
    attribute INTEGER,
    myTag_id_parent INTEGER
);

CREATE TABLE IF NOT EXISTS myTag_content(
    myTag_id INTEGER,
    content_id INTEGER
);

CREATE TABLE IF NOT EXISTS menuItem(
    menuItem_id INTEGER PRIMARY KEY,
    kind INTEGER,
    name VARCHAR
);

CREATE TABLE IF NOT EXISTS category(
    category_id INTEGER PRIMARY KEY,
    menuItem_id INTEGER,
    sequenceNo INTEGER,
    isVisible INTEGER
);

CREATE TABLE IF NOT EXISTS sort(
    sort_id INTEGER PRIMARY KEY,
    menuItem_id INTEGER,
    sequenceNo INTEGER,
    isVisible INTEGER,
    isSelectedAsSubColumn INTEGER
);

CREATE TABLE IF NOT EXISTS property(
    deviceName VARCHAR,
    dbVersion VARCHAR,
    numberOfContents INTEGER,
    createdDate VARCHAR,
    backGroundColorType INTEGER,
    myTagMasterDBID INTEGER
);

CREATE TABLE IF NOT EXISTS recommendedLike(
    content_id_1 INTEGER,
    content_id_2 INTEGER,
    rating INTEGER,
    createdDate INTEGER
);

CREATE INDEX IF NOT EXISTS idx_content_id ON content(content_id);
CREATE INDEX IF NOT EXISTS idx_content_album ON content(album_id);
CREATE INDEX IF NOT EXISTS idx_content_artist ON content(artist_id_artist);
CREATE INDEX IF NOT EXISTS idx_playlistContent_playlist ON playlist_content(playlist_id);
)SQL";

class Database {
public:
    Database(const detail::SqlCipherApi& api, const QString& path)
        : m_api(api), m_db(nullptr, api.sqlite3_close)
    {
        sqlite3* db = nullptr;
        const int status = api.sqlite3_open_v2(path.toUtf8().constData(), &db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_PRIVATECACHE, nullptr);
        m_db.reset(db);
        if (status != SQLITE_OK)
            setError();
    }

    void exec(const QByteArray& sql)
    {
        if (m_error.isEmpty() && m_api.sqlite3_exec(m_db.get(), sql.constData(), nullptr, nullptr, nullptr) != SQLITE_OK)
            setError();
    }

    QByteArray quote(const QString& text) const
    {
        const auto utf8 = text.toUtf8();
        return "CAST(X'" + utf8.toHex() + "' AS TEXT)";
    }

    void insert(const char* tableAndColumns, const QList<QByteArray>& values)
    {
        exec(QByteArray("INSERT INTO ") + tableAndColumns + " VALUES (" + values.join(',') + ")");
    }

    QString error() const { return m_error; }

private:
    void setError()
    {
        m_error = QStringLiteral("OneLibrary: %1").arg(m_db
            ? QString::fromUtf8(m_api.sqlite3_errmsg(m_db.get()))
            : QStringLiteral("Die Datenbank konnte nicht geöffnet werden."));
    }

    const detail::SqlCipherApi& m_api;
    std::unique_ptr<sqlite3, decltype(detail::SqlCipherApi::sqlite3_close)> m_db;
    QString m_error;
};

template<typename Integer>
QByteArray number(Integer value)
{
    return QByteArray::number(qint64(value));
}

void insertBrowseOptions(Database& db)
{
    struct MenuItem { int kind; const char* name; };
    constexpr std::array menu{
        MenuItem{1, "GENRE"}, MenuItem{2, "ARTIST"}, MenuItem{3, "ALBUM"}, MenuItem{4, "TRACK"},
        MenuItem{6, "PLAYLIST"}, MenuItem{7, "HISTORY"}, MenuItem{10, "KEY"}, MenuItem{12, "BPM"},
        MenuItem{13, "RATING"}, MenuItem{14, "COLOR"}, MenuItem{16, "TIME"}, MenuItem{17, "BITRATE"},
        MenuItem{19, "FILENAME"}, MenuItem{23, "LABEL"}, MenuItem{28, "REMIXER"}, MenuItem{29, "DJ PLAY COUNT"},
        MenuItem{30, "YEAR"}, MenuItem{31, "HOT CUE BANK LIST"}, MenuItem{33, "MY TAG"},
        MenuItem{34, "COMMENT"}, MenuItem{35, "DATE ADDED"}
    };
    for (size_t index = 0; index < menu.size(); ++index) {
        const auto id = number(index + 1);
        const auto name = QString(QChar(0xfffa)) + QString::fromLatin1(menu[index].name) + QChar(0xfffb);
        db.insert("menuItem", {id, number(menu[index].kind), db.quote(name)});
        db.insert("category", {id, id, id, "1"});
    }
    constexpr std::array sortMenu{4, 2, 3, 8, 9, 1, 7, 14, 17, 21};
    for (size_t index = 0; index < sortMenu.size(); ++index) {
        const auto id = number(index + 1);
        db.insert("sort", {id, number(sortMenu[index]), id, "1", number(index == 0)});
    }
}

void insertNames(Database& db, const Library& library)
{
    for (size_t index = 0; !library.updating && index < keys.size(); ++index)
        db.insert("key", {number(index + 1), db.quote(QString::fromLatin1(keys[index]))});
    for (size_t index = 0; !library.updating && index < colors.size(); ++index)
        db.insert("color", {number(index + 1), db.quote(QString::fromLatin1(colors[index]))});

    for (qsizetype i = library.previousRows[2].size(); i < library.artists.size(); ++i) {
        const auto& text = library.artists[i].text;
        db.insert("artist", {number(i + 1), db.quote(text), db.quote(text.toCaseFolded())});
    }
    for (qsizetype i = library.previousRows[3].size(); i < library.albums.size(); ++i) {
        const auto& album = library.albums[i];
        db.insert("album", {number(i + 1), db.quote(album.text), number(album.artist), "0", "0",
                             db.quote(album.text.toCaseFolded())});
    }
    for (qsizetype i = library.previousRows[1].size(); i < library.genres.size(); ++i)
        db.insert("genre", {number(i + 1), db.quote(library.genres[i].text)});
}

void insertTracks(Database& db, const Library& library)
{
    for (const auto& list : library.playlists)
        db.insert("playlist", {number(list.id), number(list.id), db.quote(list.name), "0", "0", "0"});
    for (const auto& track : library.tracks) {
        const auto& source = *track.source;
        const auto id = number(track.id);
        const auto dateAdded = source.dateAdded > 0
            ? QDateTime::fromSecsSinceEpoch(source.dateAdded).date().toString(Qt::ISODate) : library.date;
        db.insert("content", {
            id, db.quote(source.title), db.quote(source.title.toCaseFolded()), "''",
            number(track.tempo), number(track.durationSeconds()), "0", "0",
            number(track.artist), "0", "0", "0", "0", number(track.album), number(track.genre), "0",
            number(track.musicalKey), number(track.color), "0", db.quote(source.comment),
            number(std::clamp(source.rating, 0, 5)), "NULL", "''", db.quote(library.date), db.quote(dateAdded),
            db.quote(track.audioPath), db.quote(track.fileName), number(track.fileSize), number(track.fileType),
            number(track.bitrate), number(track.bitDepth), number(track.sampleRate), "''",
            number(std::max(source.playCount, 0)), "1", "0", "''", number(masterDbId),
            number(track.masterContentId()), db.quote(track.analysisPath), number(analysedBits),
            number(contentLink), "0", "0", "0", "0"
        });
        for (const auto& cue : track.cues) {
            db.insert("cue", {
                "NULL", id, number(cue.slot), number(cue.colorIndex), db.quote(cue.name), number(cue.loop),
                "0", "0", number(qint64(cue.start) * 1000), number(qint64(cue.end) * 1000),
                "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0"
            });
        }
    }
    for (const auto& list : library.playlists) {
        int position = 0;
        for (auto id : list.trackIds)
            db.insert("playlist_content", {number(list.id), number(id), number(++position)});
    }
}

} // namespace
#endif

QString writeModernIndex(const QString& path, const Library& library)
{
#ifdef BROCKDJ_HAVE_SQLCIPHER
    if (const auto* api = detail::sqlCipherApi()) {
        Database db(*api, path);
        db.exec(detail::cipherKeyPragma);
        db.exec("PRAGMA journal_mode=DELETE; BEGIN IMMEDIATE;");
        if (library.updating) {
            db.exec("DELETE FROM playlist_content; DELETE FROM playlist;");
        } else {
            db.exec(schema);
            insertBrowseOptions(db);
        }
        insertNames(db, library);
        insertTracks(db, library);
        if (library.updating)
            db.exec("UPDATE property SET numberOfContents=(SELECT count(*) FROM content)");
        else
            db.insert("property", {"'BrockDJ'", "'1000'", number(library.tracks.size()), db.quote(library.date), "0", "0"});
        db.exec("COMMIT");
        return db.error();
    }
#else
    Q_UNUSED(path);
    Q_UNUSED(library);
#endif
    return QStringLiteral("SQLCipher ist für den RB USB-Export nicht verfügbar.");
}

} // namespace rekordbox::usb
