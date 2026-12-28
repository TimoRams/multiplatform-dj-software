#include <QElapsedTimer>
#include <QtTest>

#include "requests/SongMatcher.h"

namespace {
std::shared_ptr<const SongIndex> sampleLibrary()
{
    return SongIndex::build({
        {"1", "Dangerous", "David Guetta feat. Sam Martin"},
        {"2", "Titanium", "David Guetta feat. Sia"},
        {"3", "One More Time", "Daft Punk"},
        {"4", "Get Lucky", "Daft Punk feat. Pharrell Williams"},
        {"5", "Dancing On My Own", "Robyn"},
        {"6", "Halo", "Beyonc\u00e9"},
        {"7", "Levels", "Avicii"},
        {"8", "Levels (Skrillex Remix)", "Avicii"},
        {"9", "Strobe", "deadmau5"},
        {"10", "Fl\u00fcgel", "Mark Forster"},
        {"11", "Don't You Worry Child", "Swedish House Mafia"},
        {"12", "Love", "Kendrick Lamar"},
        {"13", "Love Story", "Taylor Swift"},
        {"14", "Dangerous", "Michael Jackson"},
        {"15", "Dangerous Woman", "Ariana Grande"},
    });
}

QString idOf(const SongIndex& index, const SongIndex::Result& r, int rank = 0)
{
    return rank < static_cast<int>(r.matches.size()) ? index.track(r.matches[static_cast<size_t>(rank)].track).id : QString();
}
}

class SongMatcherTests : public QObject {
    Q_OBJECT
private slots:
    void artistFragmentAndTitleInAnyOrder()
    {
        const auto index = sampleLibrary();
        for (const char* q : {"guetta dangerous", "dangerous guetta", "David Guetta - Dangerous", "dangerous by david guetta",
                              "Dangerous David Guetta"}) {
            const auto r = index->find(q);
            QCOMPARE(r.verdict, SongIndex::Verdict::Found);
            QCOMPARE(idOf(*index, r), QString("1"));
        }
    }

    void survivesTypos()
    {
        const auto index = sampleLibrary();
        struct Case { const char* query; const char* id; };
        for (const Case& c : {Case{"david gueta dangerous", "1"}, Case{"dafd punk one more tim", "3"},
                              Case{"daft pnk one more time", "3"}, Case{"titanum david guetta", "2"},
                              Case{"robin dancing on my own", "5"}, Case{"swedish house mafia dont you worry child", "11"},
                              Case{"get luckey daft punk", "4"}, Case{"avici levles", "7"}}) {
            const auto r = index->find(c.query);
            QVERIFY2(r.verdict != SongIndex::Verdict::None, c.query);
            QCOMPARE(idOf(*index, r), QString(c.id));
        }
    }

    void ignoresAccentsAndFillerWords()
    {
        const auto index = sampleLibrary();
        QCOMPARE(idOf(*index, index->find("beyonce halo")), QString("6"));
        QCOMPARE(idOf(*index, index->find("Beyonc\u00e9 - Halo")), QString("6"));
        QCOMPARE(idOf(*index, index->find("mark forster fluegel")), QString("10"));
        QCOMPARE(idOf(*index, index->find("flugel forster")), QString("10"));
        QCOMPARE(index->find("bitte daft punk get lucky").verdict, SongIndex::Verdict::Found);
        QCOMPARE(idOf(*index, index->find("daft punk get lucky ft pharrell")), QString("4"));
    }

    void similarSongsAreTold_apart()
    {
        const auto index = sampleLibrary();
        // Same title, different artist: the artist decides.
        QCOMPARE(idOf(*index, index->find("michael jackson dangerous")), QString("14"));
        QCOMPARE(idOf(*index, index->find("guetta dangerous")), QString("1"));
        QCOMPARE(idOf(*index, index->find("ariana grande dangerous woman")), QString("15"));
        // Plain title and its remix: the plain one wins unless the remix is named.
        QCOMPARE(idOf(*index, index->find("avicii levels")), QString("7"));
        QCOMPARE(idOf(*index, index->find("avicii levels skrillex remix")), QString("8"));
        QCOMPARE(idOf(*index, index->find("love story")), QString("13"));
    }

    void oneWordIsOnlyAHint()
    {
        const auto index = sampleLibrary();
        // "dangerous" alone: three songs, so nothing is claimed as found.
        const auto dangerous = index->find("dangerous");
        QVERIFY(dangerous.verdict != SongIndex::Verdict::Found);
        QVERIFY(dangerous.matches.size() >= 2);
        // Only an artist: suggestions, no claim.
        const auto artist = index->find("daft punk");
        QCOMPARE(artist.verdict, SongIndex::Verdict::Possible);
        QVERIFY(artist.matches.size() >= 2);
        // One distinctive word names the song well enough to suggest it.
        QCOMPARE(idOf(*index, index->find("strobe")), QString("9"));
    }

    void unknownSongsAreNotInvented()
    {
        const auto index = sampleLibrary();
        for (const char* q : {"metallica enter sandman", "taylor swift anti-hero", "xyzzy plugh", "the", "!!!", "", "bitte"})
            QCOMPARE(index->find(q).verdict, SongIndex::Verdict::None);
        // Right artist, a song that is not there: not Found.
        QVERIFY(index->find("david guetta bad").verdict != SongIndex::Verdict::Found);
    }

    void sameSongTwiceIsOneAnswer()
    {
        const auto index = SongIndex::build({{"a", "Strobe", "deadmau5"}, {"b", "Strobe", "Deadmau5"}, {"c", "Ghosts n Stuff", "deadmau5"}});
        const auto r = index->find("deadmau5 strobe");
        QCOMPARE(r.verdict, SongIndex::Verdict::Found);
        // The second library entry is the same song, so it is not offered as an alternative.
        for (size_t i = 1; i < r.matches.size(); ++i)
            QCOMPARE(index->track(r.matches[i].track).title, QString("Ghosts n Stuff"));
        QVERIFY(idOf(*index, r) == "a" || idOf(*index, r) == "b");
    }

    void similarityBasics()
    {
        QCOMPARE(SongIndex::similarity("guetta", "guetta"), 1.0);
        QVERIFY(SongIndex::similarity("gueta", "guetta") > 0.8);
        QVERIFY(SongIndex::similarity("dnager", "danger") > 0.6);       // swapped letters
        QCOMPARE(SongIndex::similarity("cat", "cut"), 0.0);              // short words must be exact
        QVERIFY(SongIndex::similarity("danger", "dangerous") > 0.8);     // typed beginning
        QVERIFY(SongIndex::similarity("punk", "funk") < 0.8);           // one letter off in a short word is not "the same"
        QVERIFY(SongIndex::similarity("love", "lava") < 0.8);
    }

    void largeLibraryStaysFast()
    {
        std::vector<LibraryTrack> tracks;
        const QStringList a{"dark", "night", "fire", "ocean", "golden", "silver", "midnight", "electric", "velvet", "crystal"};
        const QStringList b{"dreams", "heart", "city", "rain", "light", "echo", "river", "storm", "garden", "mirror"};
        for (int i = 0; i < 60000; ++i)
            tracks.push_back({QString::number(i), a[i % 10] + " " + b[(i / 10) % 10] + QString(" %1x%2").arg(i % 977).arg(i % 31),
                              QString("Artist%1 Name%2").arg(i % 1500).arg(i % 211)});
        tracks.push_back({"target", "Dangerous", "David Guetta"});
        QElapsedTimer build;
        build.start();
        const auto index = SongIndex::build(std::move(tracks));
        const auto buildMs = build.elapsed();
        QElapsedTimer search;
        search.start();
        const auto r = index->find("david gueta dangeros");
        const auto searchMs = search.elapsed();
        qInfo() << "index of" << index->size() << "tracks:" << buildMs << "ms, one fuzzy search:" << searchMs << "ms";
        QCOMPARE(r.verdict, SongIndex::Verdict::Found);
        QCOMPARE(idOf(*index, r), QString("target"));
        QVERIFY2(searchMs < 1500, "a search must stay cheap");
    }
};

QTEST_MAIN(SongMatcherTests)
#include "song_matcher_tests.moc"
