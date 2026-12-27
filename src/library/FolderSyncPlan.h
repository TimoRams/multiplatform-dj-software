#pragma once

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

// Pure logic for "add music from my folders automatically" and "find tracks again
// after they moved". Nothing here touches the database, so it can be tested alone.
namespace brockdj::library {

// An audio file found in a watched folder that the library does not know yet.
struct FoundFile {
    QString path;
    QString trackId;     // id the library would give this file
    QString artist;
    QString title;
    QString album;
    QString genre;
    int durationSec = 0;
    int bitrateKbps = 0;
};

// A track whose file is no longer where the library has it.
struct MissingTrack {
    QString trackId;
    QString path;
    QString artist;
    QString title;
    int durationSec = 0;
};

struct FolderMove {
    QString trackId;
    QString oldPath;
    QString newPath;
};

struct FolderSyncPlan {
    QList<FolderMove> moves;        // existing tracks that were found at a new path
    QList<FoundFile> additions;     // files that are new to the library
    int duplicates = 0;             // copies of tracks whose own file still exists
};

bool isAudioFileName(const QString& fileName);

// Audio files below the folders. Hidden folders are skipped and symlinked folders
// are not followed (no loops). Overlapping folders list each file once.
QStringList listAudioFiles(const QStringList& folders);

// Lower case, trimmed, runs of blanks collapsed: "  The  Song " == "the song".
QString identityText(const QString& text);

// Decides for every found file whether it is the new place of a missing track or a
// new track. A file is matched to a missing track by
//   1. the same library id,
//   2. the same artist and title and a duration within 2 seconds,
//   3. the same file name, but only when the tags do not contradict it (a new song
//      that merely shares a file name with a lost one is not mistaken for it).
// Each missing track is used once. Ambiguous cases are never guessed: the file then
// counts as new, the missing track stays missing and nothing is deleted.
FolderSyncPlan planFolderSync(const QList<FoundFile>& found,
                              const QList<MissingTrack>& missing,
                              const QSet<QString>& knownTrackIds);

} // namespace brockdj::library
