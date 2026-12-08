#include "library/devices/rekordbox/RekordboxDeviceSource.h"
#include "library/devices/ContainedMediaPath.h"
#include "library/devices/rekordbox/RekordboxSqlCipher.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QStringDecoder>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QUrl>

#include <taglib/aifffile.h>
#include <taglib/flacfile.h>
#include <taglib/mp4file.h>
#include <taglib/mp4properties.h>
#include <taglib/mpegfile.h>
#include <taglib/mpegproperties.h>
#include <taglib/opusfile.h>
#include <taglib/tag.h>
#include <taglib/vorbisfile.h>
#include <taglib/wavfile.h>

#include <cmath>
#include <limits>
#include <memory>
#include <optional>

#ifdef Q_OS_MACOS
#include <sys/mount.h>
#endif

#ifdef BROCKDJ_HAVE_SQLCIPHER
#include <sqlite3.h>
#ifdef BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY
#include <dlfcn.h>
#endif
#endif

namespace rekordbox {
namespace {

#ifdef BROCKDJ_HAVE_SQLCIPHER

using detail::SqlCipherApi;
using detail::sqlCipherApi;

// The device database of the modern export format (the one the exporting
// software calls OneLibrary; older releases and parts of this codebase still
// say Device Library Plus).
const QString& identityDatabaseRelativePath()
{
    static const QString path = QStringLiteral("PIONEER/rekordbox/exportLibrary.db");
    return path;
}

// The device database is encrypted with SQLCipher using a fixed key that is
// neither licence- nor machine-dependent — every device written by the
// exporting software uses the same one. It is public knowledge and is only
// needed to read the exported library and device identity.
// Applied as a pragma rather than through sqlite3_key(), because the latter is
// only declared when SQLCipher is built with the codec macro exposed.
const char* const kCipherKeyPragma =
    "PRAGMA key = 'r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls';";

// Guard against a device whose database claims to be something else. The
// identity is only trusted when the table exists with exactly the two columns
// we read, so an unrelated file that happens to sit at this path is ignored
// rather than misinterpreted.
constexpr const char* kIdentityQuery =
    "SELECT deviceName, backGroundColorType FROM property LIMIT 1";

// A file: URI that opens the database strictly for reading. `mode=ro` refuses
// any write, and `immutable` additionally promises SQLite the file will not
// change underneath it, which suppresses the -wal and -shm sidecar files it
// would otherwise want to create next to the database on the device.
QString readOnlyUri(const QString& path)
{
    const QByteArray escaped = QUrl::toPercentEncoding(path, QByteArrayLiteral("/"));
    return QStringLiteral("file:") + QString::fromLatin1(escaped)
         + QStringLiteral("?mode=ro&immutable=1");
}

bool applyKey(const SqlCipherApi& api, sqlite3* db)
{
    if (api.sqlite3_exec(db, kCipherKeyPragma, nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;
    // Belt and braces: even a mode=ro handle is told explicitly that no
    // statement may modify the database.
    return api.sqlite3_exec(db, "PRAGMA query_only = 1; PRAGMA temp_store = MEMORY;",
                        nullptr, nullptr, nullptr) == SQLITE_OK;
}

PdbReader::Result readModernIndex(const QString& path)
{
    PdbReader::Result result;
    // Immutable SQLite deliberately ignores recovery files. Never show a
    // potentially stale/inconsistent snapshot from an unfinished export.
    for (const auto& suffix : {QStringLiteral("-wal"), QStringLiteral("-journal")}) {
        if (QFileInfo(path + suffix).size() > 0) {
            result.error = QStringLiteral(
                "OneLibrary has pending database recovery data; finish exporting and safely eject first");
            return result;
        }
    }
    const SqlCipherApi* const loadedApi = sqlCipherApi();
    if (!loadedApi) {
        result.error = QStringLiteral("OneLibrary browsing requires the SQLCipher library");
        return result;
    }
    const SqlCipherApi& api = *loadedApi;
    sqlite3* rawDb = nullptr;
    const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX;
    const int opened = api.sqlite3_open_v2(readOnlyUri(path).toUtf8().constData(),
                                     &rawDb, flags, nullptr);
    const std::unique_ptr<sqlite3, decltype(&::sqlite3_close)> db(rawDb, api.sqlite3_close);
    if (opened != SQLITE_OK || !applyKey(api, db.get())) {
        result.error = QStringLiteral("Cannot open OneLibrary exportLibrary.db read-only");
        return result;
    }

    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&::sqlite3_finalize)>;
    // Normal exports keep cues in ANLZ and leave this table empty. If another
    // exporter populated it, an ANLZ-only update would leave two conflicting
    // cue sources. Do not write in that case, and never alter this database.
    sqlite3_stmt* cueRows = nullptr;
    const int cueStatus = api.sqlite3_prepare_v2(db.get(), "SELECT COUNT(*) FROM cue", -1, &cueRows, nullptr);
    Statement cueStatement(cueRows, api.sqlite3_finalize);
    if (cueStatus != SQLITE_OK || !cueStatement || api.sqlite3_step(cueStatement.get()) != SQLITE_ROW)
        result.metadataWriteRestriction = QStringLiteral("USB metadata editing requires a supported OneLibrary cue schema");
    else if (api.sqlite3_column_int64(cueStatement.get(), 0) != 0)
        result.metadataWriteRestriction = QStringLiteral("This USB stores cues in its library database; metadata editing is read-only to preserve consistency");

    auto prepare = [&](const char* sql) {
        sqlite3_stmt* statement = nullptr;
        if (api.sqlite3_prepare_v2(db.get(), sql, -1, &statement, nullptr) != SQLITE_OK) {
            result.error = QStringLiteral("Unsupported or unreadable OneLibrary schema: %1")
                               .arg(QString::fromUtf8(api.sqlite3_errmsg(db.get())));
        }
        return Statement(statement, api.sqlite3_finalize);
    };
    auto text = [&api](sqlite3_stmt* row, int column) {
        const auto* value = api.sqlite3_column_text(row, column);
        return value ? QString::fromUtf8(reinterpret_cast<const char*>(value),
                                         api.sqlite3_column_bytes(row, column)) : QString{};
    };
    auto id = [&](sqlite3_stmt* row, int column, quint32& value, bool allowZero = false) {
        const sqlite3_int64 number = api.sqlite3_column_int64(row, column);
        if ((api.sqlite3_column_type(row, column) != SQLITE_INTEGER
             && !(allowZero && api.sqlite3_column_type(row, column) == SQLITE_NULL))
            || number < (allowZero ? 0 : 1)
            || number > std::numeric_limits<quint32>::max()) {
            result.error = QStringLiteral("Invalid OneLibrary identifier or sequence number");
            return false;
        }
        value = static_cast<quint32>(number);
        return true;
    };
    auto completed = [&](int status) {
        if (status == SQLITE_DONE)
            return true;
        result.error = QStringLiteral("Error reading OneLibrary: %1")
                           .arg(QString::fromUtf8(api.sqlite3_errmsg(db.get())));
        return false;
    };

    // Map the documented OneLibrary schema explicitly, never master.db or a
    // guessed set of similarly named columns. Additional columns are harmless.
    auto sizeColumn = prepare("SELECT 1 FROM pragma_table_info('content') WHERE lower(name)='filesize'");
    if (!sizeColumn)
        return result;
    const bool hasFileSize = api.sqlite3_step(sizeColumn.get()) == SQLITE_ROW;
    const QByteArray trackQuery = QByteArray(
        "SELECT c.content_id,c.title,a.name,b.name,g.name,k.name,c.djComment,"
        "c.bpmx100,c.length,c.bitrate,c.rating,col.name,c.path,"
        "c.analysisDataFilePath,i.path,") + (hasFileSize ? "c.fileSize " : "0 ") +
        "FROM content c "
        "LEFT JOIN artist a ON a.artist_id=c.artist_id_artist "
        "LEFT JOIN album b ON b.album_id=c.album_id "
        "LEFT JOIN genre g ON g.genre_id=c.genre_id "
        "LEFT JOIN \"key\" k ON k.key_id=c.key_id "
        "LEFT JOIN color col ON col.color_id=c.color_id "
        "LEFT JOIN image i ON i.image_id=c.image_id ORDER BY c.content_id";
    auto tracks = prepare(trackQuery.constData());
    auto playlists = prepare(
        "SELECT playlist_id,playlist_id_parent,sequenceNo,attribute,name "
        "FROM playlist ORDER BY sequenceNo,playlist_id");
    auto entries = prepare(
        "SELECT playlist_id,content_id,sequenceNo FROM playlist_content "
        "ORDER BY playlist_id,sequenceNo,content_id");
    if (!tracks || !playlists || !entries)
        return result;

    constexpr qsizetype maxRows = 1'000'000;
    QSet<quint32> trackIds;
    int status = SQLITE_OK;
    while ((status = api.sqlite3_step(tracks.get())) == SQLITE_ROW) {
        Track track;
        if (!id(tracks.get(), 0, track.id))
            return result;
        if (trackIds.contains(track.id) || result.tracks.size() >= maxRows) {
            result.error = QStringLiteral("Duplicate tracks or excessive OneLibrary index size");
            return result;
        }
        trackIds.insert(track.id);
        track.title = text(tracks.get(), 1);
        track.artist = text(tracks.get(), 2);
        track.album = text(tracks.get(), 3);
        track.genre = text(tracks.get(), 4);
        track.key = text(tracks.get(), 5);
        track.comment = text(tracks.get(), 6);
        track.bpm = api.sqlite3_column_double(tracks.get(), 7) / 100.0;
        track.durationSec = api.sqlite3_column_double(tracks.get(), 8) / 1000.0;
        track.bitrateKbps = api.sqlite3_column_int(tracks.get(), 9);
        track.rating = api.sqlite3_column_int(tracks.get(), 10);
        track.color = text(tracks.get(), 11);
        track.relativeAudioPath = text(tracks.get(), 12);
        track.relativeAnalysisPath = text(tracks.get(), 13);
        track.relativeArtworkPath = text(tracks.get(), 14);
        track.exportedAudioSize = api.sqlite3_column_int64(tracks.get(), 15);
        result.tracks.append(std::move(track));
    }
    if (!completed(status))
        return result;

    QHash<quint32, qsizetype> playlistById;
    while ((status = api.sqlite3_step(playlists.get())) == SQLITE_ROW) {
        Playlist playlist;
        quint32 playlistId = 0, parentId = 0, attribute = 0;
        if (!id(playlists.get(), 0, playlistId)
            || !id(playlists.get(), 1, parentId, true)
            || !id(playlists.get(), 2, playlist.sortOrder, true)
            || !id(playlists.get(), 3, attribute, true))
            return result;
        playlist.id = playlistId;
        playlist.parentId = parentId;
        // Smart playlists have their exported membership materialized too.
        if (attribute != 0 && attribute != 1 && attribute != 4) {
            result.error = QStringLiteral("Unsupported OneLibrary playlist attribute %1")
                               .arg(attribute);
            return result;
        }
        if (playlistById.contains(playlist.id) || result.playlists.size() >= maxRows) {
            result.error = QStringLiteral("Duplicate playlists or excessive OneLibrary index size");
            return result;
        }
        playlist.folder = attribute == 1;
        playlist.name = text(playlists.get(), 4);
        playlistById.insert(playlist.id, result.playlists.size());
        result.playlists.append(std::move(playlist));
    }
    if (!completed(status))
        return result;
    qsizetype entryCount = 0;
    while ((status = api.sqlite3_step(entries.get())) == SQLITE_ROW) {
        quint32 playlistId = 0, trackId = 0, sequence = 0;
        if (!id(entries.get(), 0, playlistId) || !id(entries.get(), 1, trackId)
            || !id(entries.get(), 2, sequence, true))
            return result;
        if (!playlistById.contains(playlistId) || !trackIds.contains(trackId)
            || result.playlists[playlistById.value(playlistId)].folder
            || ++entryCount > maxRows) {
            result.error = QStringLiteral("Invalid OneLibrary playlist membership");
            return result;
        }
        result.playlists[playlistById.value(playlistId)].trackIds.append(trackId);
    }
    if (!completed(status))
        return result;

    QHash<quint32, QVector<qsizetype>> children;
    for (qsizetype n = 0; n < result.playlists.size(); ++n) {
        const auto& playlist = result.playlists[n];
        if (playlist.parentId
            && (!playlistById.contains(playlist.parentId)
                || !result.playlists[playlistById.value(playlist.parentId)].folder)) {
            result.error = QStringLiteral("Invalid OneLibrary playlist parent");
            return result;
        }
        children[playlist.parentId].append(n);
    }
    QVector<Playlist> ordered;
    QVector<qsizetype> pending;
    auto pushChildren = [&](quint32 parent) {
        const auto siblings = children.value(parent);
        for (auto it = siblings.crbegin(); it != siblings.crend(); ++it)
            pending.append(*it);
    };
    pushChildren(0);
    while (!pending.isEmpty()) {
        const auto n = pending.takeLast();
        ordered.append(result.playlists[n]);
        pushChildren(result.playlists[n].id);
    }
    if (ordered.size() != result.playlists.size()) {
        result.error = QStringLiteral("Cyclic OneLibrary playlist hierarchy");
        return result;
    }
    result.playlists = std::move(ordered);
    result.ok = true;
    return result;
}

#endif // BROCKDJ_HAVE_SQLCIPHER

} // namespace

QString DeviceSource::resolveContainedPath(const QString& mountPath,
                                           const QString& devicePath,
                                           bool requireFile)
{
    return brockdj::library::resolveContainedMediaPath(mountPath, devicePath, requireFile);
}

namespace {

QString mediaNameKey(const QString& name)
{
    return name.normalized(QString::NormalizationForm_C).toCaseFolded().simplified();
}

QString resolveMediaComponents(const QString& mountPath, const QString& path,
                               bool directoryOnly = false)
{
    const auto parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString current = QFileInfo(mountPath).canonicalFilePath();
    if (current.isEmpty())
        return {};
    const auto root = current.endsWith(QLatin1Char('/')) ? current : current + QLatin1Char('/');
    for (const auto& part : parts) {
        if (part == QLatin1String("."))
            continue;
        const QDir directory(current);
        QString name = part;
        if (!directory.exists(name)) {
            const auto key = mediaNameKey(part);
            name.clear();
            for (const auto& entry : directory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)) {
                if (mediaNameKey(entry) != key)
                    continue;
                if (!name.isEmpty())
                    return {}; // Ambiguous match on a case-sensitive filesystem.
                name = entry;
            }
        }
        if (name.isEmpty())
            return {};
        current = QFileInfo(directory.filePath(name)).canonicalFilePath();
        if (!current.startsWith(root))
            return {};
    }
    const QFileInfo file(current);
    return !parts.isEmpty() && (directoryOnly ? file.isDir() : file.isFile())
        && file.isReadable() ? current : QString{};
}

QStringList mediaPathVariants(const QString& storedPath, const QString& mountPath)
{
    QStringList paths;
    const auto add = [&paths](QString path) {
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (!path.isEmpty() && !paths.contains(path))
            paths.append(std::move(path));
    };
    add(storedPath);
    const auto trimmed = storedPath.trimmed();
    add(trimmed);
    if (trimmed.startsWith(QLatin1String("file:"), Qt::CaseInsensitive))
        add(QUrl(trimmed).toLocalFile());
    if (trimmed.contains(QLatin1Char('%')))
        add(QUrl::fromPercentEncoding(trimmed.toUtf8()));
    if (QString::fromLatin1(trimmed.toLatin1()) == trimmed) {
        QStringDecoder utf8(QStringDecoder::Utf8);
        const QString decoded = utf8(trimmed.toLatin1());
        if (!utf8.hasError())
            add(decoded);
    }
    const auto mountPrefix = mountPath.endsWith(QLatin1Char('/')) ? mountPath : mountPath + QLatin1Char('/');
    const auto originalPaths = paths;
    for (const auto& path : originalPaths) {
        if (path.startsWith(mountPrefix, Qt::CaseInsensitive))
            add(path.mid(mountPrefix.size()));
        // Absolute export paths may still include the desktop's drive or volume prefix.
        const auto contents = path.indexOf(QLatin1String("/Contents/"), 0, Qt::CaseInsensitive);
        if (contents > 0)
            add(path.mid(contents));
    }
    return paths;
}

bool validMediaPath(const QString& path)
{
    const auto parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    return !parts.isEmpty() && !path.contains(QChar(u'\0'))
        && !parts.contains(QLatin1String(".."));
}

// Build a filename lookup only when a track cannot be resolved by its export path.
// Several tracks on one USB index share this single walk.
class AudioFilenameLookup
{
public:
    explicit AudioFilenameLookup(const QString& mountPath) : m_mountPath(mountPath) {}

    QString find(const QStringList& paths, bool& ambiguous)
    {
        QSet<QString> keys;
        for (const auto& path : paths) {
            const auto name = path.section(QLatin1Char('/'), -1);
            if (!QFileInfo(name).suffix().isEmpty())
                keys.insert(mediaNameKey(name));
        }
        if (keys.isEmpty() || m_mountPath.isEmpty())
            return {};
        if (!m_scanned) {
            m_scanned = true;
            QDirIterator files(m_mountPath, QDir::Files | QDir::Readable | QDir::NoSymLinks,
                               QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const auto path = files.next();
                const auto& info = files.fileInfo();
                if (info.suffix().isEmpty())
                    continue;
                const auto key = mediaNameKey(info.fileName());
                auto it = m_files.find(key);
                if (it == m_files.end())
                    m_files.insert(key, path);
                else
                    it.value().clear();
            }
        }
        QString file;
        for (const auto& key : keys) {
            const auto found = m_files.constFind(key);
            if (found == m_files.cend())
                continue;
            if (found.value().isEmpty() || (!file.isEmpty() && file != found.value())) {
                ambiguous = true;
                return {};
            }
            file = found.value();
        }
        return file.isEmpty() ? QString{} : DeviceSource::resolveContainedPath(
            m_mountPath, QDir(m_mountPath).relativeFilePath(file));
    }

private:
    QString m_mountPath;
    QHash<QString, QString> m_files;
    bool m_scanned = false;
};

QString resolveNamedMedia(const QString& mountPath, const QStringList& paths)
{
    for (const auto& path : paths) {
        const auto exact = DeviceSource::resolveContainedPath(mountPath, path);
        if (!exact.isEmpty())
            return exact;
        const auto matched = resolveMediaComponents(mountPath, path);
        if (!matched.isEmpty())
            return matched;
    }
    return {};
}

enum class AudioFormat { Unknown, Mp3, Wave, Aiff, Flac, Mp4, Ogg, Opus };

AudioFormat audioFormatForPath(const QString& path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("mp3")) return AudioFormat::Mp3;
    if (suffix == QLatin1String("wav") || suffix == QLatin1String("wave")) return AudioFormat::Wave;
    if (suffix == QLatin1String("aif") || suffix == QLatin1String("aiff")
        || suffix == QLatin1String("aifc")) return AudioFormat::Aiff;
    if (suffix == QLatin1String("flac") || suffix == QLatin1String("fla")) return AudioFormat::Flac;
    if (suffix == QLatin1String("m4a") || suffix == QLatin1String("mp4")) return AudioFormat::Mp4;
    if (suffix == QLatin1String("ogg") || suffix == QLatin1String("oga")) return AudioFormat::Ogg;
    if (suffix == QLatin1String("opus")) return AudioFormat::Opus;
    return AudioFormat::Unknown;
}

// Open the expected container so validation works on a FAT alias and on the
// temporary copy, whose filenames may carry no recognizable extension.
std::unique_ptr<TagLib::File> openRepairAudio(const QString& path, AudioFormat format)
{
#ifdef Q_OS_WIN
    const auto nativePath = path.toStdWString();
#else
    const auto nativePath = path.toStdString();
#endif
    const auto* name = nativePath.c_str();
    constexpr auto readStyle = TagLib::AudioProperties::Fast;
    switch (format) {
    case AudioFormat::Mp3: {
        auto file = std::make_unique<TagLib::MPEG::File>(name, true, readStyle);
        if (file->audioProperties() && file->audioProperties()->layer() == 3)
            return file;
        return {};
    }
    case AudioFormat::Wave:
        return std::make_unique<TagLib::RIFF::WAV::File>(name, true, readStyle);
    case AudioFormat::Aiff:
        return std::make_unique<TagLib::RIFF::AIFF::File>(name, true, readStyle);
    case AudioFormat::Flac:
        return std::make_unique<TagLib::FLAC::File>(name, true, readStyle);
    case AudioFormat::Mp4: {
        auto file = std::make_unique<TagLib::MP4::File>(name, true, readStyle);
        if (const auto* audio = file->audioProperties(); audio
            && (audio->codec() == TagLib::MP4::Properties::AAC || audio->codec() == TagLib::MP4::Properties::ALAC))
            return file;
        return {};
    }
    case AudioFormat::Ogg: {
        auto vorbis = std::make_unique<TagLib::Ogg::Vorbis::File>(name, true, readStyle);
        if (vorbis->isValid() && vorbis->audioProperties())
            return vorbis;
        [[fallthrough]];
    }
    case AudioFormat::Opus:
        return std::make_unique<TagLib::Ogg::Opus::File>(name, true, readStyle);
    case AudioFormat::Unknown:
        return {};
    }
    return {};
}

bool matchesExportedAudio(const QString& path, const Track& track, AudioFormat format, bool allowUntagged)
{
    const QFileInfo info(path);
    if (track.exportedAudioSize <= 0 || !info.isFile() || info.size() != track.exportedAudioSize)
        return false;

    const auto file = openRepairAudio(path, format);
    if (!file || !file->isValid())
        return false;
    const auto* audio = file->audioProperties();
    if (!audio || audio->lengthInMilliseconds() <= 0 || audio->sampleRate() <= 0 || audio->channels() <= 0)
        return false;

    const auto* tag = file->tag();
    const QString title = tag ? mediaNameKey(QString::fromStdString(tag->title().to8Bit(true))) : QString{};
    const QString artist = tag ? mediaNameKey(QString::fromStdString(tag->artist().to8Bit(true))) : QString{};
    const QString expectedTitle = mediaNameKey(track.title);
    const QString expectedArtist = mediaNameKey(track.artist);
    if ((!title.isEmpty() && !expectedTitle.isEmpty() && title != expectedTitle)
        || (!artist.isEmpty() && !expectedArtist.isEmpty() && artist != expectedArtist))
        return false;

    if (!title.isEmpty() && !artist.isEmpty() && title == expectedTitle && artist == expectedArtist)
        return true;
    // WAV and AIFF often have no tags. In that case require the original
    // basename or a manual selection, plus the recorded length and byte size.
    return allowUntagged && track.durationSec > 0.0
        && std::abs(track.durationSec - audio->lengthInMilliseconds() / 1000.0) <= 1.05;
}

QString resolveFatMp3(const QString& mountPath, const QStringList& paths,
                     const Track& track, bool& ambiguous)
{
    const auto title = mediaNameKey(track.title);
    const auto artist = mediaNameKey(track.artist);
    if (track.exportedAudioSize <= 0 || title.isEmpty() || artist.isEmpty())
        return {};

    static const QRegularExpression shortName(
        QStringLiteral(R"(^(?=[^.]{3,8}\.MP0$)[^~.]+~[0-9]+\.MP0$)"),
        QRegularExpression::CaseInsensitiveOption);
    QSet<QString> visitedFolders;
    QString match;
    for (const auto& path : paths) {
        if (!path.endsWith(QLatin1String(".mp3"), Qt::CaseInsensitive))
            continue;
        const auto dirPart = path.left(path.lastIndexOf(QLatin1Char('/')));
        const auto folder = !dirPart.isEmpty() && dirPart != path
            ? resolveMediaComponents(mountPath, dirPart, true) : mountPath;
        if (folder.isEmpty() || visitedFolders.contains(folder))
            continue;
        visitedFolders.insert(folder);
        const auto candidates = QDir(folder).entryInfoList(QDir::Files | QDir::Readable | QDir::NoSymLinks);
        for (const auto& candidate : candidates) {
            if (candidate.size() != track.exportedAudioSize || !shortName.match(candidate.fileName()).hasMatch())
                continue;
            const auto contained = DeviceSource::resolveContainedPath(
                mountPath, QDir(mountPath).relativeFilePath(candidate.absoluteFilePath()));
            if (contained.isEmpty())
                continue;
            if (!matchesExportedAudio(contained, track, AudioFormat::Mp3, false))
                continue;
            if (!match.isEmpty() && match != contained) {
                ambiguous = true;
                return {};
            }
            match = contained;
        }
    }
    return match;
}

void resolveMedia(const QString& mountPath, Track& track, AudioFilenameLookup& files)
{
    auto paths = mediaPathVariants(track.relativeArtworkPath, mountPath);
    paths.removeIf([](const QString& path) { return !validMediaPath(path); });
    track.artworkPath = resolveNamedMedia(mountPath, paths);
    track.audioPathError.clear();
    const auto previousRecovery = track.audioPathRecovered ? std::move(track.audioPath) : QString{};
    track.audioPath.clear();
    track.audioPathRecovered = false;
    paths = mediaPathVariants(track.relativeAudioPath, mountPath);
    if (paths.isEmpty() || track.relativeAudioPath.trimmed().isEmpty()) {
        track.audioPathError = QStringLiteral("The Rekordbox entry has no audio file path.");
        return;
    }
    if (!validMediaPath(paths.front())) {
        track.audioPathError = QStringLiteral("Invalid path in the Rekordbox export: %1").arg(track.relativeAudioPath);
        return;
    }
    paths.removeIf([](const QString& path) { return !validMediaPath(path); });
    track.audioPath = resolveNamedMedia(mountPath, paths);
    if (!track.audioPath.isEmpty())
        return;

    const auto original = DeviceSource::resolveContainedPath(mountPath, paths.front(), false);
    if (!original.isEmpty() && QFileInfo::exists(original)) {
        track.audioPathError = QStringLiteral("The exported audio path is not a readable file: %1").arg(track.relativeAudioPath);
        return;
    }
    bool ambiguous = false;
    track.audioPath = resolveFatMp3(mountPath, paths, track, ambiguous);
    if (ambiguous) {
        track.audioPathError = QStringLiteral("Several FAT short-name MP3 files on this USB match the Rekordbox entry: %1")
                                   .arg(track.relativeAudioPath);
        return;
    }
    if (track.audioPath.isEmpty() && !previousRecovery.isEmpty()
        && !previousRecovery.endsWith(QLatin1String(".mp0"), Qt::CaseInsensitive)) {
        const auto current = DeviceSource::resolveContainedPath(
            mountPath, QDir(mountPath).relativeFilePath(previousRecovery));
        if (current == previousRecovery)
            track.audioPath = current;
    }
    if (track.audioPath.isEmpty())
        track.audioPath = files.find(paths, ambiguous);
    track.audioPathRecovered = !track.audioPath.isEmpty();
    if (!track.audioPathRecovered) {
        track.audioPathError = (ambiguous
            ? QStringLiteral("Rekordbox path not found and several USB files match its filename: %1")
            : QStringLiteral("Audio file not found on the USB device at the export path or by filename: %1"))
            .arg(track.relativeAudioPath);
    }
}

} // namespace

void DeviceSource::resolveTrackMedia(const QString& mountPath, Track& track)
{
    AudioFilenameLookup files(mountPath);
    resolveMedia(mountPath, track, files);
}

DeviceSource::Result DeviceSource::readIndexReadOnly(const QString& mountPath,
                                                      const QString& deviceId,
                                                      bool validateCoexistingExport) const
{
    Result result;
    const QString modernPath = resolveContainedPath(
        mountPath, QStringLiteral("PIONEER/rekordbox/exportLibrary.db"));
    PdbReader::Result parsed;
    QString modernError;
    if (!modernPath.isEmpty()) {
#ifdef BROCKDJ_HAVE_SQLCIPHER
        parsed = readModernIndex(modernPath);
#else
        parsed.error = QStringLiteral("OneLibrary browsing requires SQLCipher support");
#endif
        if (!parsed.ok)
            modernError = parsed.error;
    } else if (QFileInfo::exists(QDir(mountPath).filePath(
                   QStringLiteral("PIONEER/rekordbox/exportLibrary.db")))) {
        modernError = QStringLiteral("OneLibrary exportLibrary.db is unreadable or outside the USB root");
    }
    const QString databasePath = resolveContainedPath(
        mountPath, QStringLiteral("PIONEER/rekordbox/export.pdb"));
    const bool usingOneLibrary = parsed.ok;
    if (!usingOneLibrary && !databasePath.isEmpty()) {
        parsed = PdbReader{}.readReadOnly(databasePath);
        if (parsed.ok && !modernError.isEmpty())
            result.index.warning = modernError + QStringLiteral("; using legacy export.pdb");
    }
    if (!parsed.ok) {
        result.error = modernError.isEmpty() ? parsed.error : modernError;
        if (result.error.isEmpty())
            result.error = QStringLiteral("No readable Rekordbox export.pdb or exportLibrary.db");
        else if (!databasePath.isEmpty() && !modernError.isEmpty())
            result.error += QStringLiteral("; legacy export.pdb: ") + parsed.error;
        return result;
    }

    result.index.metadataWriteRestriction = parsed.metadataWriteRestriction;
    if (!modernError.isEmpty())
        result.index.metadataWriteRestriction = QStringLiteral("Cannot validate the OneLibrary database on this USB; metadata editing is disabled");
    if (validateCoexistingExport && usingOneLibrary && !databasePath.isEmpty()) {
        const auto legacy = PdbReader{}.readReadOnly(databasePath);
        if (!legacy.ok) {
            result.index.metadataWriteRestriction = QStringLiteral("Cannot validate the coexisting legacy USB export; metadata editing is disabled");
        } else {
            QHash<QString, QString> paths;
            for (const auto& track : legacy.tracks)
                paths.insert(resolveContainedPath(mountPath, track.relativeAudioPath),
                             resolveContainedPath(mountPath, track.relativeAnalysisPath));
            for (const auto& track : parsed.tracks) {
                const auto audio = resolveContainedPath(mountPath, track.relativeAudioPath);
                if (!audio.isEmpty() && paths.contains(audio)
                    && paths.value(audio) != resolveContainedPath(mountPath, track.relativeAnalysisPath)) {
                    result.index.metadataWriteRestriction = QStringLiteral("Legacy and OneLibrary exports use different cue files; metadata editing is disabled");
                    break;
                }
            }
        }
    }
    result.index.deviceId = deviceId;
    result.index.kind = usingOneLibrary ? DeviceLibraryKind::DeviceLibraryPlus : DeviceLibraryKind::LegacyPdb;
    result.index.mountPath = QFileInfo(mountPath).canonicalFilePath();
    result.index.tracks = std::move(parsed.tracks);
    result.index.playlists = std::move(parsed.playlists);
    result.index.trackById.reserve(result.index.tracks.size());
    result.index.trackBySourceAwareId.reserve(result.index.tracks.size());
    AudioFilenameLookup files(result.index.mountPath);
    QHash<QString, QString> shortNameOwners;
    for (qsizetype i = 0; i < result.index.tracks.size(); ++i) {
        auto& track = result.index.tracks[i];
        track.sourceAwareId = QStringLiteral("rekordbox:%1:%2")
                                  .arg(deviceId, QString::number(track.id));
        resolveMedia(result.index.mountPath, track, files);
        if (track.audioPathRecovered && track.audioPath.endsWith(QLatin1String(".mp0"), Qt::CaseInsensitive)) {
            const auto owner = shortNameOwners.constFind(track.audioPath);
            if (owner == shortNameOwners.cend())
                shortNameOwners.insert(track.audioPath, track.relativeAudioPath);
            else if (owner.value() != track.relativeAudioPath)
                result.index.conflictingFatAudioPaths.insert(track.audioPath);
        }
        track.analysisPath = resolveContainedPath(mountPath, track.relativeAnalysisPath);
        result.index.trackById.insert(track.id, i);
        result.index.trackBySourceAwareId.insert(track.sourceAwareId, i);
    }
    if (!result.index.conflictingFatAudioPaths.isEmpty()) {
        for (auto& track : result.index.tracks) {
            if (!track.audioPathRecovered || !result.index.conflictingFatAudioPaths.contains(track.audioPath))
                continue;
            track.audioPath.clear();
            track.audioPathRecovered = false;
            track.audioPathError = QStringLiteral("Several Rekordbox paths match the same FAT short-name MP3: %1")
                                       .arg(track.relativeAudioPath);
        }
    }
    result.ok = true;
    return result;
}

QString DeviceSource::repairAudioRelativePath(const QString& mountPath, const QString& exportedPath)
{
    QString path = exportedPath;
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive))
        path = QUrl(path).toLocalFile();
    path.replace(u'\\', u'/');
    if (!validMediaPath(path))
        return {};

    const QString root = mountPath.endsWith(u'/') ? mountPath : mountPath + u'/';
    if (path.startsWith(root))
        path.remove(0, root.size());
    else if (const auto contents = path.indexOf(QLatin1String("/Contents/"), 0, Qt::CaseInsensitive);
             contents > 0 && (path.startsWith(u'/') || path.contains(u':')))
        path.remove(0, contents + 1);
    while (path.startsWith(u'/'))
        path.remove(0, 1);
    const auto parts = path.split(u'/');
    if (path.contains(u':') || parts.isEmpty() || parts.contains(QString{}) || parts.contains(QLatin1String(".")))
        return {};
    return path;
}

static QStorageInfo storageForRepairPath(const QString& path)
{
#ifdef Q_OS_MACOS
    // APFS firmlinks can make a writable data path appear to be on the
    // read-only system volume when Qt matches it against mount prefixes.
    struct statfs volume {};
    if (::statfs(QFile::encodeName(path).constData(), &volume) != 0)
        return {};
    return QStorageInfo(QFile::decodeName(volume.f_mntonname));
#else
    return QStorageInfo(path);
#endif
}

bool DeviceSource::isAudioRepairVolumeWritable(const QString& mountPath)
{
    const auto volume = storageForRepairPath(mountPath);
    return volume.isReady() && !volume.isReadOnly() && QFileInfo(mountPath).isWritable();
}

ReadResult DeviceSource::restoreAudioFilename(const QString& mountPath,
                                                const QString& deviceId,
                                                const QString& trackId,
                                                const std::function<bool()>& allowed,
                                                const QString& replacementPath) const
{
    const auto fail = [](const char* message) {
        return ReadResult{false, QCoreApplication::translate("UsbAudioRepair", message)};
    };
    const auto initialVolume = storageForRepairPath(mountPath);
    const auto sameVolume = [&](const QStorageInfo& volume) {
        return volume.isReady() && volume.device() == initialVolume.device()
            && volume.rootPath() == initialVolume.rootPath();
    };
    const auto writable = [&] {
        const auto volume = storageForRepairPath(mountPath);
        return allowed() && sameVolume(volume) && !volume.isReadOnly();
    };
    if (initialVolume.isReadOnly())
        return fail("Das Betriebssystem hat den USB-Stick nur lesbar eingehängt. Die Reparatur braucht einen beschreibbaren Stick.");
    if (!writable())
        return fail("Der USB-Stick ist nicht mehr verfügbar oder der Schreibzugriff wurde deaktiviert.");

    const auto fresh = readIndexReadOnly(mountPath, deviceId);
    if (!fresh.ok)
        return {false, fresh.error};
    const auto row = fresh.index.trackBySourceAwareId.constFind(trackId);
    if (row == fresh.index.trackBySourceAwareId.cend())
        return fail("Der Track ist auf diesem USB-Stick nicht mehr eingetragen.");
    const auto& track = fresh.index.tracks.at(*row);
    const auto relative = repairAudioRelativePath(fresh.index.mountPath, track.relativeAudioPath);
    if (relative.isEmpty())
        return fail("Der gespeicherte Audiopfad lässt sich nicht sicher wiederherstellen.");
    const auto format = audioFormatForPath(relative);
    if (format == AudioFormat::Unknown)
        return fail("Das Dateiformat dieses USB-Eintrags wird bei der Audioreparatur nicht unterstützt.");

    const QString target = QDir(fresh.index.mountPath).filePath(relative);
    const QFileInfo targetInfo(target);
    const QString directory = targetInfo.absolutePath();
    if (targetInfo.exists() || targetInfo.isSymLink())
        return fail("Am Zielpfad liegt bereits eine Datei. Prüfe diese Datei oder exportiere den Track erneut.");

    if (track.exportedAudioSize <= 0)
        return fail("Der Rekordbox-Eintrag enthält keine Dateigröße zur sicheren Prüfung. Exportiere den Track erneut.");

    const auto expectedName = mediaNameKey(QFileInfo(relative).completeBaseName());
    const auto allowsUntagged = [&](const QString& path) {
        return !replacementPath.isEmpty()
            || mediaNameKey(QFileInfo(path).completeBaseName()) == expectedName;
    };
    const auto matches = [&](const QString& path) {
        return matchesExportedAudio(path, track, format, allowsUntagged(path));
    };

    QString candidate;
    if (!replacementPath.isEmpty()) {
        candidate = QFileInfo(replacementPath).canonicalFilePath();
        if (!matches(candidate))
            return fail("Die gewählte Datei passt nicht zum USB-Eintrag. Geprüft werden Audioformat, Dateigröße und Tags oder Spieldauer.");
    } else if (track.audioPathRecovered && matches(track.audioPath)) {
        // The index already checked that this path is unambiguous.
        candidate = track.audioPath;
    } else {
        QDirIterator files(fresh.index.mountPath, QDir::Files | QDir::Readable | QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            if (!allowed())
                return fail("Der USB-Schreibzugriff wurde während der Suche deaktiviert.");
            const auto path = files.next();
            if (files.fileInfo().size() != track.exportedAudioSize)
                continue;
            const auto verified = resolveContainedPath(fresh.index.mountPath,
                QDir(fresh.index.mountPath).relativeFilePath(path));
            if (!matches(verified))
                continue;
            if (!candidate.isEmpty() || fresh.index.conflictingFatAudioPaths.contains(verified))
                return fail("Mehrere Zuordnungen sind möglich. Wähle die Originaldatei manuell aus.");
            candidate = verified;
        }
    }
    if (candidate.isEmpty())
        return fail("Auf dem USB-Stick wurde keine passende Audiodatei gefunden. Wähle die Originaldatei manuell aus.");

    QFile source(candidate);
    if (!source.open(QIODevice::ReadOnly) || source.size() != track.exportedAudioSize)
        return fail("Die gefundene Audiodatei hat sich geändert oder lässt sich nicht lesen.");
    if (initialVolume.bytesAvailable() >= 0 && initialVolume.bytesAvailable() < source.size())
        return fail("Auf dem USB-Stick ist zu wenig freier Speicher für die Kopie.");

    // Validate each component before a copy. The export may point into a
    // missing artist/album hierarchy when FAT directory names were damaged.
    const QString relativeParent = QFileInfo(relative).path();
    const auto subfolders = relativeParent == QLatin1String(".")
        ? QStringList{} : relativeParent.split(u'/', Qt::SkipEmptyParts);
    QStringList created;
    auto rollbackDirectories = qScopeGuard([&] {
        for (auto it = created.crbegin(); it != created.crend(); ++it) {
            const QFileInfo folder(*it);
            if (writable() && !folder.isSymLink() && folder.canonicalFilePath() == *it)
                QDir().rmdir(*it); // Empty, newly created folders only.
        }
    });
    const bool canCreateBelowContents = !subfolders.isEmpty()
        && subfolders.front().compare(QLatin1String("Contents"), Qt::CaseInsensitive) == 0;
    QString parent = fresh.index.mountPath;
    for (qsizetype i = 0; i < subfolders.size(); ++i) {
        const QString next = QDir(parent).filePath(subfolders.at(i));
        QFileInfo folder(next);
        if (folder.isSymLink())
            return fail("Ein Ordner im erwarteten USB-Pfad ist eine Verknüpfung. Die Reparatur wurde abgebrochen.");
        if (!folder.exists()) {
            if (!canCreateBelowContents || i == 0 || !writable() || !QDir(parent).mkdir(subfolders.at(i)))
                return fail("Der fehlende Zielordner konnte im USB-Export nicht angelegt werden.");
            created.append(next);
            folder.refresh();
        }
        if (!folder.isDir() || folder.canonicalFilePath() != next)
            return fail("Der erwartete Zielpfad enthält einen ungültigen oder umgeleiteten Ordner.");
        parent = next;
    }
    if (parent != directory || !sameVolume(storageForRepairPath(directory)))
        return fail("Der erwartete Zielordner liegt außerhalb des USB-Exports.");

    QString stagedPath;
    const auto removeStaged = qScopeGuard([&] {
        if (!stagedPath.isEmpty() && writable() && QFileInfo(directory).canonicalFilePath() == directory)
            QFile::remove(stagedPath);
    });
    QCryptographicHash checksum(QCryptographicHash::Sha256);
    {
        QTemporaryFile staged(QDir(directory).filePath(QStringLiteral(".brockdj-audio-repair-XXXXXX")));
        if (!writable() || !staged.open())
            return fail("Auf dem USB-Stick konnte keine temporäre Audiodatei erstellt werden.");
        qint64 copied = 0;
        while (!source.atEnd()) {
            const QByteArray block = source.read(128 * 1024);
            if (block.isEmpty() || !allowed() || staged.write(block) != block.size())
                return fail("Die Audiodatei konnte nicht vollständig kopiert werden.");
            checksum.addData(block);
            copied += block.size();
        }
        if (copied != track.exportedAudioSize || !staged.flush())
            return fail("Die Audiodatei konnte nicht vollständig kopiert werden.");
        stagedPath = staged.fileName();
        if (stagedPath.isEmpty())
            return fail("Auf dem USB-Stick konnte keine temporäre Audiodatei erstellt werden.");
        // QTemporaryFile::close() retains the native handle. Release it so
        // the audio parser can reopen the staged file on every platform.
        staged.setAutoRemove(false);
    }
    {
        QFile copy(stagedPath);
        QCryptographicHash verification(QCryptographicHash::Sha256);
        if (!copy.open(QIODevice::ReadOnly) || !verification.addData(&copy)
            || verification.result() != checksum.result())
            return fail("Die Prüfsumme der USB-Kopie stimmt nicht mit der Originaldatei überein.");
    }
    if (!matchesExportedAudio(stagedPath, track, format, allowsUntagged(candidate)))
        return fail("Die temporäre USB-Kopie passt nicht zum USB-Eintrag.");

    if (!writable() || QFileInfo(directory).canonicalFilePath() != directory
        || QFileInfo::exists(target) || QFileInfo(target).isSymLink())
        return fail("Der USB-Stick oder der Zielpfad hat sich während der Reparatur geändert.");
    // QTemporaryFile's rename is atomic on the same filesystem and refuses an existing target.
    QTemporaryFile staged;
    staged.setFileName(stagedPath);
    staged.setAutoRemove(false);
    if (!staged.rename(target))
        return fail("Der erwartete Dateiname konnte auf dem USB-Stick nicht angelegt werden.");
    stagedPath.clear();
    rollbackDirectories.dismiss();
    return {true, target};
}

AnalysisReader::Result DeviceSource::readAnalysisReadOnly(
    const DeviceIndex& index, const QString& sourceAwareTrackId) const
{
    const auto found = index.trackBySourceAwareId.constFind(sourceAwareTrackId);
    if (found == index.trackBySourceAwareId.cend()) {
        AnalysisReader::Result missing;
        missing.error = QStringLiteral("Rekordbox track is not indexed");
        return missing;
    }
    const Track& track = index.tracks.at(*found);
    if (track.analysisPath.isEmpty()) {
        AnalysisReader::Result missing;
        missing.error = QStringLiteral("Rekordbox analysis path is unavailable");
        return missing;
    }
    return AnalysisReader{}.readRelatedReadOnly(track.analysisPath, index.mountPath);
}

bool DeviceIdentityReader::isSupported()
{
#ifdef BROCKDJ_HAVE_SQLCIPHER
    return sqlCipherApi() != nullptr;
#else
    return false;
#endif
}

DeviceColor DeviceIdentityReader::colorFromType(int rawColorType)
{
    // Verified against a device exported with the colour set to purple, which
    // stores 8, and against a device left on the default, which stores 0. The
    // numbering is the same one the exporting software uses for track colours.
    switch (rawColorType) {
    case 0: return DeviceColor::None;
    case 1: return DeviceColor::Pink;
    case 2: return DeviceColor::Red;
    case 3: return DeviceColor::Orange;
    case 4: return DeviceColor::Yellow;
    case 5: return DeviceColor::Green;
    case 6: return DeviceColor::Aqua;
    case 7: return DeviceColor::Blue;
    case 8: return DeviceColor::Purple;
    default: return DeviceColor::Unknown;
    }
}

QString DeviceIdentityReader::colorHex(DeviceColor color)
{
    switch (color) {
    case DeviceColor::Pink:   return QStringLiteral("#FF4FA3");
    case DeviceColor::Red:    return QStringLiteral("#FF3B30");
    case DeviceColor::Orange: return QStringLiteral("#FF9500");
    case DeviceColor::Yellow: return QStringLiteral("#FFD60A");
    case DeviceColor::Green:  return QStringLiteral("#34C759");
    case DeviceColor::Aqua:   return QStringLiteral("#32D6D6");
    case DeviceColor::Blue:   return QStringLiteral("#2E8BFF");
    case DeviceColor::Purple: return QStringLiteral("#AF52DE");
    case DeviceColor::None:
    case DeviceColor::Unknown:
        break;
    }
    return {};
}

DeviceIdentity DeviceIdentityReader::readReadOnly(const QString& mountPath) const
{
    DeviceIdentity identity;

#ifdef BROCKDJ_HAVE_SQLCIPHER
    const QString path =
        DeviceSource::resolveContainedPath(mountPath, identityDatabaseRelativePath());
    if (path.isEmpty() || !QFileInfo(path).isFile())
        return identity;
    const SqlCipherApi* const loadedApi = sqlCipherApi();
    if (!loadedApi)
        return identity;
    const SqlCipherApi& api = *loadedApi;

    sqlite3* db = nullptr;
    const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX;
    if (api.sqlite3_open_v2(readOnlyUri(path).toUtf8().constData(), &db, flags, nullptr)
        != SQLITE_OK) {
        api.sqlite3_close(db);
        return identity;
    }

    if (applyKey(api, db)) {
        sqlite3_stmt* statement = nullptr;
        // A wrong key or an unexpected schema fails right here at prepare time,
        // which is exactly the "not a device database we understand" case.
        if (api.sqlite3_prepare_v2(db, kIdentityQuery, -1, &statement, nullptr) == SQLITE_OK) {
            if (api.sqlite3_step(statement) == SQLITE_ROW) {
                if (const unsigned char* name = api.sqlite3_column_text(statement, 0))
                    identity.name = QString::fromUtf8(reinterpret_cast<const char*>(name)).trimmed();
                identity.rawColorType = api.sqlite3_column_int(statement, 1);
                identity.color = colorFromType(identity.rawColorType);
            }
        }
        api.sqlite3_finalize(statement);
    }
    api.sqlite3_close(db);
#else
    Q_UNUSED(mountPath);
#endif

    return identity;
}

} // namespace rekordbox
