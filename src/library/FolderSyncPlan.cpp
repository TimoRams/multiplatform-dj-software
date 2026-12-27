#include "FolderSyncPlan.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <cstdlib>

namespace brockdj::library {

namespace {

constexpr int kDurationToleranceSec = 2;

bool tagsKnown(const QString& artist, const QString& title)
{
    return !identityText(artist).isEmpty() && !identityText(title).isEmpty();
}

QString parentFolderName(const QString& path)
{
    return QFileInfo(path).dir().dirName().toLower();
}

} // namespace

bool isAudioFileName(const QString& fileName)
{
    static const QSet<QString> extensions{
        QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("flac"),
        QStringLiteral("wav"), QStringLiteral("aif"), QStringLiteral("aiff"), QStringLiteral("ogg"),
        QStringLiteral("opus")};
    return extensions.contains(QFileInfo(fileName).suffix().toLower());
}

QStringList listAudioFiles(const QStringList& folders)
{
    QStringList files;
    QSet<QString> seen;
    for (const QString& folder : folders) {
        if (!QFileInfo(folder).isDir())
            continue;
        QDirIterator it(folder, QDir::Files | QDir::Readable | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            if (!isAudioFileName(it.fileName()))
                continue;
            const QString canonical = it.fileInfo().canonicalFilePath();
            if (canonical.isEmpty() || seen.contains(canonical))
                continue;
            seen.insert(canonical);
            files.append(it.filePath());
        }
    }
    return files;
}

QString identityText(const QString& text)
{
    static const QRegularExpression blanks(QStringLiteral("\\s+"));
    return text.trimmed().toLower().replace(blanks, QStringLiteral(" "));
}

FolderSyncPlan planFolderSync(const QList<FoundFile>& found,
                              const QList<MissingTrack>& missing,
                              const QSet<QString>& knownTrackIds)
{
    FolderSyncPlan plan;

    QList<FoundFile> files = found;
    std::sort(files.begin(), files.end(), [](const FoundFile& a, const FoundFile& b) { return a.path < b.path; });
    QList<MissingTrack> lost = missing;
    std::sort(lost.begin(), lost.end(), [](const MissingTrack& a, const MissingTrack& b) { return a.path < b.path; });

    QSet<int> usedLost;     // indexes into `lost`
    QSet<int> usedFound;    // indexes into `files`
    const auto claim = [&](int fileIndex, int lostIndex) {
        usedFound.insert(fileIndex);
        usedLost.insert(lostIndex);
        plan.moves.push_back({lost[lostIndex].trackId, lost[lostIndex].path, files[fileIndex].path});
    };

    // 1. Same library id.
    for (int f = 0; f < files.size(); ++f) {
        for (int m = 0; m < lost.size(); ++m) {
            if (!usedLost.contains(m) && lost[m].trackId == files[f].trackId) {
                claim(f, m);
                break;
            }
        }
    }

    // 2. Same artist and title, duration within the tolerance; the closest duration wins.
    for (int f = 0; f < files.size(); ++f) {
        if (usedFound.contains(f) || !tagsKnown(files[f].artist, files[f].title))
            continue;
        const QString artist = identityText(files[f].artist);
        const QString title = identityText(files[f].title);
        int best = -1;
        int bestDiff = kDurationToleranceSec + 1;
        for (int m = 0; m < lost.size(); ++m) {
            if (usedLost.contains(m) || identityText(lost[m].artist) != artist
                || identityText(lost[m].title) != title)
                continue;
            const int diff = std::abs(lost[m].durationSec - files[f].durationSec);
            if (diff < bestDiff) {
                bestDiff = diff;
                best = m;
            }
        }
        if (best >= 0)
            claim(f, best);
    }

    // 3. Same file name, unless the tags say these are different songs.
    QHash<QString, QList<int>> byName;
    for (int f = 0; f < files.size(); ++f) {
        if (!usedFound.contains(f))
            byName[QFileInfo(files[f].path).fileName().toLower()].append(f);
    }
    for (int m = 0; m < lost.size(); ++m) {
        if (usedLost.contains(m))
            continue;
        const QList<int> sameName = byName.value(QFileInfo(lost[m].path).fileName().toLower());
        QList<int> candidates;
        for (const int f : sameName) {
            if (usedFound.contains(f))
                continue;
            const bool contradicts = tagsKnown(files[f].artist, files[f].title)
                && tagsKnown(lost[m].artist, lost[m].title)
                && (identityText(files[f].artist) != identityText(lost[m].artist)
                    || identityText(files[f].title) != identityText(lost[m].title));
            if (!contradicts)
                candidates.push_back(f);
        }
        if (candidates.size() > 1) {
            // Several folders hold the same name: prefer the one with the old parent folder name.
            QList<int> sameFolder;
            for (const int f : std::as_const(candidates)) {
                if (parentFolderName(files[f].path) == parentFolderName(lost[m].path))
                    sameFolder.push_back(f);
            }
            candidates = sameFolder;
        }
        if (candidates.size() == 1)
            claim(candidates.first(), m);
    }

    for (int f = 0; f < files.size(); ++f) {
        if (usedFound.contains(f))
            continue;
        if (knownTrackIds.contains(files[f].trackId))
            ++plan.duplicates;
        else
            plan.additions.push_back(files[f]);
    }
    return plan;
}

} // namespace brockdj::library
