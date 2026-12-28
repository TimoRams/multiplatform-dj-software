#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include "requests/SongMatcher.h"
#include "requests/SongRequestEndpoint.h"
#include "requests/SongRequestMatching.h"
#include "requests/SongRequestServer.h"
#include "requests/SongRequestStore.h"

namespace {
quint16 freePort()
{
    QTcpServer probe;
    probe.listen(QHostAddress::Any, 0);
    return probe.serverPort();
}

QByteArray exchange(quint16 port, const QByteArray& request, int waitMs = 3000)
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    if (!socket.waitForConnected(2000))
        return "no connection";
    socket.write(request);
    QByteArray answer;
    while (socket.state() != QAbstractSocket::UnconnectedState || socket.bytesAvailable()) {
        if (!socket.waitForReadyRead(waitMs))
            break;
        answer += socket.readAll();
    }
    return answer;
}
}

class SongRequestTests : public QObject {
    Q_OBJECT
private slots:
    void cleansText()
    {
        QCOMPARE(SongRequestStore::cleanText("  Daft \n Punk\t- One   More Time  ", 120), QString("Daft Punk - One More Time"));
        // Control characters and bidi overrides (text that pretends to be something else) disappear.
        QCOMPARE(SongRequestStore::cleanText(QString("a") + QChar(0x202E) + "b" + QChar(0x0007) + "c", 120), QString("abc"));
        QCOMPARE(SongRequestStore::cleanText(QString(500, 'x'), 120).size(), 120);
        // A cut through an emoji never leaves half of it.
        const QString cut = SongRequestStore::cleanText(QString(9, 'a') + QString::fromUtf8("\xF0\x9F\x8E\xB5"), 10);
        QVERIFY(!cut.endsWith(QChar(0xD83C)));
    }

    void storeLimits()
    {
        SongRequestStore store;
        qint64 now = 1'000'000;
        store.setClock([&] { return now; });
        QCOMPARE(store.submit("x", "", "a"), SongRequestStore::Result::Rejected);
        QCOMPARE(store.submit("Song One", "Anna", "a"), SongRequestStore::Result::Accepted);
        QCOMPARE(store.rowCount(), 1);
        // Too soon from the same guest.
        QCOMPARE(store.submit("Song Two", "", "a"), SongRequestStore::Result::TooFast);
        now += SongRequestStore::kMinIntervalMs + 1;
        QCOMPARE(store.submit("song   one", "", "a"), SongRequestStore::Result::Duplicate);
        QCOMPARE(store.rowCount(), 1);
        // Another guest wanting the same raises the votes instead of adding a line.
        QCOMPARE(store.submit("SONG ONE", "", "b"), SongRequestStore::Result::Duplicate);
        QCOMPARE(store.data(store.index(0), SongRequestStore::VotesRole).toInt(), 2);
        // At most three open wishes per guest.
        for (const char* t : {"Two", "Three", "Four"}) {
            now += SongRequestStore::kMinIntervalMs + 1;
            const auto result = store.submit(t, "", "a");
            if (QByteArray(t) == "Four")
                QCOMPARE(result, SongRequestStore::Result::TooMany);
            else
                QCOMPARE(result, SongRequestStore::Result::Accepted);
        }
    }

    void storeFillsUpAndFinishedMakeRoom()
    {
        SongRequestStore store;
        qint64 now = 0;
        store.setClock([&] { return now; });
        for (int i = 0; i < SongRequestStore::kMaxEntries; ++i) {
            now += 1;
            QCOMPARE(store.submit(QString("Song %1").arg(i), "", QString("client%1").arg(i)), SongRequestStore::Result::Accepted);
        }
        QCOMPARE(store.submit("One too many", "", "late"), SongRequestStore::Result::QueueFull);
        store.setStatus(store.data(store.index(0), SongRequestStore::IdRole).toInt(), 3); // played
        QCOMPARE(store.submit("One too many", "", "late"), SongRequestStore::Result::Accepted);
        QCOMPARE(store.rowCount(), SongRequestStore::kMaxEntries);
    }

    void storeKeepsListBetweenRuns()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("requests.json");
        {
            SongRequestStore store;
            store.setStorageFile(file);
            QCOMPARE(store.submit("Keep me", "Bo", "a"), SongRequestStore::Result::Accepted);
            store.setStatus(store.data(store.index(0), SongRequestStore::IdRole).toInt(), 2); // missing
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(file), 4000);
        }
        SongRequestStore again;
        again.setStorageFile(file);
        QCOMPARE(again.rowCount(), 1);
        QCOMPARE(again.data(again.index(0), SongRequestStore::StatusRole).toString(), QString("missing"));
        QCOMPARE(again.pendingCount(), 0);
        // Client addresses are never written down.
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(!f.readAll().contains("client"));
    }

    void storeDistrustsItsFile()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("requests.json");
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"requests":[{"id":5,"text":"ok\u0007\u202e song","votes":99999999,"status":77},{"id":-3,"text":"bad id"},{"id":6,"text":""}]})");
        f.close();
        SongRequestStore store;
        store.setStorageFile(file);
        QCOMPARE(store.rowCount(), 1);
        QCOMPARE(store.data(store.index(0), SongRequestStore::TextRole).toString(), QString("ok song"));
        QCOMPARE(store.data(store.index(0), SongRequestStore::VotesRole).toInt(), 100000);
        QCOMPARE(store.data(store.index(0), SongRequestStore::StatusRole).toString(), QString("pending"));
    }

    void endpointServesPageAndTakesWishes()
    {
        qint64 now = 100'000;
        QStringList got;
        SongRequestEndpoint endpoint([&](const QString& t, const QString& n, const QString& c, const QString&) { got << t + "|" + n + "|" + c; },
                                     [&] { return now; });
        endpoint.setEventName("<b>Party</b> & Co");
        auto page = endpoint.handle("GET", "/", {}, "1.2.3.4", "de-DE,de;q=0.9");
        QCOMPARE(page.status, 200);
        QVERIFY(page.body.contains("&lt;b&gt;Party&lt;/b&gt; &amp; Co"));
        QVERIFY(!page.body.contains("<b>Party"));
        QVERIFY(!page.body.contains("<script"));
        QVERIFY(!page.body.contains("http://") && !page.body.contains("https://")); // nothing is loaded from outside
        QVERIFY(page.body.contains("Wunsch senden"));

        auto ok = endpoint.handle("POST", "/request", "text=Daft+Punk+%26+Co&name=Anna", "1.2.3.4");
        QCOMPARE(ok.status, 303);
        QCOMPARE(ok.location, QByteArray("/?ok=1"));
        QCOMPARE(got, QStringList{"Daft Punk & Co|Anna|1.2.3.4"});

        auto fast = endpoint.handle("POST", "/request", "text=Again", "1.2.3.4");
        QCOMPARE(fast.location, QByteArray("/?wait=1"));
        QCOMPARE(got.size(), 1);
        // Another guest is not held back by the first.
        QCOMPARE(endpoint.handle("POST", "/request", "text=Other+song", "5.6.7.8").location, QByteArray("/?ok=1"));
        now += SongRequestEndpoint::kMinIntervalMs + 1;
        QCOMPARE(endpoint.handle("POST", "/request", "text=Again", "1.2.3.4").location, QByteArray("/?ok=1"));

        QCOMPARE(endpoint.handle("POST", "/request", "text=a", "9.9.9.9").location, QByteArray("/?bad=1"));
        QCOMPARE(endpoint.handle("POST", "/request", QByteArray(5000, 'a'), "9.9.9.9").location, QByteArray("/?bad=1"));
        QCOMPARE(endpoint.handle("GET", "/request", {}, "9.9.9.9").status, 405);
        QCOMPARE(endpoint.handle("DELETE", "/", {}, "9.9.9.9").status, 405);
        QCOMPARE(endpoint.handle("GET", "/../../etc/passwd", {}, "9.9.9.9").status, 404);
        QCOMPARE(got.size(), 3);
    }

    void endpointClosed()
    {
        int taken = 0;
        SongRequestEndpoint endpoint([&](const QString&, const QString&, const QString&, const QString&) { ++taken; }, [] { return qint64(0); });
        endpoint.setClosedMessage("Closed <now>");
        const auto page = endpoint.handle("GET", "/", {}, "c");
        QVERIFY(page.body.contains("Closed &lt;now&gt;"));
        QVERIFY(!page.body.contains("<form"));
        QCOMPARE(endpoint.handle("POST", "/request", "text=Song+Name", "c").location, QByteArray("/?bad=1"));
        QCOMPARE(taken, 0);
    }

    void guestsSeeWhatHappensToTheirWishes()
    {
        SongRequestStore store;
        qint64 now = 0;
        store.setClock([&] { return now += 30'000; });
        QCOMPARE(store.submit("Song One", "", "anna"), SongRequestStore::Result::Accepted);
        QCOMPARE(store.submit("Song Two", "", "ben"), SongRequestStore::Result::Accepted);
        // Ben wants Anna's song too: he sees it as his.
        QCOMPARE(store.submit("song one", "", "ben"), SongRequestStore::Result::Duplicate);
        store.setMatch(store.data(store.index(0), SongRequestStore::IdRole).toInt(), SongRequestStore::Status::Available, "t1", "Real Artist \u2013 Song One");
        store.setStatus(store.data(store.index(1), SongRequestStore::IdRole).toInt(), 3); // played
        for (int i = 0; i < 8; ++i) {
            QCOMPARE(store.submit(QString("<b>Many</b> %1").arg(i), "", "cara"), i < 3 ? SongRequestStore::Result::Accepted : SongRequestStore::Result::TooMany);
            now += 30'000;
        }
        const auto board = store.guestBoard();

        SongRequestEndpoint::Board converted;
        for (auto it = board->constBegin(); it != board->constEnd(); ++it)
            for (const auto& w : it.value())
                converted[it.key()].push_back({w.label, w.status});
        const auto shared = std::make_shared<const SongRequestEndpoint::Board>(converted);
        SongRequestEndpoint endpoint([](const QString&, const QString&, const QString&, const QString&) {}, [] { return qint64(0); });
        endpoint.setBoardProvider([&] { return shared; });

        const auto anna = endpoint.handle("GET", "/", {}, "anna", "en").body;
        QVERIFY(anna.contains("Real Artist \u2013 Song One") || anna.contains(QString::fromUtf8("Real Artist \u2013 Song One").toUtf8()));
        QVERIFY(anna.contains("We have it"));
        QVERIFY(anna.contains("http-equiv=\"refresh\"")); // something is still open: the page looks again by itself
        QVERIFY(!anna.contains("Song Two"));            // other guests' wishes are not shown
        const auto ben = endpoint.handle("GET", "/", {}, "ben", "de").body;
        QVERIFY(ben.contains("Song Two") && ben.contains("Wurde gespielt"));
        QVERIFY(ben.contains("Real Artist")); // the shared wish counts for him too
        // Nothing for a stranger, and no refresh without open wishes.
        QVERIFY(!endpoint.handle("GET", "/", {}, "zed", "en").body.contains("Your requests"));
        QVERIFY(!endpoint.handle("GET", "/", {}, "zed", "en").body.contains("refresh"));
        // At most five per guest, and what the guest typed is always escaped.
        QVERIFY(endpoint.handle("GET", "/", {}, "cara", "en").body.count("class=\"w ") <= 5);
        QVERIFY(!endpoint.handle("GET", "/", {}, "cara", "en").body.contains("<b>Many</b>"));
        QVERIFY(endpoint.handle("GET", "/", {}, "cara", "en").body.contains("&lt;b&gt;Many&lt;/b&gt;"));
        // Right after sending, the page looks once more so the new wish appears.
        QVERIFY(endpoint.handle("GET", "/?ok=1", {}, "zed", "en").body.contains("content=\"2;url=/\""));
    }

    void libraryModeTellsGuestsAtOnce()
    {
        const auto index = SongIndex::build({{"t1", "Dangerous", "David Guetta"}, {"t2", "Titanium", "David Guetta"},
                                             {"t3", "Dangerous", "Michael Jackson"}, {"t4", "Halo", "Beyonc\u00e9"}});
        qint64 now = 1'000'000;
        QStringList got;
        SongRequestEndpoint endpoint([&](const QString& t, const QString& n, const QString& c, const QString& id) {
            got << t + "|" + n + "|" + c + "|" + id;
        }, [&] { return now; });
        endpoint.setMode(SongRequestEndpoint::Mode::LibraryOnly);
        endpoint.setIndexProvider([&] { return index; });

        // Clearly a song we have: taken under its real name, with the track attached, answered on the spot.
        auto found = endpoint.handle("POST", "/request", "text=guetta+dangeros&name=Max", "g1", "en");
        QCOMPARE(found.status, 200);
        QVERIFY(found.body.contains("We have it: David Guetta"));
        QCOMPARE(got, QStringList{QString::fromUtf8("David Guetta \u2013 Dangerous|Max|g1|t1")});

        // A song we do not have: told so, nothing is taken, and the guest may try again at once.
        auto missing = endpoint.handle("POST", "/request", "text=metallica+one", "g2", "de");
        QVERIFY(missing.body.contains("nicht"));
        QCOMPARE(got.size(), 1);
        now += SongRequestEndpoint::kMinLookupIntervalMs + 1;
        QCOMPARE(endpoint.handle("POST", "/request", "text=metallica+one", "g2").status, 200);
        QCOMPARE(endpoint.handle("POST", "/request", "text=metallica+two", "g2").location, QByteArray("/?wait=1")); // searching is limited

        // Not sure: the guest is offered the candidates as one-tap buttons.
        now += SongRequestEndpoint::kMinLookupIntervalMs + 1;
        auto maybe = endpoint.handle("POST", "/request", "text=david+guetta", "g3", "en");
        QVERIFY(maybe.body.contains("Did you mean"));
        QVERIFY(maybe.body.contains("name=\"pick\" value=\"t1\"") || maybe.body.contains("name=\"pick\" value=\"t2\""));
        // Tapping one sends its id; an id that is not in the library is refused.
        QVERIFY(endpoint.handle("POST", "/request", "pick=t2&name=Eva", "g3").body.contains("We have it"));
        QCOMPARE(got.last(), QString::fromUtf8("David Guetta \u2013 Titanium|Eva|g3|t2"));
        now += SongRequestEndpoint::kMinIntervalMs + 1;
        QCOMPARE(endpoint.handle("POST", "/request", "pick=<script>", "g4").location, QByteArray("/?bad=1"));
        QCOMPARE(got.size(), 2);

        // Without a library (not read yet) the page takes wishes as typed instead of refusing everything.
        SongRequestEndpoint empty([&](const QString& t, const QString&, const QString&, const QString&) { got << t; }, [&] { return now; });
        empty.setMode(SongRequestEndpoint::Mode::LibraryOnly);
        empty.setIndexProvider([] { return std::shared_ptr<const SongIndex>(); });
        QCOMPARE(empty.handle("POST", "/request", "text=Some+Song", "x").location, QByteArray("/?ok=1"));
    }

    void wishesAreMatchedWithTheLibrary()
    {
        const auto index = SongIndex::build({{"t1", "Dangerous", "David Guetta"}, {"t2", "Titanium", "David Guetta"},
                                             {"t3", "Dangerous", "Michael Jackson"}});
        SongRequestStore store;
        qint64 now = 0;
        store.setClock([&] { return now += 30'000; });
        const auto add = [&](const QString& text, const QString& trackId = {}) {
            const auto r = store.submit(text, "", QString("c%1").arg(now));
            if (r == SongRequestStore::Result::Accepted)
                SongRequestMatching::matchWish(store, *index, store.lastAcceptedId(), text, trackId);
            return store.rowCount() - 1;
        };
        const auto status = [&](int row) { return store.data(store.index(row), SongRequestStore::StatusRole).toString(); };
        const auto suggestion = [&](int row) { return store.data(store.index(row), SongRequestStore::SuggestionRole).toString(); };

        const int found = add("gueta dangerous");
        QCOMPARE(status(found), QString("available"));
        QCOMPARE(store.matchedTrackIdAt(found), QString("t1"));
        QCOMPARE(suggestion(found), QString::fromUtf8("David Guetta \u2013 Dangerous"));

        const int unknown = add("metallica enter sandman");
        QCOMPARE(status(unknown), QString("missing"));

        const int unsure = add("david guetta");
        QCOMPARE(status(unsure), QString("pending"));
        QVERIFY(!suggestion(unsure).isEmpty());
        SongRequestMatching::acceptSuggestion(store, *index, store.data(store.index(unsure), SongRequestStore::IdRole).toInt());
        QCOMPARE(status(unsure), QString("available"));

        // A wish that came with its track (library mode) is settled without searching.
        const int direct = add("whatever text", "t3");
        QCOMPARE(status(direct), QString("available"));
        QCOMPARE(store.matchedTrackIdAt(direct), QString("t3"));

        // The DJ's own decision survives a new look-up; undecided wishes follow the new library.
        store.setStatus(store.data(store.index(unknown), SongRequestStore::IdRole).toInt(), 4); // dismissed by hand
        const auto bigger = SongIndex::build({{"t1", "Dangerous", "David Guetta"}, {"t9", "Enter Sandman", "Metallica"}});
        const int other = add("something nobody has");
        QCOMPARE(status(other), QString("missing"));
        SongRequestMatching::rematchOpen(store, *bigger);
        QCOMPARE(status(unknown), QString("dismissed"));
        QCOMPARE(status(other), QString("missing"));
    }

    void serverAnswersOverTheNetworkAndStaysStrict()
    {
        SongRequestServer server;
        QSignalSpy wishes(&server, &SongRequestServer::wishReceived);
        const quint16 port = freePort();
        QString error;
        QVERIFY2(server.start(port, &error), qPrintable(error));
        QVERIFY(server.running());

        const auto page = exchange(port, "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
        QVERIFY(page.startsWith("HTTP/1.1 200"));
        QVERIFY(page.contains("Content-Security-Policy"));

        const QByteArray body = "text=Test+Song&name=Eva";
        const auto sent = exchange(port, "POST /request HTTP/1.1\r\nHost: x\r\nContent-Length: "
                                         + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QVERIFY(sent.startsWith("HTTP/1.1 303"));
        QTRY_COMPARE_WITH_TIMEOUT(wishes.count(), 1, 3000);
        QCOMPARE(wishes.first().at(0).toString(), QString("Test Song"));
        QCOMPARE(wishes.first().at(1).toString(), QString("Eva"));

        QVERIFY(exchange(port, QByteArray("GET / HTTP/1.1\r\nX: ") + QByteArray(9000, 'a') + "\r\n\r\n").startsWith("HTTP/1.1 431"));
        QVERIFY(exchange(port, "POST /request HTTP/1.1\r\nContent-Length: 99999\r\n\r\n").startsWith("HTTP/1.1 413"));
        QVERIFY(exchange(port, "POST /request HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n").startsWith("HTTP/1.1 501"));
        QVERIFY(exchange(port, "garbage\r\n\r\n").startsWith("HTTP/1.1 400"));

        // A client that says nothing is cut off after a few seconds instead of holding a slot forever.
        QElapsedTimer timer;
        timer.start();
        QTcpSocket idle;
        idle.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(idle.waitForConnected(2000));
        QVERIFY(idle.waitForDisconnected(8000));
        QVERIFY(timer.elapsed() < 7500);
        server.stop();
        QVERIFY(!server.running());
        QVERIFY(exchange(port, "GET / HTTP/1.1\r\n\r\n", 500) == "no connection");
    }

    void serverFlooded()
    {
        SongRequestServer server;
        const quint16 port = freePort();
        QVERIFY(server.start(port));
        QList<QTcpSocket*> sockets;
        for (int i = 0; i < 60; ++i) {
            auto* s = new QTcpSocket;
            s->connectToHost(QHostAddress::LocalHost, port);
            sockets << s;
        }
        QTest::qWait(300);
        // Still answers after a flood of silent connections is dropped.
        qDeleteAll(sockets);
        QVERIFY(exchange(port, "GET / HTTP/1.1\r\n\r\n").startsWith("HTTP/1.1 200"));
        server.stop();
    }

    void portInUseIsReported()
    {
        QTcpServer taken;
        QVERIFY(taken.listen(QHostAddress::Any, 0));
        SongRequestServer server;
        QString error;
        QVERIFY(!server.start(taken.serverPort(), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!server.running());
    }
};

QTEST_MAIN(SongRequestTests)
#include "song_request_tests.moc"
