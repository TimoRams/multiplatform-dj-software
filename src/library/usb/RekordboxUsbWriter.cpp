#include "RekordboxUsbWriter.h"
#include "RekordboxUsbWriterInternal.h"

#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace rekordbox::usb {

QString writeFile(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), file.errorString());
    return {};
}

} // namespace rekordbox::usb

namespace rekordbox {
namespace {

quint32 intern(QList<usb::Name>& names, QHash<QString, quint32>& ids, const QString& text, quint32 artist = 0)
{
    if (text.isEmpty())
        return 0;
    const auto key = text.toCaseFolded();
    if (const auto found = ids.constFind(key); found != ids.cend())
        return found.value();
    names.append({text, artist});
    const auto id = quint32(names.size());
    ids.insert(key, id);
    return id;
}

quint32 musicalKey(const QString& key)
{
    const auto camelot = brockdj::library::musicalKeyToCamelot(key);
    for (size_t index = 0; index < usb::keys.size(); ++index) {
        if (!camelot.isEmpty() && brockdj::library::musicalKeyToCamelot(QString::fromLatin1(usb::keys[index])) == camelot)
            return quint32(index + 1);
    }
    return 0;
}

quint16 fileType(const QString& suffix)
{
    if (suffix == QStringLiteral("mp3")) return 1;
    if (suffix == QStringLiteral("m4a") || suffix == QStringLiteral("aac")
        || suffix == QStringLiteral("mp4")) return 4;
    if (suffix == QStringLiteral("flac")) return 5;
    if (suffix == QStringLiteral("wav")) return 11;
    if (suffix == QStringLiteral("aiff") || suffix == QStringLiteral("aif")) return 12;
    return 0;
}

QString analysisPath(const QString& audioPath)
{
    // Match the analysis directory players derive from the device-relative song path.
    quint32 hash = 0;
    for (const auto unit : audioPath)
        hash = (hash * 0x5bc9u + unit.unicode()) * 0x93b5u + unit.unicode();
    hash %= 200003;
    const auto bucket = (hash & 1) | ((hash >> 1) & 2) | ((hash >> 4) & 12)
        | ((hash >> 5) & 16) | ((hash >> 8) & 32) | ((hash >> 10) & 64);
    return QStringLiteral("/PIONEER/USBANLZ/P%1/%2/ANLZ0000.DAT")
        .arg(bucket, 3, 16, QLatin1Char('0')).arg(hash, 8, 16, QLatin1Char('0')).toUpper();
}

bool validPosition(double seconds)
{
    return std::isfinite(seconds) && seconds >= 0
        && seconds * 1000 <= std::numeric_limits<quint32>::max();
}

quint8 paletteIndex(quint32 rgb, const auto& palette)
{
    int best = std::numeric_limits<int>::max();
    quint8 index = 0;
    for (size_t i = 0; i < palette.size(); ++i) {
        int distance = 0;
        for (const int shift : {0, 8, 16}) {
            const int delta = int((rgb >> shift) & 255) - int((palette[i] >> shift) & 255);
            distance += delta * delta;
        }
        if (distance < best) {
            best = distance;
            index = quint8(i + 1);
        }
    }
    return index;
}

constexpr std::array trackPalette{
    0xff007fu, 0xff0000u, 0xffa500u, 0xffff00u, 0x00ff00u, 0x25fde9u, 0x0000ffu, 0x660099u
};
constexpr std::array cuePalette{
    0xff2fa3u, 0xff3b30u, 0xff8a00u, 0xffd600u, 0xa8e200u, 0x1fd35au, 0x17d9a3u, 0x1fd0e8u,
    0x33a1ffu, 0x3b5bffu, 0x6a4cffu, 0xa64cffu, 0xd83cffu, 0xff5c8au, 0xffa07au, 0xe6e6e6u
};

quint32 parseColor(const QString& text, bool& ok)
{
    ok = false;
    return text.size() == 7 && text.startsWith(QLatin1Char('#')) ? text.mid(1).toUInt(&ok, 16) : 0;
}

QList<usb::Cue> exportCues(const QList<brockdj::library::RekordboxXmlMark>& marks)
{
    QList<usb::Cue> cues;
    for (const auto& mark : marks) {
        if (mark.hotCueIndex < -1 || mark.hotCueIndex > 7 || !validPosition(mark.startSec)
            || (mark.loop && (!validPosition(mark.endSec) || mark.endSec <= mark.startSec)))
            continue;
        const auto start = quint32(std::llround(mark.startSec * 1000));
        const auto end = mark.loop ? quint32(std::llround(mark.endSec * 1000)) : 0;
        if (mark.loop && end <= start)
            continue;
        bool hasColor = false;
        const auto color = parseColor(mark.color, hasColor);
        cues.append({quint32(mark.hotCueIndex + 1), start, end, mark.loop, mark.name, color,
                     hasColor ? paletteIndex(color, cuePalette) : quint8(0)});
    }
    std::stable_sort(cues.begin(), cues.end(), [](const auto& a, const auto& b) {
        return a.slot != b.slot ? a.slot < b.slot : a.start < b.start;
    });
    return cues;
}

} // namespace

QString writeUsbLibrary(const QString& stagingPath, const brockdj::library::RekordboxXmlLibrary& input, const DeviceIndex* previous)
{
    const QDir root(stagingPath);
    if (!root.mkpath(QStringLiteral("PIONEER/rekordbox")) || !root.mkpath(QStringLiteral("Contents/BrockDJ")))
        return QStringLiteral("Die USB-Ordner konnten nicht angelegt werden.");

    usb::Library library;
    library.date = QDate::currentDate().toString(Qt::ISODate);
    QHash<QString, quint32> artists, albums, genres;
    QSet<QString> analysisPaths;
    if (previous) {
        library.updating = true;
        const auto error = usb::loadLegacyRows(root.filePath("PIONEER/rekordbox/export.pdb"), library);
        if (!error.isEmpty())
            return error;
        if (library.previousRows[0].size() != previous->tracks.size())
            return QStringLiteral("Abweichende Tracklisten auf dem Stick.");
        library.genres.resize(library.previousRows[1].size());
        library.artists.resize(library.previousRows[2].size());
        library.albums.resize(library.previousRows[3].size());
        for (const auto& t : previous->tracks)
            analysisPaths.insert(t.relativeAnalysisPath.toUpper());
    }
    for (const auto& node : input.playlists) {
        Playlist list;
        list.id = library.playlists.size() + 1;
        list.name = node.name;
        for (const auto& key : node.trackKeys)
            list.trackIds.append(key.toUInt());
        library.playlists.append(list);
    }
    for (const auto& item : input.tracks) {
        const auto* source = &item;
        usb::Track track;
        track.source = source;
        track.id = quint32(library.previousRows[0].size() + library.tracks.size() + 1);
        track.artist = intern(library.artists, artists, source->artist);
        track.album = intern(library.albums, albums, source->album, track.artist);
        track.genre = intern(library.genres, genres, source->genre);
        track.musicalKey = musicalKey(source->musicalKey);
        track.tempo = std::isfinite(source->bpm) ? quint32(qRound(std::clamp(source->bpm, 0.0, 655.35) * 100)) : 0;
        track.cues = exportCues(source->marks);
        bool hasColor = false;
        const auto color = parseColor(source->color, hasColor);
        if (hasColor)
            track.color = paletteIndex(color, trackPalette);

        const QFileInfo original(source->path);
        const auto suffix = original.suffix().toLower();
        track.fileType = fileType(suffix);
        if (!track.fileType || !original.isFile() || original.size() <= 0
            || original.size() > std::numeric_limits<quint32>::max())
            return QStringLiteral("Die Audiodatei kann nicht auf den Player-Stick exportiert werden: %1")
                .arg(original.fileName());
        track.fileSize = quint32(original.size());
        const auto stem = QStringLiteral("%1").arg(track.id, 6, 10, QLatin1Char('0'));
        track.fileName = stem + QLatin1Char('.') + suffix;
        track.audioPath = QStringLiteral("/Contents/BrockDJ/") + track.fileName;
        track.analysisPath = analysisPath(track.audioPath);
        for (int attempt = 1; analysisPaths.contains(track.analysisPath); ++attempt) {
            if (attempt > 1024)
                return QStringLiteral("Für diesen Titel konnte kein eindeutiger Analysepfad erzeugt werden.");
            track.fileName = stem + QLatin1Char('-') + QString::number(attempt) + QLatin1Char('.') + suffix;
            track.audioPath = QStringLiteral("/Contents/BrockDJ/") + track.fileName;
            track.analysisPath = analysisPath(track.audioPath);
        }
        analysisPaths.insert(track.analysisPath);
        QFile audio(source->path);
        if (!audio.copy(root.filePath(track.audioPath.mid(1))))
            return QStringLiteral("%1: %2").arg(original.fileName(), audio.errorString());
        if (const auto error = usb::writeAnalysis(root, track); !error.isEmpty())
            return QStringLiteral("%1: %2").arg(original.fileName(), error);
        library.tracks.append(std::move(track));
    }

    if (const auto error = usb::writeLegacyIndex(root.filePath(QStringLiteral("PIONEER/rekordbox/export.pdb")), library);
        !error.isEmpty())
        return error;
    return usb::writeModernIndex(root.filePath(QStringLiteral("PIONEER/rekordbox/exportLibrary.db")), library);
}

} // namespace rekordbox
