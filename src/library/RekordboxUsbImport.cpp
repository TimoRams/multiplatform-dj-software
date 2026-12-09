#include "RekordboxUsbImport.h"
#include "devices/rekordbox/RekordboxAnalysisWriter.h"
#include "devices/rekordbox/RekordboxDeviceSource.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <cmath>

namespace brockdj::library {

namespace {

void importUsbAnalysis(RekordboxXmlTrack& target, const rekordbox::Analysis& analysis)
{
    for (const auto& beat : analysis.beats) {
        if (!std::isfinite(beat.positionSec) || beat.positionSec < 0
            || !std::isfinite(beat.bpm) || beat.bpm <= 0
            || (!target.beats.isEmpty() && beat.positionSec <= target.beats.last().positionSec))
            continue;
        const int beatInBar = std::clamp(beat.beatInBar, 1, 4);
        target.beats.append({beat.positionSec, beatInBar, beat.bpm});
        if (target.tempos.isEmpty() || std::abs(target.tempos.last().bpm - beat.bpm) > 0.01)
            target.tempos.append({beat.positionSec, beat.bpm, beatInBar});
    }

    const auto addCues = [&target](const QVector<rekordbox::Cue>& cues) {
        for (const auto& cue : cues) {
            const bool loop = cue.kind == rekordbox::CueKind::Loop;
            if (!std::isfinite(cue.positionSec) || cue.positionSec < 0
                || (loop && (!std::isfinite(cue.loopEndSec) || cue.loopEndSec <= cue.positionSec)))
                continue;
            target.marks.append({cue.label, cue.positionSec, cue.loopEndSec,
                                 cue.hotCueIndex, loop, cue.color});
        }
    };
    addCues(analysis.hotCues);
    addCues(analysis.memoryCues);
    addCues(analysis.loops);
}

QList<RekordboxXmlNode> usbPlaylistTree(const rekordbox::DeviceIndex& index)
{
    QHash<quint64, QList<const rekordbox::Playlist*>> children;
    for (const auto& playlist : index.playlists)
        children[playlist.parentId].append(&playlist);
    for (auto& level : children)
        std::stable_sort(level.begin(), level.end(), [](const auto* a, const auto* b) {
            return a->sortOrder < b->sortOrder;
        });

    QSet<quint64> visited;
    const auto build = [&](const auto& self, quint64 parent, int depth) -> QList<RekordboxXmlNode> {
        QList<RekordboxXmlNode> nodes;
        if (depth >= 64)
            return nodes;
        const auto level = children.constFind(parent);
        if (level == children.cend())
            return nodes;
        for (const auto* playlist : *level) {
            if (playlist->id == 0 || visited.contains(playlist->id))
                continue;
            visited.insert(playlist->id);
            RekordboxXmlNode node;
            node.name = playlist->name;
            node.folder = playlist->folder;
            if (node.folder)
                node.children = self(self, playlist->id, depth + 1);
            else
                for (const auto id : playlist->trackIds)
                    node.trackKeys.append(QString::number(id));
            nodes.append(std::move(node));
        }
        return nodes;
    };
    return build(build, 0, 0);
}

} // namespace

ParsedRbUsb stageRbUsbImport(const QString& mountPath, const QString& destination)
{
    ParsedRbUsb result;
    const QDir source(QFileInfo(mountPath).canonicalFilePath());
    const QString target = QFileInfo(destination).canonicalFilePath();
    const QString relativeTarget = source.relativeFilePath(target);
    if (mountPath.isEmpty() || !QFileInfo(mountPath).isDir() || target.isEmpty()
        || !QFileInfo(target).isDir()
        || (!QDir::isAbsolutePath(relativeTarget) && relativeTarget != ".."
            && !relativeTarget.startsWith("../"))) {
        result.error = QStringLiteral("Wähle einen Zielordner außerhalb des Quell-Sticks.");
        return result;
    }
    const auto pendingWrite = [&source] {
        const QString modern = source.filePath(QStringLiteral("PIONEER/rekordbox/exportLibrary.db"));
        return rekordbox::AnalysisWriter::hasPendingTransaction(source.path())
            || QFileInfo(modern + QStringLiteral("-wal")).size() > 0
            || QFileInfo(modern + QStringLiteral("-journal")).size() > 0;
    };
    if (pendingWrite()) {
        result.error = QStringLiteral("Auf dem RB-USB-Stick ist eine laufende oder unterbrochene Änderung offen.");
        return result;
    }

    const auto indexRevision = [&source] {
        std::array<std::pair<qint64, QDateTime>, 2> revision;
        const QFileInfo legacy(source.filePath(QStringLiteral("PIONEER/rekordbox/export.pdb")));
        const QFileInfo modern(source.filePath(QStringLiteral("PIONEER/rekordbox/exportLibrary.db")));
        revision[0] = {legacy.size(), legacy.lastModified()};
        revision[1] = {modern.size(), modern.lastModified()};
        return revision;
    };
    const auto revision = indexRevision();
    const rekordbox::DeviceSource reader;
    const auto parsed = reader.readIndexReadOnly(source.path(), QStringLiteral("import"));
    if (!parsed.ok) {
        result.error = parsed.error;
        return result;
    }
    result.indexWarning = parsed.index.warning;
    result.writeRestriction = parsed.index.metadataWriteRestriction;
    result.audioDirectory = std::make_shared<QTemporaryDir>(QDir(target).filePath("RB USB-XXXXXX"));
    if (!result.audioDirectory->isValid()) {
        result.error = result.audioDirectory->errorString();
        return result;
    }

    for (const auto& track : parsed.index.tracks) {
        if (track.audioPath.isEmpty()) {
            ++result.skipped;
            continue;
        }
        const auto audio = reader.resolveContainedPath(source.path(), source.relativeFilePath(track.audioPath));
        const qint64 size = QFileInfo(audio).size();
        if (audio.isEmpty() || size <= 0 || (track.exportedAudioSize > 0 && size != track.exportedAudioSize)) {
            ++result.skipped;
            continue;
        }
        QString suffix = QFileInfo(track.relativeAudioPath).suffix();
        static const QRegularExpression safeSuffix(QStringLiteral("^[a-zA-Z0-9]{1,10}$"));
        if (!safeSuffix.match(suffix).hasMatch()) {
            ++result.skipped;
            continue;
        }
        const QString copy = result.audioDirectory->filePath(QString::number(track.id) + u'.' + suffix);
        QFile input(audio);
        if (!input.copy(copy) || QFileInfo(copy).size() != size || QFileInfo(audio).size() != size) {
            result.error = QStringLiteral("Audiodatei konnte nicht vollständig kopiert werden: %1").arg(track.title);
            return result;
        }

        RekordboxXmlTrack local;
        local.key = QString::number(track.id);
        local.path = copy;
        local.title = track.title;
        local.artist = track.artist;
        local.album = track.album;
        local.genre = track.genre;
        local.comment = track.comment;
        local.musicalKey = musicalKeyToCamelot(track.key);
        local.color = track.color;
        local.durationSec = qRound(track.durationSec);
        local.bitrateKbps = track.bitrateKbps;
        local.rating = track.rating;
        local.playCount = track.playCount;
        local.dateAdded = track.dateAdded;
        local.bpm = track.bpm;
        const auto analysis = reader.readAnalysisReadOnly(parsed.index, track.sourceAwareId);
        if (analysis.ok)
            importUsbAnalysis(local, analysis.analysis);
        else
            ++result.withoutAnalysis;
        result.library.tracks.append(std::move(local));
    }
    if (result.library.tracks.isEmpty()) {
        result.error = QStringLiteral("Auf dem RB-USB-Stick wurden keine kopierbaren Tracks gefunden.");
        return result;
    }
    if (revision != indexRevision() || pendingWrite()) {
        result.error = QStringLiteral("Die RB-USB-Library wurde während des Imports geändert. Starte den Import erneut, sobald der Sync abgeschlossen ist.");
        return result;
    }
    result.library.playlists = usbPlaylistTree(parsed.index);
    return result;
}

} // namespace brockdj::library
