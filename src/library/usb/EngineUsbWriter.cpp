#include "library/devices/EngineLibrary.h"

#include <algorithm>
#include <cmath>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <djinterop/djinterop.hpp>
#include <taglib/audioproperties.h>
#include <taglib/fileref.h>

namespace brockdj::engineusb {

QString writeStaged(const QString& root, const library::RekordboxXmlLibrary& library, int existingCount)
{
    if (library.playlists.isEmpty() && !library.tracks.isEmpty())
        return QStringLiteral("Eine befüllte Playlist auswählen.");
    QDir stage(root);
    if (!stage.mkdir(QStringLiteral("Contents")))
        return QStringLiteral("Musikordner konnte nicht angelegt werden.");
    try {
        const auto folder = stage.filePath(QStringLiteral("Engine Library"));
        auto db = existingCount >= 0
            ? djinterop::engine::load_database(QDir(folder).filesystemPath())
            : djinterop::engine::create_database(QDir(folder).filesystemPath(), djinterop::engine::latest_v2_schema);
        int number = std::max(0, existingCount);
        for (const auto& source : library.tracks) {
            const QFileInfo file(source.path);
            const auto ext = file.suffix().toLower();
            if (!QStringList{"mp3","m4a","flac","wav","aif","aiff","ogg","aac"}.contains(ext))
                return QStringLiteral("Ungeeignetes Audioformat: %1").arg(file.fileName());
            auto base = file.completeBaseName().left(80);
            base.replace(QRegularExpression(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])")), "_");
            const auto relative = QStringLiteral("Contents/%1-%2.%3").arg(++number).arg(base, ext);
            const auto copy = stage.filePath(relative);
            if (!QFile::copy(source.path, copy) || QFileInfo(copy).size() != file.size())
                return QStringLiteral("Kopieren fehlgeschlagen: %1").arg(file.fileName());
#ifdef Q_OS_WIN
            TagLib::FileRef audio(reinterpret_cast<const wchar_t*>(copy.utf16()));
#else
            TagLib::FileRef audio(copy.toUtf8().constData());
#endif
            const auto* properties = audio.audioProperties();
            if (!properties || properties->sampleRate() <= 0 || properties->lengthInMilliseconds() <= 0)
                return QStringLiteral("Audiodaten unlesbar: %1").arg(file.fileName());

            djinterop::track_snapshot track;
            track.relative_path = "../" + relative.toStdString();
            track.title = source.title.toStdString();
            track.artist = source.artist.toStdString();
            track.album = source.album.toStdString();
            track.genre = source.genre.toStdString();
            track.comment = source.comment.toStdString();
            track.file_bytes = file.size();
            track.bitrate = properties->bitrate();
            track.duration = std::chrono::milliseconds(properties->lengthInMilliseconds());
            track.sample_rate = properties->sampleRate();
            track.sample_count = track.duration->count() * properties->sampleRate() / 1000;
            track.rating = qBound(0, source.rating, 5) * 20;
            if (source.bpm > 0)
                track.bpm = source.bpm;
            if (source.beats.size() >= 2) {
                int index = qBound(1, source.beats.first().beatInBar, 4) - 1;
                for (const auto& beat : source.beats) {
                    const auto sample = beat.positionSec * *track.sample_rate;
                    if (!std::isfinite(sample) || (!track.beatgrid.empty()
                        && sample <= track.beatgrid.back().sample_offset))
                        return QStringLiteral("Ungültiges Beatgrid: %1").arg(file.fileName());
                    track.beatgrid.push_back({index++, sample});
                }
            }
            track.hot_cues.resize(8);
            track.loops.resize(8);
            for (const auto& mark : source.marks) {
                const auto pad = mark.hotCueIndex;
                if (pad < 0 || pad >= 8 || mark.startSec < 0)
                    continue;
                const auto color = djinterop::engine::standard_pad_colors::pads[pad];
                const auto start = mark.startSec * *track.sample_rate;
                if (!mark.loop)
                    track.hot_cues[pad] = djinterop::hot_cue{mark.name.toStdString(), start, color};
                else if (mark.endSec > mark.startSec)
                    track.loops[pad] = djinterop::loop{mark.name.toStdString(), start,
                                                       mark.endSec * *track.sample_rate, color};
            }
            db.create_track(track);
        }
        if (!library.playlists.isEmpty()) {
            const auto& node = library.playlists.last();
            const auto name = node.name.toStdString();
            auto playlist = db.root_playlist_by_name(name);
            if (playlist)
                playlist->clear_tracks();
            else
                playlist = db.create_root_playlist(name);
            auto ids = node.trackKeys;
            if (ids.isEmpty() && existingCount < 0)
                for (int id = 1; id <= number; ++id)
                    ids.append(QString::number(id));
            for (const auto& key : ids) {
                auto entry = db.track_by_id(key.toLongLong());
                if (!entry)
                    return QStringLiteral("Engine DJ: Ungültige Track-ID.");
                playlist->add_track_back(*entry);
            }
        }
    } catch (const std::exception& e) {
        return QStringLiteral("Engine DJ: %1").arg(QString::fromUtf8(e.what()));
    }
    const auto check = read(root, QStringLiteral("export"));
    if (!check.ok)
        return check.error;
    if (check.index.tracks.size() != std::max(0, existingCount) + library.tracks.size())
        return QStringLiteral("Engine DJ: Trackliste konnte nicht verifiziert werden.");
    if (!library.playlists.isEmpty()) {
        const auto& list = library.playlists.last();
        const auto found = std::ranges::find(check.index.playlists, list.name, &rekordbox::Playlist::name);
        if (found == check.index.playlists.end() || found->trackIds.size() !=
            (list.trackKeys.isEmpty() ? library.tracks.size() : list.trackKeys.size()))
            return QStringLiteral("Engine DJ: Playlist konnte nicht verifiziert werden.");
        for (qsizetype i = 0; i < found->trackIds.size(); ++i)
            if (found->trackIds[i] != (list.trackKeys.isEmpty() ? i + 1 : list.trackKeys[i].toUInt()))
                return QStringLiteral("Engine DJ: Titelreihenfolge ungültig.");
    }
    return {};
}

}
