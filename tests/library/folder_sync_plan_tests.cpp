#include "library/FolderSyncPlan.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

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

FoundFile found(const QString& path, const QString& id, const QString& artist = {}, const QString& title = {},
                int duration = 0)
{
    FoundFile f;
    f.path = path;
    f.trackId = id;
    f.artist = artist;
    f.title = title;
    f.durationSec = duration;
    return f;
}

MissingTrack lost(const QString& id, const QString& path, const QString& artist = {}, const QString& title = {},
                  int duration = 0)
{
    MissingTrack m;
    m.trackId = id;
    m.path = path;
    m.artist = artist;
    m.title = title;
    m.durationSec = duration;
    return m;
}

void touch(const QString& path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), QStringLiteral("create ") + path);
    file.write("x");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    require(isAudioFileName("a.MP3") && isAudioFileName("b.flac") && isAudioFileName("c.m4a"),
            QStringLiteral("audio extensions, any case"));
    require(!isAudioFileName("notes.txt") && !isAudioFileName("cover.jpg") && !isAudioFileName("noext"),
            QStringLiteral("other files are not audio"));
    require(identityText("  The   SONG ") == "the song", QStringLiteral("identity text"));

    // 1. Same library id: the track simply moved.
    {
        const auto plan = planFolderSync({found("/m/new/a.mp3", "id1")}, {lost("id1", "/old/a.mp3")}, {"id1"});
        require(plan.moves.size() == 1 && plan.moves[0].oldPath == "/old/a.mp3"
                && plan.moves[0].newPath == "/m/new/a.mp3" && plan.moves[0].trackId == "id1",
                QStringLiteral("same id is a move"));
        require(plan.additions.isEmpty() && plan.duplicates == 0, QStringLiteral("a move adds nothing"));
    }

    // 2. Same artist and title (case and blanks ignored), duration within 2 s, even renamed.
    {
        const auto plan = planFolderSync({found("/m/Renamed.mp3", "x", " ARTIST ", "the  song", 201)},
                                         {lost("id2", "/old/song.mp3", "Artist", "The Song", 200)}, {"id2"});
        require(plan.moves.size() == 1 && plan.moves[0].trackId == "id2", QStringLiteral("tags match a renamed file"));
        const auto far = planFolderSync({found("/m/song.mp3", "x", "Artist", "The Song", 230)},
                                        {lost("id2", "/old/other.mp3", "Artist", "The Song", 200)}, {"id2"});
        require(far.moves.isEmpty() && far.additions.size() == 1,
                QStringLiteral("a different length is a different recording"));
        // The closest duration wins when two lost tracks share artist and title.
        const auto two = planFolderSync({found("/m/s.mp3", "x", "A", "T", 300)},
                                        {lost("short", "/o/1.mp3", "A", "T", 298), lost("exact", "/o/2.mp3", "A", "T", 300)},
                                        {"short", "exact"});
        require(two.moves.size() == 1 && two.moves[0].trackId == "exact", QStringLiteral("closest duration wins"));
    }

    // 3. File name match only when the tags do not contradict.
    {
        const auto untagged = planFolderSync({found("/m/x/track.mp3", "n1")}, {lost("id3", "/old/track.mp3")}, {"id3"});
        require(untagged.moves.size() == 1, QStringLiteral("an untagged file is matched by name"));
        const auto tagless = planFolderSync({found("/m/x/track.mp3", "n1", "New", "Song", 100)},
                                            {lost("id3", "/old/track.mp3")}, {"id3"});
        require(tagless.moves.size() == 1, QStringLiteral("no tags in the library: name decides"));
        const auto other = planFolderSync({found("/m/x/track.mp3", "n1", "Other", "Tune", 100)},
                                          {lost("id3", "/old/track.mp3", "Artist", "Song", 100)}, {"id3"});
        require(other.moves.isEmpty() && other.additions.size() == 1,
                QStringLiteral("a new song with the same file name is not mistaken for the lost one"));
    }

    // Ambiguity is never guessed; the old parent folder name breaks the tie.
    {
        const auto ambiguous = planFolderSync({found("/m/a/t.mp3", "n1"), found("/m/b/t.mp3", "n2")},
                                              {lost("id4", "/old/set/t.mp3")}, {"id4"});
        require(ambiguous.moves.isEmpty() && ambiguous.additions.size() == 2,
                QStringLiteral("two equal candidates: no guess"));
        const auto tie = planFolderSync({found("/m/a/t.mp3", "n1"), found("/m/set/t.mp3", "n2")},
                                        {lost("id4", "/old/set/t.mp3")}, {"id4"});
        require(tie.moves.size() == 1 && tie.moves[0].newPath == "/m/set/t.mp3" && tie.additions.size() == 1,
                QStringLiteral("same parent folder name wins"));
    }

    // Each lost track is used once; copies of a track that still exists are not added.
    {
        const auto plan = planFolderSync({found("/m/1.mp3", "id5", "A", "T", 100), found("/m/2.mp3", "id5", "A", "T", 100)},
                                         {lost("id5", "/old/1.mp3", "A", "T", 100)}, {"id5"});
        require(plan.moves.size() == 1 && plan.additions.isEmpty() && plan.duplicates == 1,
                QStringLiteral("the second copy is a duplicate, not a new track"));
        const auto fresh = planFolderSync({found("/m/new.mp3", "id6", "N", "N", 90)}, {}, {"id1"});
        require(fresh.additions.size() == 1 && fresh.additions[0].path == "/m/new.mp3" && fresh.moves.isEmpty(),
                QStringLiteral("an unknown file is added"));
        const auto dup = planFolderSync({found("/m/copy.mp3", "id1")}, {}, {"id1"});
        require(dup.additions.isEmpty() && dup.duplicates == 1, QStringLiteral("a copy of an intact track is skipped"));
    }

    // Listing: audio only, hidden folders skipped, symlinks not followed, no double entries.
    {
        QTemporaryDir dir;
        require(dir.isValid(), QStringLiteral("temp dir"));
        const QString root = dir.path();
        touch(root + "/a.mp3");
        touch(root + "/notes.txt");
        touch(root + "/sub/deeper/c.FLAC");
        touch(root + "/.hidden/d.wav");
        QTemporaryDir outside;
        touch(outside.path() + "/linked.mp3");
        QFile::link(outside.path(), root + "/link");
        QStringList files = listAudioFiles({root});
        files.sort();
        require(files.size() == 2 && files[0].endsWith("/a.mp3") && files[1].endsWith("/c.FLAC"),
                QStringLiteral("audio files only, no hidden folders, no symlinked folders: ") + files.join(","));
        require(listAudioFiles({root, root + "/sub"}).size() == 2, QStringLiteral("overlapping folders list a file once"));
        require(listAudioFiles({root + "/missing"}).isEmpty(), QStringLiteral("a missing folder lists nothing"));
    }

    std::cout << "folder_sync_plan: all checks passed\n";
    return 0;
}
