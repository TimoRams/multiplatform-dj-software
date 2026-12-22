#include <QtTest>
#include <QStandardPaths>
#include <QUdpSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>

#include "link/brock/BrockLinkLogic.h"
#include "link/brock/BrockLinkManager.h"
#include "link/brock/BrockLinkProtocol.h"
#include "link/brock/BrockLinkSecurity.h"
#include "link/brock/BrockLinkTransfer.h"

using namespace brocklink;

namespace {
Member member(qint64 start, ManualRole role = ManualRole::Auto, int base = -1, QList<int> owned = {})
{
    Member m;
    m.instance = QUuid::createUuid();
    m.startMs = start;
    m.manualRole = role;
    m.manualSlotBase = base;
    m.deckSlots = owned;
    return m;
}
}

class BrockLinkTests : public QObject
{
    Q_OBJECT
private slots:
    void helloRoundTrip()
    {
        Hello h;
        h.instance = QUuid::createUuid();
        h.startMs = 1234;
        h.name = "laptop #ab12";
        h.manualRole = ManualRole::Master;
        h.manualSlotBase = 2;
        h.deckSlots = {2, 3};
        const auto data = encode(h);
        QCOMPARE(*peekType(data), MessageType::Hello);
        const auto back = decodeHello(data);
        QVERIFY(back);
        QCOMPARE(back->instance, h.instance);
        QCOMPARE(back->name, h.name);
        QCOMPARE(back->manualRole, ManualRole::Master);
        QCOMPARE(back->manualSlotBase, qint8(2));
        QCOMPARE(back->deckSlots, h.deckSlots);
    }

    void stateRoundTripAndGarbage()
    {
        DeckState s;
        s.instance = QUuid::createUuid();
        s.slot = 1; s.hasTrack = true; s.playing = true;
        s.positionSec = 61.25; s.trackBpm = 128; s.tempoRatio = 1.04;
        s.downbeatSec = 60.0; s.downbeatBar = 33; s.title = "Track";
        const auto back = decodeState(encode(s));
        QVERIFY(back);
        QCOMPARE(back->positionSec, 61.25);
        QCOMPARE(back->downbeatBar, 33);
        QVERIFY(back->playing && back->hasTrack);
        QVERIFY(!decodeState(QByteArray("garbage")));
        QVERIFY(!peekType(QByteArray()));
        s.slot = 9;
        QVERIFY(!decodeState(encode(s))); // slot out of range
    }

    void aloneTwoDeckIsAB()
    {
        QCOMPARE(assignSlots(member(100), {}, 2), (QList<int>{0, 1}));
    }

    void twoTwoDeckPlayersInterleave()
    {
        const auto first = member(100, ManualRole::Auto, -1, {0, 2});
        const auto second = member(200, ManualRole::Auto, -1, {1, 3});
        QCOMPARE(assignSlots(first, {second}, 2), (QList<int>{0, 2}));
        QCOMPARE(assignSlots(second, {first}, 2), (QList<int>{1, 3}));
    }

    void singleNextToTwoDeckTakesB()
    {
        const auto twoDeck = member(100, ManualRole::Auto, -1, {0, 2});
        const auto single = member(200, ManualRole::Auto, -1, {1});
        QCOMPARE(assignSlots(single, {twoDeck}, 1), (QList<int>{1}));
        QCOMPARE(assignSlots(twoDeck, {single}, 2), (QList<int>{0, 2}));
    }

    void singlePlayersAndManualChoice()
    {
        QCOMPARE(assignSlots(member(100), {}, 1), (QList<int>{0}));
        const auto first = member(100, ManualRole::Auto, -1, {0});
        QCOMPARE(assignSlots(member(200), {first}, 1), (QList<int>{1}));
        QCOMPARE(assignSlots(member(200, ManualRole::Auto, 3), {first}, 1), (QList<int>{3}));
        // A manual choice outranks an older automatic instance.
        const auto manual = member(300, ManualRole::Auto, 0);
        QCOMPARE(assignSlots(manual, {first}, 1), (QList<int>{0}));
        auto manualPeer = manual; manualPeer.deckSlots = {0};
        QCOMPARE(assignSlots(first, {manualPeer}, 1), (QList<int>{1}));
    }

    void fourDecksTakeEverything()
    {
        QCOMPARE(assignSlots(member(100), {}, 4), (QList<int>{0, 1, 2, 3}));
    }

    void masterElection()
    {
        const auto a = member(100);
        const auto b = member(200);
        QCOMPARE(electMaster(a, {b}), a.instance);
        QCOMPARE(electMaster(b, {a}), a.instance);
        const auto manualMaster = member(300, ManualRole::Master);
        QCOMPARE(electMaster(a, {b, manualMaster}), manualMaster.instance);
        const auto client = member(50, ManualRole::Client);
        QCOMPARE(electMaster(client, {a}), a.instance); // clients never lead
        QVERIFY(electMaster(client, {}).isNull());
    }

    void instancesFindEachOtherOnOneMachine()
    {
        BrockLinkManager a;
        QVERIFY(!a.enabled());
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30); // b starts later, so a is the older instance
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QVERIFY(b.enabled());
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 1, 4000);
        QCOMPARE(a.role(), QString("master"));
        QCOMPARE(b.role(), QString("client"));
        QCOMPARE(a.localSlots(), (QVariantList{0, 2}));
        QCOMPARE(b.localSlots(), (QVariantList{1, 3}));

        // Shared deck state arrives and extrapolates while playing.
        a.setStateProvider([](int i) -> std::optional<DeckState> {
            if (i != 0) return std::nullopt;
            DeckState s; s.hasTrack = true; s.playing = true; s.positionSec = 10.0;
            s.trackBpm = 126; s.tempoRatio = 1.0; s.title = "Remote";
            return s;
        });
        QTRY_COMPARE_WITH_TIMEOUT(b.remoteDecks().size(), 1, 4000);
        const auto entry = b.remoteDecks().first().toMap();
        QCOMPARE(entry.value("name").toString(), QString("A"));
        auto* deck = qobject_cast<BrockLinkRemoteDeck*>(entry.value("deck").value<QObject*>());
        QVERIFY(deck);
        QCOMPARE(deck->title(), QString("Remote"));
        QVERIFY(deck->positionNow() >= 10.0);

        // Manual override: B becomes master.
        b.setManualRole("master");
        QTRY_COMPARE_WITH_TIMEOUT(b.role(), QString("master"), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(a.role(), QString("client"), 4000);

        // Peer disappears.
        b.setEnabled(false);
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 0, 6000);
        // Without its peer a keeps running as player A/C instead of renumbering.
        QCOMPARE(a.localSlots(), (QVariantList{0, 2}));
    }

    void commandRoundTripAndLoadBetweenInstances()
    {
        Command c;
        c.sender = QUuid::createUuid(); c.target = QUuid::createUuid();
        c.slot = 2; c.kind = CommandKind::LoadTrack; c.text = "/music/a.mp3";
        const auto back = decodeCommand(encode(c));
        QVERIFY(back);
        QCOMPARE(back->slot, quint8(2));
        QCOMPARE(back->text, c.text);
        c.slot = 9;
        QVERIFY(!decodeCommand(encode(c)));

        QTemporaryDir dir;
        QFile file(dir.filePath("song.mp3"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x"); file.close();

        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 1, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(b.localSlots() == (QVariantList{1, 3}) && a.localSlots() == (QVariantList{0, 2}), 4000);

        QSignalSpy loads(&b, &BrockLinkManager::loadRequested);
        QSignalSpy results(&a, &BrockLinkManager::remoteLoadResult);
        a.sendLoad(b.instanceId().toString(QUuid::WithoutBraces), 3, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(loads.count(), 1, 3000);
        QCOMPARE(loads.first().at(0).toInt(), 1); // slot D is b's second deck
        QCOMPARE(loads.first().at(1).toString(), file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, 3000);
        QVERIFY(results.first().at(0).toBool());

        // Missing file, foreign slot and refused loads are answered, not loaded.
        a.sendLoad(b.instanceId().toString(QUuid::WithoutBraces), 3, "/no/such/file.mp3");
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 2, 3000);
        QVERIFY(!results.last().at(0).toBool());
        a.sendLoad(b.instanceId().toString(QUuid::WithoutBraces), 0, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 3, 3000);
        QVERIFY(!results.last().at(0).toBool());
        b.setAcceptRemoteLoads(false);
        a.sendLoad(b.instanceId().toString(QUuid::WithoutBraces), 3, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 4, 3000);
        QVERIFY(!results.last().at(0).toBool());
        QCOMPARE(loads.count(), 1);
        // A deck that is playing is never replaced.
        b.setAcceptRemoteLoads(true);
        b.setStateProvider([](int) -> std::optional<DeckState> { DeckState s; s.playing = true; return s; });
        a.sendLoad(b.instanceId().toString(QUuid::WithoutBraces), 3, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 5, 3000);
        QVERIFY(!results.last().at(0).toBool());
        QCOMPARE(loads.count(), 1);
    }

    void libraryOfAPeerCanBeBrowsedAndFetched()
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir dir;
        QFile file(dir.filePath("browse-me.mp3"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray payload(200000, 'q');
        file.write(payload); file.close();

        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        a.setCatalogProvider([&] {
            QVariantMap row{{"id", "1"}, {"title", "Browse me"}, {"artist", "Tester"}, {"bpm", 128.0},
                            {"path", file.fileName()}};
            QVariantMap noFile{{"id", "2"}, {"title", "No audio"}, {"path", dir.filePath("notes.txt")}};
            return QVariantList{row, noFile};
        });
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        // a advertises that its library can be browsed.
        QTRY_VERIFY_WITH_TIMEOUT(b.peers().value(0).toMap().value("sharesLibrary").toBool(), 3000);

        const QString aId = a.instanceId().toString(QUuid::WithoutBraces);
        QSignalSpy catalog(&b, &BrockLinkManager::peerCatalogReady);
        b.requestCatalog(aId);
        QTRY_COMPARE_WITH_TIMEOUT(catalog.count(), 1, 6000);
        const auto rows = catalog.first().at(2).toList();
        QCOMPARE(rows.size(), 1); // only audio files are listed
        QCOMPARE(rows.first().toMap().value("title").toString(), QString("Browse me"));

        // Asking again for an unchanged library transfers nothing.
        QSignalSpy unchanged(&b, &BrockLinkManager::peerCatalogUnchanged);
        b.requestCatalog(aId);
        QTRY_COMPARE_WITH_TIMEOUT(unchanged.count(), 1, 6000);
        QCOMPARE(catalog.count(), 1);
        // A changed library is sent again.
        a.setCatalogProvider([&] {
            return QVariantList{QVariantMap{{"id", "1"}, {"title", "Browse me"}, {"path", file.fileName()}},
                                QVariantMap{{"id", "3"}, {"title", "Second"}, {"path", file.fileName()}}};
        });
        b.requestCatalog(aId);
        QTRY_COMPARE_WITH_TIMEOUT(catalog.count(), 2, 6000);
        QCOMPARE(catalog.last().at(2).toList().size(), 2);

        QSignalSpy fetched(&b, &BrockLinkManager::peerTrackFetched);
        QSignalSpy failed(&b, &BrockLinkManager::peerTrackFailed);
        b.requestTrackFile(aId, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(fetched.count(), 1, 8000);
        QFile got(fetched.first().at(2).toString());
        QVERIFY(got.open(QIODevice::ReadOnly));
        QCOMPARE(got.readAll(), payload);
        got.close();
        QFile::remove(got.fileName());

        // The analysis of a catalog file can be fetched too, so it need not be analysed again.
        a.setAnalysisProvider([](const QString&) {
            return QVariantMap{{"bpm", 128.0}, {"beats", QVariantList{QVariantMap{{"positionSec", 0.5}, {"beatInBar", 1}}}}};
        });
        QSignalSpy analysis(&b, &BrockLinkManager::peerAnalysisReady);
        b.requestTrackAnalysis(aId, file.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(analysis.count(), 1, 6000);
        QCOMPARE(analysis.first().at(2).toMap().value("bpm").toDouble(), 128.0);
        QCOMPARE(analysis.first().at(2).toMap().value("beats").toList().size(), 1);
        QSignalSpy noAnalysis(&b, &BrockLinkManager::peerAnalysisFailed);
        b.requestTrackAnalysis(aId, "/etc/hostname");
        QTRY_COMPARE_WITH_TIMEOUT(noAnalysis.count(), 1, 4000);

        // A computer without audio asks which file a deck has loaded, then fetches it.
        a.setDeckPathProvider([&](int engine) { return engine == 0 ? file.fileName() : QString(); });
        QSignalSpy deckPath(&b, &BrockLinkManager::peerDeckPath);
        QSignalSpy deckPathFailed(&b, &BrockLinkManager::peerDeckPathFailed);
        b.requestDeckPath(aId, 0);
        QTRY_COMPARE_WITH_TIMEOUT(deckPath.count(), 1, 4000);
        QCOMPARE(deckPath.first().at(2).toString(), file.fileName());
        b.requestDeckPath(aId, 2); // the second deck of a has nothing loaded
        QTRY_COMPARE_WITH_TIMEOUT(deckPathFailed.count(), 1, 4000);

        // Only files of the library are served: a path outside the catalog is refused.
        b.requestTrackFile(aId, "/etc/hostname");
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 4000);

        // Switching sharing off refuses further requests.
        a.setShareLibrary(false);
        QSignalSpy refused(&b, &BrockLinkManager::peerCatalogFailed);
        b.requestCatalog(aId);
        QTRY_COMPARE_WITH_TIMEOUT(refused.count(), 1, 4000);
    }

    void globalControlRoundTrips()
    {
        Control c;
        c.sender = QUuid::createUuid();
        c.target = QUuid::createUuid();
        c.slot = kGlobalControlSlot;
        c.suffix = "crossfader";
        c.value = 0.5f;
        c.seq = 7;
        const auto back = decodeControl(encode(c));
        QVERIFY(back);
        QCOMPARE(back->slot, kGlobalControlSlot);
        QCOMPARE(back->suffix, QString("crossfader"));
        c.slot = 9;
        QVERIFY(!decodeControl(encode(c)));
    }

    void controlAndGoodbyeRoundTrip()
    {
        Control c;
        c.sender = QUuid::createUuid(); c.target = QUuid::createUuid();
        c.slot = 3; c.suffix = "vol"; c.value = 0.625f; c.method = 1; c.jog = true; c.seq = 7;
        const auto back = decodeControl(encode(c));
        QVERIFY(back);
        QCOMPARE(back->suffix, QString("vol"));
        QCOMPARE(back->value, 0.625f);
        QVERIFY(back->jog);
        QCOMPARE(back->method, quint8(1));
        c.value = std::numeric_limits<float>::quiet_NaN();
        QVERIFY(!decodeControl(encode(c)));
        const QUuid id = QUuid::createUuid();
        QCOMPARE(*decodeGoodbye(encodeGoodbye(id)), id);
        QVERIFY(!decodeGoodbye(QByteArray("xx")));
    }

    void fileTransferOverTcp()
    {
        QTemporaryDir dir;
        QByteArray payload(3 * 1024 * 1024 + 123, 'x');
        for (int i = 0; i < payload.size(); i += 97)
            payload[i] = char(i & 0xff);
        QFile src(dir.filePath("source.mp3"));
        QVERIFY(src.open(QIODevice::WriteOnly));
        src.write(payload); src.close();

        BrockLinkTransfer sender, receiver;
        quint16 port = 0; quint64 token = 0; qint64 size = 0;
        QVERIFY(sender.offer(src.fileName(), port, token, size));
        QCOMPARE(size, qint64(payload.size()));
        QSignalSpy done(&receiver, &BrockLinkTransfer::downloadFinished);
        const QString out = dir.filePath("out/received.mp3");
        receiver.download(QHostAddress::LocalHost, port, token, size, out);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QVERIFY2(done.first().at(0).toBool(), qPrintable(done.first().at(2).toString()));
        QFile got(out);
        QVERIFY(got.open(QIODevice::ReadOnly));
        QCOMPARE(got.readAll(), payload);
        QVERIFY(!QFileInfo::exists(out + ".part"));

        // The token is one-shot, and a wrong token gets nothing.
        QSignalSpy again(&receiver, &BrockLinkTransfer::downloadFinished);
        receiver.download(QHostAddress::LocalHost, port, token, size, dir.filePath("out/second.mp3"));
        QTRY_COMPARE_WITH_TIMEOUT(again.count(), 1, 10000);
        QVERIFY(!again.first().at(0).toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("out/second.mp3")));
    }

    void peerLossKeepsSlotsAndWarns()
    {
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        auto b = std::make_unique<BrockLinkManager>();
        b->joinGroup(a.pairingCode());
        b->setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(b->localSlots() == (QVariantList{1, 3}), 4000);
        QVERIFY(b->warning().isEmpty());

        // Clean shutdown of a: goodbye, no warning, b stays player B/D.
        a.setEnabled(false);
        QTRY_COMPARE_WITH_TIMEOUT(b->peerCount(), 0, 3000);
        QVERIFY(b->warning().isEmpty());
        QCOMPARE(b->localSlots(), (QVariantList{1, 3}));
    }

    void leavingWhilePlayingRaisesTheAlarm()
    {
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        // b has something playing and a says a polite goodbye: b must notice.
        b.setStateProvider([](int) -> std::optional<DeckState> { DeckState s; s.playing = true; s.hasTrack = true; return s; });
        QVERIFY(b.warning().isEmpty());
        a.setEnabled(false);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 0, 3000);
        QVERIFY(!b.warning().isEmpty());
        b.dismissWarning();
        QVERIFY(b.warning().isEmpty());
    }

    void controlParametersAreRoutedBySlot()
    {
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(b.localSlots() == (QVariantList{1, 3}) && a.localSlots() == (QVariantList{0, 2})
                                 && a.peerCount() == 1 && b.peerCount() == 1, 4000);

        // Scope "local": nothing is touched.
        auto r = a.routeParameter("deckB_vol", 0.5f, 0, false);
        QVERIFY(!r.forwarded);
        QCOMPARE(r.localParamId, QString("deckB_vol"));

        // Scope "all": a's controller deck C is a's own second deck (engine B);
        // deck B belongs to peer b and is forwarded.
        a.setControlScope("all");
        r = a.routeParameter("deckC_eqLow", 0.25f, 0, false);
        QVERIFY(!r.forwarded);
        QCOMPARE(r.localParamId, QString("deckB_eqLow"));
        r = a.routeParameter("crossfader", 0.5f, 0, false);
        QVERIFY(!r.forwarded);
        QCOMPARE(r.localParamId, QString("crossfader"));

        QSignalSpy got(&b, &BrockLinkManager::remoteParameter);
        r = a.routeParameter("deckB_cue", 1.0f, 1, false);
        QVERIFY(r.forwarded);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 1, 3000);
        QCOMPARE(got.first().at(0).toString(), QString("deckA_cue")); // slot B = b's first deck
        QCOMPARE(got.first().at(1).toFloat(), 1.0f);

        // Deck D is b's second deck -> engine B on b.
        a.routeParameter("deckD_vol", 0.75f, 0, false);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 2, 3000);
        QCOMPARE(got.last().at(0).toString(), QString("deckB_vol"));

        // A held button is released when its sender goes away.
        a.setEnabled(false);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 3, 3000);
        QCOMPARE(got.last().at(0).toString(), QString("deckA_cue"));
        QCOMPARE(got.last().at(1).toFloat(), 0.0f);

        // Receiving can be switched off.
        a.setEnabled(true);
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
        b.setAcceptRemoteControl(false);
        const int before = got.count();
        a.routeParameter("deckB_vol", 0.1f, 0, false);
        QTest::qWait(300);
        QCOMPARE(got.count(), before);
    }

    void downloadTriesTheNextAddress()
    {
        QTemporaryDir dir;
        QFile src(dir.filePath("source.mp3"));
        QVERIFY(src.open(QIODevice::WriteOnly));
        src.write(QByteArray(100000, 'z')); src.close();
        BrockLinkTransfer sender, receiver;
        receiver.setConnectTimeoutMs(300);
        quint16 port = 0; quint64 token = 0; qint64 size = 0;
        QVERIFY(sender.offer(src.fileName(), port, token, size));
        QSignalSpy done(&receiver, &BrockLinkTransfer::downloadFinished);
        // The first address is not reachable (documentation range), the second one is.
        receiver.download({QHostAddress("192.0.2.77"), QHostAddress::LocalHost}, port, token, size,
                          dir.filePath("out/got.mp3"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 8000);
        QVERIFY2(done.first().at(0).toBool(), qPrintable(done.first().at(2).toString()));
        QCOMPARE(QFileInfo(dir.filePath("out/got.mp3")).size(), size);
    }

    void stalledDownloadIsGivenUp()
    {
        QTemporaryDir dir;
        // A sender that takes the token, sends a little and then says nothing.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
            auto* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                socket->readAll();
                socket->write(QByteArray(1000, 'a'));
            });
        });
        BrockLinkTransfer receiver;
        receiver.setStallTimeoutMs(600);
        QSignalSpy done(&receiver, &BrockLinkTransfer::downloadFinished);
        receiver.download(QHostAddress::LocalHost, server.serverPort(), 42, 1000000, dir.filePath("out/never.mp3"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
        QVERIFY(!done.first().at(0).toBool());
        QVERIFY(!receiver.downloading());
        QVERIFY(!QFileInfo::exists(dir.filePath("out/never.mp3.part")));
    }

    void catalogIsAskedForOnlyOnce()
    {
        QStandardPaths::setTestModeEnabled(true);
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        int built = 0;
        a.setCatalogProvider([&built] { ++built; return QVariantList{}; });
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        const QString aId = a.instanceId().toString(QUuid::WithoutBraces);
        b.requestCatalog(aId);
        b.requestCatalog(aId);
        b.requestCatalog(aId);
        QTest::qWait(1500);
        QCOMPARE(built, 1);
    }

    void loadToSlotReachesTheOwner()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("slot.mp3"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x"); file.close();
        BrockLinkManager audio;
        audio.setEnabled(true);
        if (!audio.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager pad;
        pad.setLinkMode("remote");
        pad.joinGroup(audio.pairingCode());
        pad.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(audio.peerCount() == 1 && pad.peerCount() == 1, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(audio.localSlots(), (QVariantList{0, 1}), 3000);
        QSignalSpy loads(&audio, &BrockLinkManager::loadRequested);
        QVERIFY(pad.sendLoadToSlot(1, file.fileName()));
        QTRY_COMPARE_WITH_TIMEOUT(loads.count(), 1, 4000);
        QCOMPARE(loads.first().at(0).toInt(), 1);
        // Nobody plays slot D: the silent computer says so and never loads it into its own deck.
        QVERIFY(pad.sendLoadToSlot(3, file.fileName()));
        QVERIFY(pad.status().contains("No computer plays player D"));
        QCOMPARE(loads.count(), 1);
    }

    void tracksForTwoDecksWaitForEachOther()
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir dir;
        QStringList files;
        for (const char* name : {"one.mp3", "two.mp3"}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(300000, 'k')); file.close();
            files << file.fileName();
        }
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(b.localSlots() == (QVariantList{1, 3}), 4000);
        QSignalSpy loads(&b, &BrockLinkManager::loadRequested);
        QSignalSpy analysed(&b, &BrockLinkManager::loadWithAnalysisRequested);
        QSignalSpy results(&a, &BrockLinkManager::remoteLoadResult);
        const QString bId = b.instanceId().toString(QUuid::WithoutBraces);
        // The sender's analysis travels with the track, so the receiver does not analyse it again.
        a.setAnalysisProvider([](const QString&) {
            return QVariantMap{{"bpm", 126.0}, {"beats", QVariantList{QVariantMap{{"positionSec", 0.25}, {"beatInBar", 1}}}}};
        });
        // Announced paths that do not exist on b: both files travel over the network, back to back.
        a.sendLoadAnnounced(bId, 1, files[0], "/elsewhere/one.mp3");
        a.sendLoadAnnounced(bId, 3, files[1], "/elsewhere/two.mp3");
        QTRY_COMPARE_WITH_TIMEOUT(analysed.count(), 2, 12000);
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 2, 5000);
        QVERIFY(results.at(0).at(0).toBool() && results.at(1).at(0).toBool());
        QCOMPARE(loads.count(), 0);
        QCOMPARE(analysed.first().at(2).toMap().value("bpm").toDouble(), 126.0);
        QCOMPARE(analysed.first().at(4).toString(), QString("/elsewhere/one.mp3"));

        // Without an analysis on the sender the file still loads, plainly.
        a.setAnalysisProvider({});
        a.sendLoadAnnounced(bId, 1, files[0], "/elsewhere/one.mp3");
        QTRY_COMPARE_WITH_TIMEOUT(loads.count(), 1, 12000);
    }

    void trackIsFetchedWhenPathDiffers()
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir dir;
        QFile file(dir.filePath("fetch-me.mp3"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray payload(300000, 'z');
        file.write(payload); file.close();

        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1
                                 && b.localSlots() == (QVariantList{1, 3}), 4000);

        QSignalSpy loads(&b, &BrockLinkManager::loadRequested);
        QSignalSpy results(&a, &BrockLinkManager::remoteLoadResult);
        // The announced path does not exist on b, so b must fetch the file from a.
        a.sendLoadAnnounced(b.instanceId().toString(QUuid::WithoutBraces), 3, file.fileName(),
                            "/does/not/exist/on/peer/fetch-me.mp3");
        QTRY_COMPARE_WITH_TIMEOUT(loads.count(), 1, 8000);
        const QString received = loads.first().at(1).toString();
        QVERIFY(received != file.fileName());
        QVERIFY(received.contains("BrockLink"));
        QFile got(received);
        QVERIFY(got.open(QIODevice::ReadOnly));
        QCOMPARE(got.readAll(), payload);
        QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, 3000);
        QVERIFY(results.first().at(0).toBool());
        QVERIFY(b.transferText().isEmpty());

        // Same file again is served from the cache.
        a.sendLoadAnnounced(b.instanceId().toString(QUuid::WithoutBraces), 3, file.fileName(),
                            "/does/not/exist/on/peer/fetch-me.mp3");
        QTRY_COMPARE_WITH_TIMEOUT(loads.count(), 2, 8000);
        QCOMPARE(loads.last().at(1).toString(), received);
        QFile::remove(received);
    }

    void silentPeerWarnsAndSlotsStay()
    {
        BrockLinkManager me;
        me.setEnabled(true);
        if (!me.enabled())
            QSKIP("multicast unavailable in this environment");
        QUdpSocket fake;
        Hello hello;
        hello.instance = QUuid::createUuid();
        hello.startMs = 1; // older than me, so it keeps A and C
        hello.name = "ghost";
        hello.deckSlots = {0, 2};
        const auto key = GroupKey::fromCode(me.pairingCode());
        quint64 counter = 1;
        const auto sendHello = [&] {
            fake.writeDatagram(seal(key, hello.instance, counter++, encode(hello)), QHostAddress(kGroup), kPort);
        };
        sendHello();
        QTRY_VERIFY_WITH_TIMEOUT((sendHello(), me.peerCount() == 1), 4000);
        QTRY_VERIFY_WITH_TIMEOUT(me.localSlots() == (QVariantList{1, 3}), 3000);
        QVERIFY(me.warning().isEmpty());

        // The ghost stops talking without a goodbye.
        QTRY_COMPARE_WITH_TIMEOUT(me.peerCount(), 0, 8000);
        QVERIFY(me.warning().contains("ghost"));
        QVERIFY(me.warning().contains("B/D"));
        QCOMPARE(me.localSlots(), (QVariantList{1, 3}));

        // It comes back: the warning clears by itself.
        sendHello();
        QTRY_VERIFY_WITH_TIMEOUT(me.warning().isEmpty(), 4000);

        // Dismissing works too.
        QTRY_COMPARE_WITH_TIMEOUT(me.peerCount(), 0, 8000);
        QVERIFY(!me.warning().isEmpty());
        me.dismissWarning();
        QVERIFY(me.warning().isEmpty());
    }

    void controllerOnlyDrivesTheAudioInstance()
    {
        QCOMPARE(assignSlots(member(100), {}, 0), (QList<int>{}));

        BrockLinkManager audio;
        audio.setEnabled(true);
        if (!audio.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager pad; // the computer with the controller
        pad.setLinkMode("remote");
        pad.joinGroup(audio.pairingCode());
        pad.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(audio.peerCount() == 1 && pad.peerCount() == 1, 4000);
        // It takes no slots, so the audio computer keeps A and B and stays master.
        QCOMPARE(pad.localSlots(), (QVariantList{}));
        QTRY_COMPARE_WITH_TIMEOUT(audio.localSlots(), (QVariantList{0, 1}), 3000);
        QCOMPARE(audio.role(), QString("master"));
        QCOMPARE(pad.role(), QString("client"));
        pad.setManualRole("master"); // ignored while controller-only
        QTest::qWait(1200);
        QCOMPARE(audio.role(), QString("master"));

        // Every deck parameter goes to the audio computer, nothing stays local.
        QSignalSpy got(&audio, &BrockLinkManager::remoteParameter);
        auto r = pad.routeParameter("deckB_vol", 0.5f, 0, false);
        QVERIFY(r.forwarded);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 1, 3000);
        QCOMPARE(got.first().at(0).toString(), QString("deckB_vol"));
        // A deck nobody owns is dropped instead of touching local decks.
        r = pad.routeParameter("deckD_vol", 0.5f, 0, false);
        QVERIFY(r.forwarded);
        QTest::qWait(200);
        QCOMPARE(got.count(), 1);
        // Crossfader, master and the like are played by the audio computer, too.
        const int before = got.count();
        QVERIFY(pad.routeParameter("crossfader", 0.25f, 0, false).forwarded);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), before + 1, 3000);
        QCOMPARE(got.last().at(0).toString(), QString("crossfader"));
        QCOMPARE(got.last().at(1).toFloat(), 0.25f);
        // The audio computer keeps its own mixer parameters.
        QVERIFY(!audio.routeParameter("crossfader", 0.5f, 0, false).forwarded);
        // On-screen controls of the silent computer go the same way.
        QVERIFY(pad.forwardControl("deckA_play", 1.0, true));
        QVERIFY(!audio.forwardControl("deckA_play", 1.0, true));
        // Named deck actions (transport, cue, pads, loops) run on the deck of the audio computer.
        QSignalSpy action(&audio, &BrockLinkManager::remoteDeckAction);
        QVERIFY(pad.forwardDeckAction(1, "togglePlay", 0.0));
        QTRY_COMPARE_WITH_TIMEOUT(action.count(), 1, 3000);
        QCOMPARE(action.first().at(0).toInt(), 1);
        QCOMPARE(action.first().at(1).toString(), QString("togglePlay"));
        QVERIFY(!audio.forwardDeckAction(1, "togglePlay", 0.0)); // the audio computer plays itself
    }

    void remoteSeesAndDrivesTheMainComputer()
    {
        BrockLinkManager audio;
        audio.setLinkMode("main");
        audio.setShareLibrary(false); // the main device serves its decks regardless
        audio.setAcceptRemoteControl(false);
        audio.setEnabled(true);
        if (!audio.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager pad;
        pad.setLinkMode("remote");
        pad.joinGroup(audio.pairingCode());
        pad.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(audio.peerCount() == 1 && pad.peerCount() == 1, 4000);
        // The load targets are known from the hello alone, before any deck state arrives.
        QTRY_COMPARE_WITH_TIMEOUT(pad.playerTargets().size(), 2, 3000);
        QCOMPARE(pad.playerTargets().first().toMap().value("slot").toInt(), 0);
        QVERIFY(!pad.remoteDeckHasTrack(0));
        QVERIFY(!pad.remoteDeckPlaying(0));
        // Deck actions reach the main device even though it declined remote control as a setting.
        QSignalSpy action(&audio, &BrockLinkManager::remoteDeckAction);
        QVERIFY(pad.sendDeckAction(0, "togglePlay"));
        QTRY_COMPARE_WITH_TIMEOUT(action.count(), 1, 3000);
        QCOMPARE(action.first().at(1).toString(), QString("togglePlay"));
        // A player nobody plays is reported instead of being dropped silently.
        QVERIFY(pad.sendDeckAction(3, "togglePlay"));
        QTRY_VERIFY_WITH_TIMEOUT(pad.status().contains("No computer plays player D"), 2000);
    }

    void theWaveformOfARemoteDeckArrives()
    {
        QStandardPaths::setTestModeEnabled(true);
        BrockLinkManager audio;
        audio.setLinkMode("main");
        audio.setEnabled(true);
        if (!audio.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        const QByteArray overview = qCompress(QByteArray("BWV2") + QByteArray::fromHex("5802") + QByteArray::fromHex("02000000")
                                              + QByteArray(16, '\x40'));
        audio.setWaveformProvider([&](int engine) { return engine == 0 ? overview : QByteArray(); });
        audio.setStateProvider([](int i) -> std::optional<DeckState> {
            if (i != 0) return std::nullopt;
            DeckState s; s.hasTrack = true; s.title = "Song"; s.trackBpm = 120; s.tempoRatio = 1.0;
            return s;
        });
        BrockLinkManager pad;
        pad.setLinkMode("remote");
        pad.joinGroup(audio.pairingCode());
        pad.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(pad.remoteDecks().size() == 1, 5000);
        auto* deck = qobject_cast<BrockLinkRemoteDeck*>(pad.remoteDecks().first().toMap().value("deck").value<QObject*>());
        QVERIFY(deck);
        QVERIFY(!deck->hasWaveform());
        const QString id = audio.instanceId().toString(QUuid::WithoutBraces);
        pad.wantWaveform(id, 0);
        QTRY_VERIFY_WITH_TIMEOUT(deck->hasWaveform(), 5000);
        QCOMPARE(deck->waveform(), overview);
        pad.wantWaveform(id, 0); // already there: nothing more is asked for
    }

    void pairingCodeFormatAndKeyDerivation()
    {
        const auto key = GroupKey::generate();
        QVERIFY(key.valid());
        QCOMPARE(key.displayCode().size(), 19);
        const auto again = GroupKey::fromCode(key.displayCode().toLower() + "  ");
        QVERIFY(again.valid());
        QCOMPARE(again.key(), key.key());
        QCOMPARE(again.id(), key.id());
        QVERIFY(!GroupKey::fromCode("short").valid());
        QVERIFY(!GroupKey::fromCode("AAAA-AAAA-AAAA-AAA0").valid()); // 0 is not in the alphabet
        QVERIFY(GroupKey::generate().key() != key.key());
    }

    void envelopeAuthenticatesAndRejectsTampering()
    {
        const auto key = GroupKey::generate();
        const QUuid sender = QUuid::createUuid();
        const QByteArray payload = encode(Hello{sender, 5, "x", ManualRole::Auto, -1, {0}});
        const QByteArray frame = seal(key, sender, 42, payload);
        const auto opened = open(key, frame);
        QVERIFY(opened);
        QCOMPARE(opened->payload, payload);
        QCOMPARE(opened->sender, sender);
        QCOMPARE(opened->counter, quint64(42));
        // Wrong group key, flipped bits anywhere, truncation and padding are all refused.
        QVERIFY(!open(GroupKey::generate(), frame));
        for (int i = 0; i < frame.size(); i += 7) {
            QByteArray bad = frame;
            bad[i] = char(bad[i] ^ 0x01);
            QVERIFY2(!open(key, bad), qPrintable(QString::number(i)));
        }
        QVERIFY(!open(key, frame.left(frame.size() - 1)));
        QVERIFY(!open(key, frame + QByteArray(1, 'x')));
        QVERIFY(!open(key, QByteArray()));
    }

    void replayWindow()
    {
        ReplayWindow w;
        QVERIFY(w.accept(1000));
        QVERIFY(!w.accept(1000));        // duplicate
        QVERIFY(w.accept(1005));
        QVERIFY(w.accept(1002));         // late but new
        QVERIFY(!w.accept(1002));        // replay of that one
        QVERIFY(w.accept(1001));
        QVERIFY(w.accept(1200));         // jump beyond the window
        QVERIFY(!w.accept(1005));        // now too old
        QVERIFY(!w.accept(1000));
        QVERIFY(w.accept(1199));
        QVERIFY(w.accept(1100));         // inside the 128 window, unseen
        QVERIFY(!w.accept(1100));
        QVERIFY(w.accept(1262));         // shift by 62
        QVERIFY(!w.accept(1200));        // still remembered
        QVERIFY(w.accept(1327));         // shift by 65 (word boundary)
        QVERIFY(!w.accept(1262));
    }

    void unpairedComputersDoNotSeeEachOther()
    {
        BrockLinkManager a, b; // different random groups
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        b.setEnabled(true);
        QTest::qWait(2500);
        QCOMPARE(a.peerCount(), 0);
        QCOMPARE(b.peerCount(), 0);
        QVERIFY(a.rejectedPackets() > 0);
        QVERIFY(a.pairingCode() != b.pairingCode());

        // Pairing makes them visible, without restarting anything.
        QVERIFY(!b.joinGroup("nonsense"));
        QVERIFY(b.joinGroup(a.pairingCode()));
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 1, 4000);
        QCOMPARE(a.groupFingerprint(), b.groupFingerprint());

        // A new group cuts the other computer off until it joins again.
        a.newGroup();
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 0, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 0, 6000);
        QVERIFY(b.joinGroup(a.pairingCode()));
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
    }

    void forgedAndReplayedControlIsIgnored()
    {
        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        QSignalSpy got(&b, &BrockLinkManager::remoteParameter);
        QUdpSocket attacker;
        const auto send = [&](const QByteArray& frame) {
            attacker.writeDatagram(frame, QHostAddress(kGroup), kPort);
        };
        Control c;
        c.sender = a.instanceId(); // impersonates a
        c.target = b.instanceId();
        c.slot = 1; c.suffix = "vol"; c.value = 1.0f; c.seq = 1;

        // 1. Signed with a key the attacker invented.
        send(seal(GroupKey::generate(), c.sender, 1, encode(c)));
        // 2. Right group id but a bad tag.
        auto frame = seal(GroupKey::fromCode(a.pairingCode()), c.sender, 2, encode(c));
        frame[frame.size() - 1] = char(frame[frame.size() - 1] ^ 0xff);
        send(frame);
        QTest::qWait(400);
        QCOMPARE(got.count(), 0);
        QVERIFY(b.rejectedPackets() >= 1);

        // 3. A paired computer's frame, sent twice: delivered once.
        const auto key = GroupKey::fromCode(a.pairingCode());
        const auto good = seal(key, c.sender, quint64(1) << 62, encode(c));
        send(good);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 1, 2000);
        send(good);
        QTest::qWait(400);
        QCOMPARE(got.count(), 1);
    }

    void pairingCodeIsStoredAndSharedOnOneComputer()
    {
        QTemporaryDir dir;
        const QString keyFile = dir.filePath("cfg/brocklink.key");
        QString code;
        {
            BrockLinkManager first;
            first.setKeyFile(keyFile);
            code = first.pairingCode();
            QVERIFY(QFileInfo::exists(keyFile));
            QCOMPARE(QFile::permissions(keyFile) & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther),
                     QFileDevice::Permissions());
        }
        // A second instance (or a later run) on the same computer finds the same code.
        BrockLinkManager second;
        second.setKeyFile(keyFile);
        QCOMPARE(second.pairingCode(), code);
        // Joining another group is stored too; a new group replaces it.
        const auto other = GroupKey::generate();
        QVERIFY(second.joinGroup(other.displayCode()));
        BrockLinkManager third;
        third.setKeyFile(keyFile);
        QCOMPARE(third.pairingCode(), other.displayCode());
        third.newGroup();
        BrockLinkManager fourth;
        fourth.setKeyFile(keyFile);
        QCOMPARE(fourth.pairingCode(), third.pairingCode());
        QVERIFY(fourth.pairingCode() != other.displayCode());
    }

    void mainDeviceMakesTheOthersRemotes()
    {
        BrockLinkManager first;
        first.setEnabled(true);
        if (!first.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager second;
        second.joinGroup(first.pairingCode());
        second.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(first.peerCount() == 1 && second.peerCount() == 1, 4000);
        QVERIFY(!first.controllerOnly());
        QVERIFY(!second.controllerOnly());
        QCOMPARE(second.localSlots().size(), 2);

        // The younger computer becomes the main device: the older one follows.
        second.setLinkMode("main");
        QTRY_VERIFY_WITH_TIMEOUT(first.controllerOnly(), 3000);
        QVERIFY(!second.controllerOnly());
        QCOMPARE(first.localSlots(), (QVariantList{}));
        QCOMPARE(second.localSlots(), (QVariantList{0, 1}));
        QCOMPARE(second.role(), QString("master"));
        QCOMPARE(first.role(), QString("client"));
        QVERIFY(second.acceptRemoteControl() && second.acceptRemoteLoads());
        QVERIFY(!first.hubName().isEmpty());

        // Its controller now drives the main device.
        QSignalSpy got(&second, &BrockLinkManager::remoteParameter);
        // (The main device's new slots reach the remote with its next Hello.)
        QTRY_VERIFY_WITH_TIMEOUT(
            (first.routeParameter("deckA_vol", 0.25f, 0, false), got.count() >= 1), 3000);

        // Two main devices: the older one wins, the other follows.
        first.setLinkMode("main");
        QTRY_VERIFY_WITH_TIMEOUT(second.controllerOnly(), 3000);
        QVERIFY(!first.controllerOnly());

        // Leaving main mode gives the decks back.
        first.setLinkMode("independent");
        QTRY_VERIFY_WITH_TIMEOUT(!second.controllerOnly(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(first.controllerOnly(), 3000); // follows the younger main device again
        second.setLinkMode("independent");
        QTRY_VERIFY_WITH_TIMEOUT(!first.controllerOnly(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(first.localSlots().size(), 2, 3000);
    }

    void settingsTravelOnlyBetweenSyncingComputers()
    {
        Setting s;
        s.sender = QUuid::createUuid(); s.key = "UI/smartCue"; s.value = "1"; s.stampMs = 123456;
        const auto back = decodeSetting(encode(s));
        QVERIFY(back);
        QCOMPARE(back->key, s.key);
        QCOMPARE(back->value, s.value);
        QCOMPARE(back->stampMs, s.stampMs);
        s.stampMs = 0;
        QVERIFY(!decodeSetting(encode(s))); // a stamp is required

        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        QSignalSpy got(&b, &BrockLinkManager::remoteSetting);
        a.setSettingsSync(true);
        a.publishSetting("UI/smartCue", "1", 1000);
        QTest::qWait(500);
        QCOMPARE(got.count(), 0); // b does not sync: it ignores everything

        QSignalSpy joined(&b, &BrockLinkManager::peerJoined);
        b.setSettingsSync(true);
        QCOMPARE(joined.count(), 1); // switching it on shares our settings
        a.publishSetting("UI/smartCue", "0", 2000);
        QTRY_COMPARE_WITH_TIMEOUT(got.count(), 1, 3000);
        QCOMPARE(got.first().at(0).toString(), QString("UI/smartCue"));
        QCOMPARE(got.first().at(1).toString(), QString("0"));
        QCOMPARE(got.first().at(2).toLongLong(), qint64(2000));
    }

    void aLonePlayerIsAlwaysAAndB()
    {
        BrockLinkManager m; // not linked: nobody else shares decks
        QCOMPARE(m.localSlots(), (QVariantList{0, 1}));
        m.setPlacementFollowsMode(true);

        // Even a remembered "deck B" choice does not matter while nobody else is connected.
        m.setSlotBase(1);
        m.setDeckCount(1);
        QCOMPARE(m.localSlots(), (QVariantList{0}));
        m.setDeckCount(2);
        QCOMPARE(m.localSlots(), (QVariantList{0, 1}));
        m.setDeckCount(4);
        QCOMPARE(m.localSlots(), (QVariantList{0, 1, 2, 3}));
        m.setDeckCount(1);
        QCOMPARE(m.localSlots(), (QVariantList{0}));
    }

    void theTempoMasterIsVisibleAcrossTheNetwork()
    {
        DeckState d;
        d.instance = QUuid::createUuid(); d.slot = 2; d.hasTrack = true; d.playing = true;
        d.trackBpm = 120; d.tempoRatio = 1; d.isMaster = true; d.masterManual = true;
        d.masterClaimMs = 1700000000123;
        const auto back = decodeState(encode(d));
        QVERIFY(back);
        QVERIFY(back->isMaster && back->masterManual);
        QCOMPARE(back->masterClaimMs, d.masterClaimMs);
        d.isMaster = false; // a manual claim without master is meaningless
        QVERIFY(!decodeState(encode(d))->masterManual);

        BrockLinkManager a;
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(a.peerCount() == 1 && b.peerCount() == 1, 4000);
        QVERIFY(!b.remoteMaster());
        a.setStateProvider([](int i) -> std::optional<DeckState> {
            if (i != 0) return std::nullopt;
            DeckState s; s.hasTrack = true; s.playing = false; s.positionSec = 10.25;
            s.trackBpm = 120; s.tempoRatio = 1.05; s.effectiveBpm = 126; s.beatPhase = 0.5;
            s.barPosition = 0.125; s.keylockLatencySec = 0.004; s.downbeatSec = 10.0; s.downbeatBar = 5;
            s.isMaster = true; s.masterClaimMs = 5000;
            return s;
        });
        QTRY_VERIFY_WITH_TIMEOUT(b.remoteMaster().has_value(), 3000);
        const auto master = *b.remoteMaster();
        QCOMPARE(master.slot, 0);
        QVERIFY(!master.manual);
        QCOMPARE(master.claimMs, qint64(5000));
        QVERIFY(qAbs(master.effectiveBpm - 126.0) < 1e-6);
        // The sender's own beat/bar phase and latency arrive as they are.
        QVERIFY(qAbs(master.keylockLatencySec - 0.004) < 1e-9);
        QVERIFY(qAbs(master.beatPhase - 0.5) < 1e-6);
        QVERIFY(qAbs(master.barPosition - 0.125) < 1e-6);

        // Stops being master: gone for everyone.
        a.setStateProvider([](int i) -> std::optional<DeckState> {
            if (i != 0) return std::nullopt;
            DeckState s; s.hasTrack = true; s.trackBpm = 120; s.tempoRatio = 1.0; return s;
        });
        QTRY_VERIFY_WITH_TIMEOUT(!b.remoteMaster().has_value(), 3000);
    }

    void remoteTimingIgnoresPacketJitter()
    {
        BrockLinkRemoteDeck deck(QUuid::createUuid(), 0);
        DeckState a;
        a.hasTrack = true; a.playing = true; a.positionSec = 100.0; a.tempoRatio = 1.0;
        a.trackBpm = 120; a.effectiveBpm = 120; a.beatPhase = 0.0; a.barPosition = 0.0;
        a.sentAtUs = BrockLinkRemoteDeck::wallNowUs();
        deck.apply(a);
        QTest::qWait(100);
        // This packet was sampled 50 ms ago but only arrives now (a delayed packet).
        DeckState b = a;
        b.positionSec = 101.0;
        b.sentAtUs = BrockLinkRemoteDeck::wallNowUs() - 50000;
        deck.apply(b);
        QVERIFY2(qAbs(deck.positionNow() - 101.05) < 0.012, qPrintable(QString::number(deck.positionNow(), 'f', 4)));
        // Beat phase moves with the same clock: 0.05 s at 120 bpm is a tenth of a beat.
        QVERIFY(qAbs(deck.beatPhaseNow() - 0.1) < 0.03);
        // A clock that runs 5 s ahead is not a problem either.
        BrockLinkRemoteDeck ahead(QUuid::createUuid(), 0);
        a.sentAtUs = BrockLinkRemoteDeck::wallNowUs() + 5'000'000;
        ahead.apply(a);
        QVERIFY(qAbs(ahead.positionNow() - 100.0) < 0.012);
    }

    void singlePlayersDoNotShareSecondDeck()
    {
        BrockLinkManager a;
        a.setDeckCount(1);
        a.setEnabled(true);
        if (!a.enabled())
            QSKIP("multicast unavailable in this environment");
        QTest::qWait(30);
        BrockLinkManager b;
        b.setDeckCount(1);
        b.joinGroup(a.pairingCode());
        b.setEnabled(true);
        QTRY_COMPARE_WITH_TIMEOUT(a.peerCount(), 1, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(b.peerCount(), 1, 4000);
        QCOMPARE(a.localSlots(), (QVariantList{0}));
        QCOMPARE(b.localSlots(), (QVariantList{1}));
        b.setSlotBase(3); // manual choice: deck D
        QTRY_COMPARE_WITH_TIMEOUT(b.localSlots(), (QVariantList{3}), 4000);
    }
};

QTEST_MAIN(BrockLinkTests)
#include "brock_link_tests.moc"
