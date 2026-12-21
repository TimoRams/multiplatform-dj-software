#include "link/LinkCatalog.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include "link/StageState.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>
#include <QTemporaryFile>
#include <QUdpSocket>
#include <QtTest>
#include <QImage>
#include <QBuffer>
#include <atomic>

using namespace djlink;
class LinkTests : public QObject
{
    Q_OBJECT
private slots:
    void packets()
    {
        QByteArray payload(208, 0);
        payload.replace(0, 10, magic);
        payload[10] = 10;
        payload.replace(11, 6, "XDJ-AZ");
        payload[33] = 2;
        payload[40] = 1;
        payload[41] = 7;
        payload[42] = 1;
        payload.replace(44, 4, be(12345));
        payload[137] = 0x78;
        payload.replace(140, 4, be(1048576));
        payload.replace(146, 2, be(12800).right(2));
        auto event = decode(50002, payload);
        QVERIFY(event);
        QCOMPARE(event->number, 2);
        QCOMPARE(event->model, QString("XDJ-AZ"));
        QCOMPARE(event->fields["track"].toUInt(), 12345u);
        QCOMPARE(event->fields["bpm"].toDouble(), 128.);
        QVERIFY(event->fields["onAir"].toBool());
        for (int n = 0; n < 208; ++n)
            QVERIFY(!decode(50002, payload.left(n)));
        payload[10] = 11;
        payload.replace(40, 4, be(12003));
        QCOMPARE(decode(50001, payload)->fields["position"].toDouble(), 12.003);
        auto ping = announcement(5, QHostAddress("192.168.3.2"), QByteArray(6, 0), 3);
        QCOMPARE(ping.size(), 54);
        QCOMPARE(decode(50000, ping)->number, 5);
    }

    void exportedPlayback()
    {
        QByteArray status(292, 0);
        status.replace(0, 10, magic);
        status[10] = 10;
        status[33] = 1;
        status[40] = 17;
        status[41] = 4;
        status[42] = 1;
        status.replace(44, 4, be(123));
        status[123] = 3;
        status[137] = char(0xa0);
        status.replace(146, 2, be(12000).right(2));
        const auto playing = decode(50002, status);
        QVERIFY(playing && playing->fields.value("playing").toBool());
        QCOMPARE(playing->fields.value("bpm").toDouble(), 120.);
        QByteArray exact(60, 0);
        exact.replace(0, 10, magic);
        exact[10] = 11;
        exact[33] = 1;
        PlayerClock clock;
        for (int t = 0; t <= 3000; t += 100) {
            // No precision stream after mounting on older firmware.
            clock.observe(t, playing->fields, {});
        }
        QCOMPARE(clock.position(3000), 3.);
        QVERIFY(clock.estimated(3000));
        exact.replace(40, 4, be(7750));
        clock.observe(3010, decode(50001, exact)->fields, {});
        QCOMPARE(clock.position(3010), 7.75);
        status[123] = 5;
        clock.observe(3020, decode(50002, status)->fields, {});
        QCOMPARE(clock.position(4000), 7.76);
        exact.replace(40, 4, be(0));
        clock.observe(4100, decode(50001, exact)->fields, {});
        QCOMPARE(clock.position(4200), 0.);
    }

    void smoothNetworkPlayback()
    {
        PlayerClock clock;
        const QVariantMap transport{{"track", 1}, {"playState", 3}, {"playing", true}};
        clock.observe(0, transport, {});
        clock.precise(0, 10.);
        double previous = 10.;
        // 30 Hz source with alternating early and late packet arrival.
        for (int ms = 1, frame = 1; ms < 1500; ++ms) {
            const int source = qRound(frame * 1000. / 30.);
            if (ms == source + (frame % 2 ? 5 : -5)) {
                clock.precise(ms, 10. + source / 1000.);
                ++frame;
            }
            if (ms % 200 == 0)
                clock.observe(ms, transport, {});
            const double now = clock.position(ms);
            QVERIFY(now - previous > 0.00090 && now - previous < 0.00110);
            QVERIFY(std::abs(now - (10. + ms / 1000.)) < 0.007);
            previous = now;
        }
        clock.precise(1500, 5.);
        QCOMPARE(clock.position(1500), 5.);
        clock.precise(1533, 5.);
        QCOMPARE(clock.position(1590), 5.);
        clock.precise(1600, 4.93);
        QVERIFY(clock.position(1610) < 4.93);
        QCOMPARE(clock.position(1700), clock.position(1900));
    }

    void estimatedBeatJitter()
    {
        Export song;
        song.setGrid({{0.,1}, {0.5,2}, {1.,3}, {1.5,4}});
        PlayerClock clock;
        clock.status(0, 1, 1, 120, song.grid);
        clock.status(540, 2, 1, 120, song.grid);
        QCOMPARE(clock.position(540), .54);
        QVERIFY(clock.position(550) > .54);
        clock.status(1020, 3, 1, 120, song.grid);
        QVERIFY(clock.position(1020) > .98);
        clock.status(1100, 1, 1, 120, song.grid);
        QCOMPARE(clock.position(1100), 0.);
    }

    void jogMotion()
    {
        PlayerClock clock;
        QVariantMap status{{"track", 45}, {"playing", true}, {"playState", 3}};
        clock.observe(0, status, {});
        clock.precise(100, 8.00);
        clock.precise(120, 8.02);
        QCOMPARE(clock.position(130), 8.03);
        clock.precise(140, 7.98);
        clock.observe(145, status, {});
        QCOMPARE(clock.position(150), 7.96);
        QVERIFY(clock.position(240) >= 7.929);
        clock.precise(250, 7.98);
        clock.observe(260, status, {});
        QCOMPARE(clock.position(340), 7.98);
        clock.precise(270, 42.);
        QCOMPARE(clock.position(290), 42.);
        status["playing"] = false;
        clock.observe(410, status, {});
        clock.precise(420, 42.);
        clock.precise(440, 41.98);
        QCOMPARE(clock.position(450), 41.97);
        clock.precise(460, 41.98);
        QCOMPARE(clock.position(490), 41.98);
        clock.precise(480, 41.94);
        clock.precise(800, 41.92);
        QCOMPARE(clock.position(1000), 41.92);
    }

    void statusWhileHolding()
    {
        QByteArray p(292, 0);
        p.replace(0, 10, magic);
        p[10] = 10;
        p[123] = 3;
        p[137] = char(0xc0);
        p[139] = char(0xfa);
        p.replace(140, 4, be(1048576));
        p.replace(146, 2, be(12000).right(2));
        p[157] = 9;
        PlayerClock clock;
        clock.observe(0, decode(50002,p)->fields, {});
        p[139] = char(0xfe);
        clock.observe(500, decode(50002,p)->fields, {});
        QCOMPARE(clock.position(1000), .5);
        p[139] = char(0xfa);
        p[157] = 1;
        clock.observe(1000, decode(50002,p)->fields, {});
        QCOMPARE(clock.position(1250), .25);
        p.replace(140, 4, be(0));
        clock.observe(1250, decode(50002,p)->fields, {});
        QCOMPARE(clock.position(1400), .25);
    }

    void laptopLoad()
    {
        QByteArray expected(88, 0);
        expected.replace(0, 18, QByteArray("Qspt1WmJOL") + char(0x19) + "BrockDJ");
        expected.replace(31, 17, QByteArray::fromHex("0101110034110000001104010012345678"));
        expected[51] = expected[75] = 0x32;
        expected[64] = 5;
        QCOMPARE(loadTrackCommand(6, 0x12345678), expected);
        QVERIFY(loadTrackCommand(7, 42).isEmpty());
        QVERIFY(loadTrackCommand(0, 42).isEmpty());
        QVERIFY(loadTrackCommand(1, 0).isEmpty());
    }

    void stage()
    {
        QByteArray data = "smaa" + QByteArray(16, 0);
        for (const auto& text : QStringList { "SC6000", "DISCOVERER_HOWDY_", "Engine", "4.1" }) {
            data += be(text.size() * 2);
            for (auto c : text)
                data += be(c.unicode()).right(2);
        }
        data += be(2345).right(2);
        auto result = decode(51337, data);
        QVERIFY(result);
        QCOMPARE(result->model, QString("SC6000"));
        data.replace(20, 4, be(0xffffffff));
        QVERIFY(!decode(51337, data));
    }

    void laptop()
    {
        const auto ip = QHostAddress("169.254.77.1");
        const auto mac = QByteArray::fromHex("020304050607");
        auto packet = laptopPresence(ip, mac, 1);
        QCOMPARE(packet.size(), 50);
        QCOMPARE(packet.mid(32).toHex(), QByteArray("01030032a9fe4d0102030405060712060401"));
        auto event = decode(50000, announcement(17, ip, mac, 2));
        QVERIFY(event);
        QCOMPARE(event->number, 17);
        QCOMPARE(event->fields.value("deviceType").toInt(), 4);
    }

    void playerDisplaySettings()
    {
        // Captured half/three-band packet, with our own source name.
        const auto expected = QByteArray::fromHex(
            "5173707431576d4a4f4c4742726f636b444a00000000000000000000000000"
            "0101110024110400001234567800000001010104010101000002000000000000000000000000000000");
        QCOMPARE(expected.size(), 72);
        QCOMPARE(displaySettings({{"color", 1}}), expected);
        auto defaults = expected;
        defaults[50] = 3;
        QCOMPARE(displaySettings({}), defaults);
        QCOMPARE(displaySettings({{"overview", 9}, {"color", -1}}), defaults);
        auto full = defaults;
        full[49] = 2;
        QCOMPARE(displaySettings({{"overview", 1}}), full);
        full[50] = 1;
        full[52] = 2;
        full[53] = 2;
        QCOMPARE(displaySettings({{"overview", 1}, {"color", 2}, {"key", 1}, {"playhead", 1}}), full);
    }

    void automaticInterface()
    {
        auto adapter = [](QString ip, int index) {
            QNetworkAddressEntry entry;
            entry.setIp(QHostAddress(ip));
            entry.setPrefixLength(24);
            return Adapter{entry, index, {}};
        };
        QList<Adapter> adapters{adapter("192.168.1.3", 3), adapter("169.254.77.1", 6)};
        const QHostAddress player("169.254.77.9");
        const auto hello = announcement(2, player, QByteArray(6, 1), 2);
        QCOMPARE(discoveryAdapter(adapters, 6, player, 50000, hello), 1);
        QCOMPARE(discoveryAdapter(adapters, 0, player, 50000, hello), 1);
        QCOMPARE(discoveryAdapter(adapters, 3, player, 50000, hello), -1);
        QCOMPARE(discoveryAdapter(adapters, 6, adapters[1].address.ip(), 50000, hello), -1);
        QCOMPARE(discoveryAdapter(adapters, 6, player, 50000, hello.left(53)), -1);
        QCOMPARE(discoveryAdapter(adapters, 6, player, 50000, laptopPresence(player, {}, 1)), -1);
        adapters.append(adapter("169.254.77.2", 7));
        QCOMPARE(discoveryAdapter(adapters, 0, player, 50000, hello), -1);
        QCOMPARE(discoveryAdapter(adapters, 7, player, 50000, hello), 2);
    }

    void allInOneRoles()
    {
        const QHostAddress ip("192.168.10.2");
        QSet<int> decks;
        for (int id : { 1, 2, 33, 17, 1 }) {
            auto packet = announcement(id, ip, QByteArray(6, 0), 2);
            packet.replace(12, 7, QByteArray("XDJ-AZ").leftJustified(7, 0));
            packet[52] = id == 33 ? 2 : id == 17 ? 4 : 7;
            auto event = decode(50000, packet);
            QVERIFY(event);
            if (isLinkPlayer(event->number, event->fields.value("deviceType").toInt(), false))
                decks.insert(event->number);
        }
        QCOMPARE(decks, QSet<int>({1, 2}));
        QVERIFY(isLinkPlayer(2, 0, true));
        QVERIFY(!isLinkPlayer(2, 0, false));
        QVERIFY(!isLinkPlayer(33, 7, true));
    }

    void emulatorMediaRequest()
    {
        auto query = QByteArray::fromHex(
            "5173707431576d4a4f4c0543444a2d33303030000000000000000000000000010001000ca9fe0a800000001100000004");
        QVERIFY(asksForLaptopMedia(query));
        QVERIFY(!asksForLaptopMedia(query.left(47)));
        query[47] = 7;
        QVERIFY(!asksForLaptopMedia(query));
        query[47] = 3;
        QVERIFY(asksForLaptopMedia(query));
        query[43] = 18;
        QVERIFY(!asksForLaptopMedia(query));
    }

    void detailWaveform()
    {
        const auto raw = QByteArray::fromHex("e07c0384");
        const auto tag = "PWV5" + be(24) + be(28) + be(2) + be(2) + be(0x00960305) + raw;
        QCOMPARE(detailColumns(tag, true, 0), raw);
        QCOMPARE(detailColumns(be(tag.size()) + tag, true, 0), raw);
        QVERIFY(detailColumns(tag.left(27), true, 0).isEmpty());
        QVERIFY(detailColumns(tag, true, 220).isEmpty());
        QCOMPARE(detailColumns(QByteArray(150, char(255)), false, 1).left(2).toHex(), QByteArray("fbfc"));
    }

    void emulatorWaveform()
    {
        QVERIFY(previewImage(QByteArray(900, 10)).startsWith("data:image/png;base64,"));
        QVERIFY(previewImage(QByteArray(899, 10)).isEmpty());
    }

    void compactResponse()
    {
        // CDJ3K Emulator 0.5.0, DBServer reply to session setup.
        auto reply = QByteArray::fromHex("11872349ae11fffffffe1040000f021400000002060611000000001100000001");
        Message m;
        for (int i=0; i<reply.size(); ++i)
            QCOMPARE(m.parse(reply.left(i)),0);
        QCOMPARE(m.parse(reply+reply),32);
        QCOMPARE(m.type,0x4000);
        QCOMPARE(m.args.size(),2);
        QCOMPARE(m.args[1].toInt(),1);
        reply[19]=1;
        QCOMPARE(m.parse(reply),-1);
    }

    void framing()
    {
        Message setup { 0xfffffffe, 0, { 5 } };
        QCOMPARE(setup.encode().toHex(),
            QByteArray("11872349ae11fffffffe1000000f01140000000c0600000000000000000000001100000005"));
        Message m { 42, 0x4101, { 23, QStringLiteral("Héllo 🎵"), 3, QByteArray("abc") } };
        auto bytes = m.encode();
        Message other;
        for (int i = 0; i < bytes.size(); ++i)
            QCOMPARE(other.parse(bytes.left(i)), 0);
        QCOMPARE(other.parse(bytes + bytes), bytes.size());
        QCOMPARE(other.args, m.args);
        bytes[14] = 99;
        QCOMPARE(other.parse(bytes), -1);
    }

    void stageLoopback()
    {
        QTcpServer directory, stream;
        QVERIFY(directory.listen(QHostAddress::LocalHost));
        QVERIFY(stream.listen(QHostAddress::LocalHost));
        StageState session(nullptr, QHostAddress::LocalHost, directory.serverPort());
        QTRY_VERIFY(directory.hasPendingConnections());
        auto* socket = directory.nextPendingConnection();
        const auto token = QByteArray(16, 0);
        socket->write(be(2) + token);
        QTRY_COMPARE(socket->bytesAvailable(), 20);
        auto encode = [](QString text) {
            QByteArray bytes = be(text.size() * 2);
            for (auto c : text)
                bytes += be(c.unicode()).right(2);
            return bytes;
        };
        socket->write(be(0) + token + encode("StateMap") + be(stream.serverPort()).right(2));
        QTRY_VERIFY(stream.hasPendingConnections());
        auto* feed = stream.nextPendingConnection();
        QTRY_VERIFY(feed->bytesAvailable() > 40);
        QVERIFY(feed->readAll().contains(encode("/Engine/Deck2/Track/SongName")));
        const auto payload
            = "smaa" + be(0) + encode("/Engine/Deck2/Track/SongName") + encode(R"({"string":"Track 2"})");
        feed->write(be(payload.size()) + payload.left(5));
        feed->flush();
        feed->write(payload.mid(5));
        QTRY_COMPARE(session.decks.value(2).value("title").toString(), QString("Track 2"));
        feed->disconnectFromHost();
        QTRY_VERIFY(session.ended);
        QVERIFY(session.decks.isEmpty());
    }

    void playerClock()
    {
        PlayerClock clock;
        clock.status(0, 0, 1, 120, {});
        clock.status(200, 0, 1, 120, {});
        QCOMPARE(clock.position(500), 0.5);
        clock.status(500, 0, 0, 120, {});
        QCOMPARE(clock.position(2900), 0.5);
        clock.precise(3000, 12.25);
        clock.status(3010, 1, 1.1, 132, {});
        QVERIFY(!clock.estimated(3100));
        QCOMPARE(clock.position(3110), 12.36);
        QVERIFY(clock.estimated(3500));
        Export song;
        song.setGrid({{0.25, 1}, {0.75, 2}, {1.25, 3}});
        clock.status(3500, 3, 1, 120, song.grid);
        QCOMPARE(clock.position(3600), 1.35);
        clock.status(3610, 3, 1, 120, song.grid);
        QCOMPARE(clock.position(3700), 1.45);
        clock.status(3750, 1, 1, 120, song.grid);
        QCOMPARE(clock.position(3750), 0.25);
        QCOMPARE(clock.position(9000), 1.0);
        clock = {};
        clock.status(100, 9, 1, 120, {});
        QCOMPARE(clock.position(100), 4.0);
    }

    void gridPreroll()
    {
        Export song;
        song.setGrid({{-1.25, 1}, {-0.75, 2}, {-0.25, 3}, {0.25, 4}, {0.75, 1}, {1.15, 2}});
        const auto expected = QByteArray::fromHex(
            "00000800 03000000 30000000 01000000 01000000"
            "0400e02e fa000000 ffffffffffffffff"
            "0100983a ee020000 ffffffffffffffff"
            "0200983a 7e040000 ffffffffffffffff");
        QCOMPARE(song.grid, expected);
        QCOMPARE(normalizedGrid(expected + QByteArray(4, 0)), expected);
        auto legacy = expected;
        legacy.replace(4, 8, QByteArray(8, 0));
        QCOMPARE(normalizedGrid(legacy), legacy);
        QVERIFY(normalizedGrid(expected.chopped(1)).isEmpty());
        auto descending = expected;
        descending.replace(40, 4, QByteArray(4, 0));
        QVERIFY(normalizedGrid(descending).isEmpty());
        song.setGrid({{-0.5, 4}, {0, 1}, {0.5, 2}});
        QCOMPARE(song.grid.size(), 52);
        QCOMPARE(song.grid.at(20), char(1));
        song.setGrid({{-1., 1}, {-0.5, 2}});
        QVERIFY(song.grid.isEmpty());
        song.setGrid({{0.25, 1}, {0.25, 2}});
        QVERIFY(song.grid.isEmpty());
    }

    void playerMedia()
    {
        Export song;
        song.id = 42;
        QImage cover(500, 300, QImage::Format_RGB32);
        cover.fill(Qt::red);
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(cover.save(&png, "PNG"));
        song.setArtwork(png.data());
        song.setWaveform(QByteArray::fromHex("e07c1c7c03fc"), QByteArray::fromHex("7f0000007f0000007f"));
        song.setGrid({{0.25, 1}, {0.75, 2}, {1.25, 3}});
        QList<QVariantList> menu;
        auto get = [&](quint16 type, QVariantList args) {
            Message result;
            const auto response = song.reply({7, type, args}, menu, 0);
            if (response.isEmpty() || result.parse(response) != response.size())
                return QByteArray{};
            return result.args.value(3).toByteArray();
        };
        QCOMPARE(QImage::fromData(get(0x2003, {0, 42}), "JPEG").size(), QSize(80, 80));
        QCOMPARE(QImage::fromData(get(0x2103, {0, 42, 1}), "JPEG").size(), QSize(240, 240));
        QVERIFY(get(0x2003, {0, 41}).isEmpty());
        const auto rgb = get(0x2c04, {0, 42, 0x35565750, 0x545845});
        QCOMPARE(rgb, QByteArray::fromHex("20000000 50575635 00000018 0000001e 00000002 00000003 00960305 e07c1c7c03fc0000"));
        const auto overview = get(0x2c04, {0, 42, 0x34565750, 0x545845});
        QCOMPARE(overview.size(), 4 + 24 + 6*1200);
        QCOMPARE(overview.mid(28, 6), QByteArray::fromHex("7f00007f0000"));
        QCOMPARE(get(0x2d04, {0, 42, 0x36565750, 0x584532}).size(), 4 + 20 + 3*1200);
        QCOMPARE(get(0x2d04, {0, 42, 0x37565750, 0x584532}).mid(28, 9), song.bands);
        QVERIFY(get(0x2c04, {0, 42, 0x35565750, 0x584532}).isEmpty());
        QCOMPARE(get(0x2004, {0, 1, 42}).size(), 904);
        QCOMPARE(get(0x3006, {0}), QByteArray(160, 0));
        song.reply({8, 0x2602, {0, 42}}, menu, 0);
        QCOMPARE(menu.size(), 13);
        QCOMPARE(menu.last().at(6).toInt(), 0x4f);
        song.reply({9, 0x2102, {0, 42}}, menu, 0);
        QCOMPARE(menu.first().at(6).toInt(), 0x2304);
        QCOMPARE(get(0x2904, {0, 42}).left(20), QByteArray::fromHex("03000000 01000000 03000000 96000000 01000000"));
        QCOMPARE(get(0x2204, {0, 42}).mid(20, 16), QByteArray::fromHex("0100e02e fa000000 ffffffffffffffff"));
    }

    void loopback()
    {
        QTemporaryFile file;
        QVERIFY(file.open());
        QByteArray audio(4 * 1024 * 1024 + 17, 0);
        for (int i = 0; i < audio.size(); ++i)
            audio[i] = char((i * 13 + i / 251) & 255);
        audio.replace(0, 6, "abcdef");
        QCOMPARE(file.write(audio), audio.size());
        file.flush();
        Export track { 77, file.fileName(), "Hörprobe", "Artist", 12, 12800, 1, "song.mp3" };
        track.preview = QByteArray(904, 10);
        track.columns = QByteArray(12 * 150 * 2, char(124));
        LinkSource source(track, QHostAddress::LocalHost, QHostAddress::LocalHost, nullptr);
        QSignalSpy ready(&source, &LinkSource::listening);
        source.start();
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 3000);
        QUdpSocket player;
        const auto request = be(1) + be(0) + be(2);
        auto rpc = [&](quint16 port, const QByteArray& data) {
            player.writeDatagram(request + data, QHostAddress::LocalHost, port);
            if (!player.waitForReadyRead(1000))
                return QByteArray { };
            QByteArray response(65535, 0);
            response.truncate(player.readDatagram(response.data(), response.size()));
            return response.mid(24);
        };
        const auto port = rpc(
            50111, be(100000) + be(2) + be(3) + QByteArray(16, 0) + be(100003) + be(2) + be(17) + be(0));
        QCOMPARE(port.size(), 4);
        const auto nfs = word(port, 0);
        const auto mount = rpc(
            50111, be(100000) + be(2) + be(3) + QByteArray(16, 0) + be(100005) + be(1) + be(17) + be(0));
        QCOMPARE(mount.size(), 4);
        QSignalSpy mounts(&source, &LinkSource::mountChanged);
        QCOMPARE(rpc(word(mount, 0), be(100005) + be(1) + be(1) + QByteArray(16, 0)).size(), 36);
        QTRY_COMPARE(mounts.size(), 1);
        QVERIFY(mounts.first().at(1).toBool());
        rpc(word(mount, 0), be(100005) + be(1) + be(3) + QByteArray(16, 0));
        QTRY_COMPARE(mounts.size(), 2);
        QVERIFY(!mounts.last().at(1).toBool());
        const auto exports = rpc(word(mount, 0), be(100005) + be(1) + be(5) + QByteArray(16, 0));
        QVERIFY(exports.contains("127.0.0.1/255.255.255.255"));
        auto info = rpc(nfs, be(100003) + be(2) + be(4) + QByteArray(48, 0) + be(8) + "song.mp3");
        QCOMPARE(info.size(), 104);
        const auto data = rpc(
            nfs, be(100003) + be(2) + be(6) + QByteArray(16, 0) + info.mid(4, 32) + be(1) + be(4) + be(4));
        QCOMPARE(data.right(4), QByteArray("bcde"));
        auto read = [&](quint32 offset, quint32 count) {
            return rpc(nfs, be(100003) + be(2) + be(6) + QByteArray(16, 0)
                + info.mid(4, 32) + be(offset) + be(count) + be(count));
        };
        for (int offset = 0; offset < audio.size(); offset += 32768) {
            const auto response = read(offset, 32768);
            const auto expected = audio.mid(offset, 32768);
            QVERIFY(response.size() >= 76);
            QCOMPARE(word(response, 72), expected.size());
            QCOMPARE(response.mid(76, expected.size()), expected);
        }
        QCOMPARE(read(12345, 65536).mid(76), audio.mid(12345, 0xfc00));
        QCOMPARE(read(0, 32768).mid(76), audio.left(32768));
        const auto eof = read(audio.size(), 32768);
        QCOMPARE(eof.size(), 76);
        QCOMPARE(word(eof, 0), 0u);
        QCOMPARE(word(eof, 72), 0u);
        const auto result = fetch(QHostAddress::LocalHost, 5, 4, 77);
        QCOMPARE(result.value("columns").toByteArray(), track.columns);
        QCOMPARE(result.value("title").toString(), track.title);
        QCOMPARE(result.value("artist").toString(), track.artist);
        QCOMPARE(result.value("duration").toInt(), 12);
        QVERIFY(result.value("wave").toString().startsWith("data:image/png;base64,"));
    }

    void slowMediaDoesNotBlockMetadata()
    {
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("audio");
        file.flush();
        Export track {77, file.fileName(), "Slow", "Artist", 12, 12800, 1, "song.mp3"};
        track.addCue(1, 2, 0, "Intro", "#ff0000");
        LinkSource source(track, QHostAddress::LocalHost, QHostAddress::LocalHost, nullptr);
        source.loadMedia = [](Export& item, bool, QThread*) {
            QThread::msleep(2100);
            item.setWaveform(QByteArray(3600, 124), QByteArray(5400, 55));
        };
        QSignalSpy ready(&source, &LinkSource::listening);
        source.start();
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 3000);
        const auto result = fetch(QHostAddress::LocalHost, 5, 4, 77);
        QVERIFY(!result.contains("wave"));
        QCOMPARE(result.value("title").toString(), track.title);
        QCOMPARE(result.value("columns").toByteArray().size(), 3600);
        QCOMPARE(result.value("cues").toList().size(), 1);
    }

    void libraryShare()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("catalog.db");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE","link_test");
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE Tracks(id TEXT,title TEXT,artist TEXT,duration_sec INTEGER,bpm REAL)"));
            QVERIFY(q.exec("CREATE TABLE BeatGridMarkers(track_id TEXT,beat_index INTEGER,position_sec REAL,beat_in_bar INTEGER)"));
            QVERIFY(q.exec("INSERT INTO BeatGridMarkers VALUES ('a',0,-0.25,3),('a',1,0.25,4),('a',2,0.75,1)"));
            QVERIFY(q.exec("CREATE TABLE Locations(id INTEGER PRIMARY KEY, track_id TEXT,file_path TEXT)"));
            QVERIFY(q.exec("CREATE TABLE CuePoints(track_id TEXT,cue_index INTEGER,position_sec REAL,label TEXT,color TEXT)"));
            QVERIFY(q.exec("INSERT INTO CuePoints VALUES ('a',7,1.234,'Einstieg 🎧','#ff2288')"));
            QVERIFY(q.exec("CREATE TABLE SavedLoops(track_id TEXT,loop_index INTEGER,in_sec REAL,out_sec REAL,label TEXT,color TEXT)"));
            QVERIFY(q.exec("INSERT INTO SavedLoops VALUES ('a',0,2.1,4.2,'Repeat','#ffffff')"));
            QVERIFY(q.exec("CREATE TABLE Meta(key TEXT PRIMARY KEY,value TEXT)"));
            QVERIFY(q.exec(R"(INSERT INTO Meta VALUES ('performance/local:a','{"memoryCues":[{"positionSec":1.5}]}'))"));
            QVERIFY(q.exec("CREATE TABLE Playlists(id TEXT,name TEXT,parent_id TEXT,sort_order INTEGER)"));
            QVERIFY(q.exec("CREATE TABLE PlaylistItems(playlist_id TEXT,track_id TEXT,position INTEGER)"));
            QVERIFY(q.exec("INSERT INTO Tracks VALUES ('a','Alpha','Test',12,128),('b','Beta','Artist',8,127),('c','Coda',' test ',8,127)"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN analysis_sample_rate REAL DEFAULT 44100"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN first_beat_sample INTEGER DEFAULT 11025"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN beatgrid_locked_by_user INTEGER DEFAULT 0"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN beatgrid_user_modified INTEGER DEFAULT 0"));
            QVERIFY(q.exec("ALTER TABLE BeatGridMarkers ADD COLUMN locked_by_user INTEGER DEFAULT 0"));
            QVERIFY(q.exec("ALTER TABLE BeatGridMarkers ADD COLUMN user_modified INTEGER DEFAULT 0"));
            QVERIFY(q.exec("CREATE TABLE TempoNodes(track_id TEXT,position_sec REAL)"));
            QVERIFY(q.exec("INSERT INTO TempoNodes VALUES ('a',0.25)"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN album TEXT DEFAULT 'Club'"));
            QVERIFY(q.exec("UPDATE Tracks SET album='Live' WHERE id='c'"));
            QVERIFY(q.exec("ALTER TABLE Tracks ADD COLUMN key TEXT DEFAULT 'Am'"));
            QVERIFY(q.exec("INSERT INTO Playlists VALUES ('root','Folder',NULL,0),('p','Set','root',1)"));
            QVERIFY(q.exec("INSERT INTO PlaylistItems VALUES ('p','b',0),('p','a',1)"));
            for (const QString key : {QString("a"),QString("b"),QString("c")}) {
                QFile f(dir.filePath(key+".wav"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write(QByteArray(98305, key.at(0).toLatin1()));
                q.prepare("INSERT INTO Locations(track_id,file_path) VALUES (?,?)");
                q.addBindValue(key);
                q.addBindValue(f.fileName());
                QVERIFY(q.exec());
            }
        }
        QSqlDatabase::removeDatabase("link_test");
        LinkCatalog catalog;
        QVERIFY(catalog.read(path));
        QVERIFY(!catalog.libraryTrack("missing"));
        QCOMPARE(catalog.libraryTrack("b"), catalog.track(2));
        std::atomic_int loads{0};
        LinkSource source(path, QHostAddress::LocalHost, {}, nullptr);
        source.editDatabase = path;
        source.loadMedia = [&](Export& item, bool artwork, QThread*) {
            if (!artwork) {
                ++loads;
                item.setWaveform(QByteArray(item.seconds * 300, char(124)), QByteArray(item.seconds * 450, 55));

            }
        };
        QSignalSpy ready(&source, &LinkSource::listening);
        source.start();
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 3000);
        auto available = [] {
            return fetch(QHostAddress::LocalHost, 5, 4, 1).value("title").toString() == "Alpha";
        };
        QVERIFY(!available());
        source.setTargets({ QHostAddress::LocalHost });
        QTRY_COMPARE(fetch(QHostAddress::LocalHost, 5, 4, 1, true).value("grid").toByteArray().size(), 52);
        QCOMPARE(loads.load(), 0);
        QTRY_VERIFY(available());
        source.setTargets({});
        QTRY_VERIFY(!available());
        source.setTargets({ QHostAddress::LocalHost });
        QTRY_VERIFY(available());
        const auto media = fetch(QHostAddress::LocalHost, 5, 4, 1);
        QCOMPARE(media.value("columns").toByteArray().size(), 12 * 300);
        QCOMPARE(media.value("grid").toByteArray().size(), 52);
        QCOMPARE(media.value("key").toString(), QString("Am"));
        QCOMPARE(media.value("album").toString(), QString("Club"));
        const auto cues = media.value("cues").toList();
        QCOMPARE(cues.size(), 3);
        QCOMPARE(cues[0].toMap().value("label").toString(), QString("Einstieg 🎧"));
        QCOMPARE(cues[0].toMap().value("slot").toInt(), 8);
        QCOMPARE(cues[0].toMap().value("color").toString(), QString("#ff2288"));
        QCOMPARE(cues[0].toMap().value("ms").toInt(), 1234);
        QCOMPARE(cues[1].toMap().value("ms").toInt(), 1500);
        QCOMPARE(cues[2].toMap().value("endMs").toInt(), 4200);
        QVERIFY(catalog.track(2)->cues.isEmpty());
        QSignalSpy local(&source, &LinkSource::waveformReady);
        QSignalSpy localGrid(&source, &LinkSource::gridReady);
        emit source.requestWaveform(1);
        QTRY_VERIFY(!local.isEmpty() && !localGrid.isEmpty());
        QCOMPARE(localGrid.first().at(1).toByteArray(), media.value("grid").toByteArray());
        QCOMPARE(media.value("grid").toByteArray().at(20), char(4));
        QCOMPARE(local.first().at(1).toByteArray(), media.value("columns").toByteArray());
        QVERIFY(media.value("wave").toString().startsWith("data:image/png;base64,"));
        QCOMPARE(loads.load(), 1);
        CatalogMenu menu;
        catalog.reply({1,0x1000,{}},menu);
        QCOMPARE(menu.rows.size(), 5);
        QCOMPARE(menu.rows[0][6].toInt(), 0x81);
        QCOMPARE(menu.rows[1][6].toInt(), 0x82);
        catalog.reply({1, 0x1002, {0, 0}}, menu);
        QCOMPARE(menu.rows.size(), 2);
        QCOMPARE(menu.rows[0][3].toString(), QString("Artist"));
        const auto artist = menu.rows[1][1].toUInt();
        QCOMPARE(artist, catalog.track(1)->artistId);
        catalog.reply({1, 0x1102, {0, 0, artist}}, menu);
        QCOMPARE(menu.rows.size(), 3);
        QCOMPARE(menu.rows[0][1].toUInt(), 0xffffffffu);
        const auto album = menu.rows[1][1].toUInt();
        catalog.reply({1, 0x1202, {0, 0, artist, 0xffffffffu}}, menu);
        QCOMPARE(menu.tracks, QList<quint32>({1, 3}));
        catalog.reply({1, 0x1202, {0, 0, artist, album}}, menu);
        QCOMPARE(menu.tracks, QList<quint32>({1}));
        catalog.reply({1, 0x1003, {0, 0}}, menu);
        QCOMPARE(menu.rows.size(), 2);
        QCOMPARE(menu.rows[0][3].toString(), QString("Club"));
        QCOMPARE(menu.rows[0][8].toUInt(), album);
        catalog.reply({1, 0x1103, {0, 0, album}}, menu);
        QCOMPARE(menu.tracks, QList<quint32>({1, 2}));
        catalog.reply({1, 0x1103, {0, 0, 999}}, menu);
        QVERIFY(menu.tracks.isEmpty());
        catalog.reply({2,0x1105,{0,0,0,1}},menu);
        QCOMPARE(menu.rows.first().at(6).toInt(),1);
        catalog.reply({3,0x1105,{0,0,1,1}},menu);
        QCOMPARE(menu.rows.first().at(6).toInt(),8);
        catalog.reply({4,0x1105,{0,0,2,0}},menu);
        QCOMPARE(menu.tracks,QList<quint32>({2,1}));
        auto page = catalog.reply({5,0x3000,{0,1,1}},menu);
        Message m;
        const int header=m.parse(page);
        QVERIFY(header>0 && m.type==0x4001);
        QVERIFY(m.parse(page.mid(header))>0);
        QCOMPARE(m.args.at(3).toString(),QString("Alpha"));
        QCOMPARE(m.args.at(8).toInt(), 1);
        catalog.reply({6,0x1500,{0,0,0,"ARTIST"}},menu);
        QCOMPARE(menu.tracks,QList<quint32>({2}));
        QVERIFY(!catalog.lookup(QByteArray(32,0)+be(5)+"../db",4));
        for (auto id : {2,1,2}) {
            const auto* song=catalog.track(id);
            QVERIFY(song);
            auto args=QByteArray(32,0)+be(song->alias.size())+song->alias;
            QCOMPARE(catalog.lookup(args,4),song);
            QFile dummy;
            const auto base=be(1)+be(0)+be(2)+be(100003)+be(2);
            const auto info=Export{}.rpc(base+be(4)+QByteArray(16,0)+args,100003,1,2,dummy,{},&catalog);
            QCOMPARE(info.size(),128);
            auto call=base+be(6)+QByteArray(16,0)+info.mid(28,32)+be(0)+be(1)+be(1);
            const auto data=Export{}.rpc(call,100003,1,2,dummy,{},&catalog);
            QCOMPARE(data.right(4).left(1),id==1 ? QByteArray("a") : QByteArray("b"));
            const auto body = base + be(6) + QByteArray(16, 0) + info.mid(28, 32);
            const auto block = Export{}.rpc(body + be(32768) + be(32768) + be(32768), 100003, 1, 2, dummy, {}, &catalog);
            QCOMPARE(block.mid(100), QByteArray(32768, id == 1 ? 'a' : 'b'));
            catalog.reply({7, 0x2102, {0, id}}, menu);
            QCOMPARE(menu.rows.at(4).at(0).toUInt(), 98305u);
            QCOMPARE(menu.rows.at(1).at(1).toInt(), id == 1 ? 12 : 8);
        }

        // Exercise the same TCP envelope a player uses, then read the result
        // through a second client and through a fresh SQLite snapshot.
        QTcpSocket lookup, client;
        lookup.connectToHost(QHostAddress::LocalHost, 12523);
        QVERIFY(lookup.waitForConnected(1000));
        lookup.write(be(15) + QByteArray("RemoteDBServer\0", 15));
        QVERIFY(lookup.waitForReadyRead(1000));
        const auto port = lookup.readAll();
        QCOMPARE(port.size(), 2);
        client.connectToHost(QHostAddress::LocalHost, qFromBigEndian<quint16>(port.constData()));
        QVERIFY(client.waitForConnected(1000));
        const auto hello = QByteArray(1,17)+be(1);
        client.write(hello);
        QVERIFY(client.waitForReadyRead(1000));
        QCOMPARE(client.readAll(), hello);
        auto ask = [&](Message request) {
            client.write(request.encode());
            QByteArray input;
            Message reply;
            while (client.waitForReadyRead(2000)) {
                input += client.readAll();
                if (reply.parse(input) > 0 && reply.id == request.id)
                    return reply;
            }
            return Message{};
        };
        QSignalSpy stored(&source, &LinkSource::editSaved);
        QCOMPARE(ask({1,0,{5}}).type, 0x4000);
        const auto list = ask({2,0x2b04,{0,1}}).args.value(3).toByteArray();
        QVERIFY(list.size() >= 0x7c);
        auto record = list.left(qFromLittleEndian<quint32>(list.constData()));
        record[4] = 2;
        qToLittleEndian<quint32>(3050,record.data()+12);
        Message save{3,0x2705,{0,1,1,int(record.size()),record}};
        Message refused;
        QList<QVariantList> rows;
        QVERIFY(refused.parse(catalog.track(1)->reply(save,rows,0)) > 0);
        QCOMPARE(refused.args.value(1).toInt(),50);
        auto result = ask(save);
        QCOMPARE(result.type,0x4e02);
        QCOMPARE(result.args.at(0).toInt(),0x2705);
        QCOMPARE(result.args.at(1).toInt(),0);
        QTRY_COMPARE(stored.size(),1);
        const auto points = fetch(QHostAddress::LocalHost,5,4,1).value("cues").toList();
        QCOMPARE(points.size(),4);
        QCOMPARE(points.first().toMap().value("ms").toInt(),3050);
        QCOMPARE(points.first().toMap().value("label").toString(),QString("Einstieg 🎧"));
        QCOMPARE(points.first().toMap().value("color").toString(),QString("#ff2288"));
        auto bad = save;
        bad.args[3] = 1;
        QCOMPARE(ask(bad).args.at(1).toInt(),50);
        qToLittleEndian<quint32>(3100,record.data()+12);
        save.args[4] = record;
        QCOMPARE(ask(save).args.at(1).toInt(),0);
        save.args[2] = 0;
        QCOMPARE(ask(save).args.at(1).toInt(),0);
        QByteArray memory(36,0);
        qToLittleEndian<quint32>(600,memory.data()+12);
        auto unseen = ask({4,0x2105,{0,3,1,36,memory}});
        QCOMPARE(unseen.type,0x4702);
        QCOMPARE(unseen.args.at(1).toInt(),50);
        const auto legacy = ask({4,0x2105,{0,1,1,36,memory}});
        QCOMPARE(legacy.type,0x4702);
        QCOMPARE(legacy.args.at(1).toInt(),0);
        QCOMPARE(ask({5,0x2605,{0,1,100}}).args.at(1).toInt(),0);
        for (int i=0; i<2; ++i)
            QCOMPARE(ask({6,0x2605,{0,1,65436}}).args.at(1).toInt(),0);
        QCOMPARE(ask({7,0x2804,{0,1}}).args.at(1).toInt(),65436);
        const auto gridReply = ask({8,0x2204,{0,1}});
        QCOMPARE(gridReply.args.at(3).toByteArray(),media.value("grid").toByteArray());
        QCOMPARE(gridReply.args.at(4).toInt(),65436);
        LinkCatalog fresh;
        QVERIFY(fresh.read(path));
        Export persisted = *fresh.track(1);
        QCOMPARE(persisted.cues.size(),4);
        QCOMPARE(persisted.cues.first().toMap().value("slot").toInt(),8);
        QCOMPARE(persisted.cues.last().toMap().value("ms").toInt(),4000);
        persisted.readGrid(path);
        QCOMPARE(qFromLittleEndian<quint32>(persisted.grid.constData()+24),150u);
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE","link_local");
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("SELECT first_beat_sample,beatgrid_user_modified FROM Tracks WHERE id='a'"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(),6615);
            QCOMPARE(q.value(1).toInt(),1);
            QVERIFY(q.exec("SELECT position_sec FROM TempoNodes"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toDouble(),0.15);
            QVERIFY(q.exec("UPDATE Tracks SET beatgrid_locked_by_user=1"));
            QVERIFY(q.exec("INSERT INTO CuePoints VALUES ('a',1,5.5,'Local','#ffffff')"));
        }
        QSqlDatabase::removeDatabase("link_local");
        QCOMPARE(ask({9,0x2605,{0,1,30}}).args.at(1).toInt(),1);
        save.args[2] = 1;
        QCOMPARE(ask(save).args.at(1).toInt(),50);
        LinkCatalog preserved;
        QVERIFY(preserved.read(path));
        QCOMPARE(preserved.track(1)->cues.first().toMap().value("label").toString(),QString("Local"));
    }

    void monitorLoopAlignment()
    {
        Export song;
        song.setGrid({{0.,1}, {0.50,2}, {1.,3}, {1.5,4}, {1.99,1}, {2.47,2}});
        QVariantMap fields{{"loopStart", 7 * 0.065536}, {"loopEnd", 37 * 0.065536}, {"loopBeats",4}};
        const auto loop = displayLoop(fields, song.grid);
        QVERIFY(loop.aligned);
        QCOMPARE(loop.start, 0.50);
        QCOMPARE(loop.end, 2.47);
        fields["loopBeats"] = 3;
        QVERIFY(!displayLoop(fields, song.grid).aligned);
        fields["loopBeats"] = 4;
        fields["loopStart"] = 0.31;
        QCOMPARE(displayLoop(fields, song.grid).start, 0.31);
        QVERIFY(!displayLoop(fields, {}).aligned);
        song.addCue(0, 0.331, 2.449, "Off grid", "");
        fields["cues"] = song.cues;
        QCOMPARE(displayLoop(fields, {}).start, 0.331);
        QCOMPARE(displayLoop(fields, {}).end, 2.449);
        PlayerClock clock;
        QVariantMap status{{"track",1},{"playState",4},{"playing",true},{"looping",true},
                           {"loopStart",0.0},{"loopEnd",0.5},{"beat",1}};
        clock.observe(0, status, song.grid);
        QCOMPARE(clock.position(625), 0.125);
        clock.precise(630, 2.0);
        QCOMPARE(clock.position(630), 2.0);
    }

    void monitorLoopsAndMixer()
    {
        QByteArray p(0x1ca, 0);
        p.replace(0, 10, magic);
        p[10] = 10;
        p[123] = 4;
        p.replace(124, 4, "1.20");
        p[157] = 9;
        p[165] = 8;
        p.replace(0x1be, 4, be(30));
        p[0x1c9] = 4;
        const auto loop = decode(50002, p)->fields;
        QVERIFY(loop.value("looping").toBool());
        QCOMPARE(loop.value("firmware").toString(), QString("1.20"));
        QCOMPARE(loop.value("jogMode").toString(), QString("VINYL"));
        QCOMPARE(loop.value("cueBeats").toInt(), 8);
        p[157] = 11;
        p[186] = 1;
        p.replace(164, 2, QByteArray::fromHex("01ff"));
        const auto emergency = decode(50002, p)->fields;
        QVERIFY(emergency.value("slipping").toBool());
        QVERIFY(emergency.value("emergency").toBool());
        QCOMPARE(emergency.value("cueBeats").toInt(), -1);
        QCOMPARE(loop.value("loopEnd").toDouble(), 1.96608);
        QCOMPARE(loop.value("loopBeats").toInt(), 4);
        QCOMPARE(decode(50002, p.left(208))->fields.value("loopEnd").toDouble(), 0.);
        p[123] = 5;
        QCOMPARE(decode(50002, p.left(0x1c2))->fields.value("loopEnd").toDouble(), 1.96608);
        QCOMPARE(decode(50002, p.left(0x1c2))->fields.value("loopBeats").toInt(), 0);
        p[123] = 3;
        p.replace(0x1be, 4, be(0));
        QCOMPARE(decode(50002, p)->fields.value("loopEnd").toDouble(), 0.);
        p[10] = 0x39;
        p.replace(11, 7, "DJM-V10");
        p[47] = 98;
        p[0xcc] = 1;
        const auto mix = decode(50002, p)->fields.value("mix").toMap();
        QCOMPARE(mix.value("strips").toList().size(), 6);
        QCOMPARE(mix.value("strips").toList().first().toMap().value("fader").toInt(), 98);
        QVERIFY(mix.value("fxOn").toBool());
        QVERIFY(!decode(50002, p.left(0xe5)));
        p[10] = 2;
        p.replace(36, 4, QByteArray::fromHex("00010202"));
        QCOMPARE(decode(50001, p.left(40))->fields.value("faderCommand").toString(), QString("CH 1 START  ·  CH 2 STOP"));
        p[37] = p[38] = 0;
        p[10] = 0x29;
        p[33] = 33;
        p[39] = 0x30;
        p.replace(40, 4, be(1048576));
        p.replace(46, 2, be(12500).right(2));
        const auto mixer = decode(50002, p)->fields;
        QVERIFY(mixer.value("sync").toBool() && mixer.value("master").toBool());
        QCOMPARE(mixer.value("bpm").toDouble(), 125.);
        p[10] = 3;
        p[36] = p[46] = 1;
        p[39] = p[45] = 0;
        QCOMPARE(decode(50001, p.left(53))->fields.value("channels").toList(),
                 QVariantList({true, false, false, false, false, true}));
        QCOMPARE(decode(50001, p.left(45))->fields.value("channels").toList().size(), 4);
        QVERIFY(!decode(50001, p.left(44)));
    }

    void cueFormats()
    {
        Export song;
        song.id = 42;
        song.addCue(2, 0, 0, "Start", "#11ff55");
        song.addCue(4, 1, 0, "D", "");
        song.addCue(0, 3.125, 6, "Loop", "");
        song.addCue(0, 3.125, 6, "Duplicate", "");
        song.addCue(3, -1, 0, "Invalid", "");
        QList<QVariantList> menu;
        for (quint16 type : {0x2104, 0x2b04}) {
            Message m;
            const auto response = song.reply({9, type, {1, song.id}}, menu, 10);
            QCOMPARE(m.parse(response), response.size());
            const auto cues = decodeCues(m);
            if (type == 0x2104) {
                QCOMPARE(cues.size(), 2);
                QCOMPARE(cues[0].toMap().value("ms").toInt(), 3125);
                QCOMPARE(cues[0].toMap().value("endMs").toInt(), 6000);
                QCOMPARE(cues[1].toMap().value("slot").toInt(), 2);
            } else {
                QCOMPARE(cues.size(), 3);
                QCOMPARE(m.args[3].toByteArray().mid(4, 16).toHex(), QByteArray("020001000000e80300000000ffffffff"));
                m.args[3] = QByteArray(m.args[2].toInt(), 0);
                QVERIFY(decodeCues(m).isEmpty());
            }
        }
        Message vbr;
        const auto map = song.reply({7, 0x2504, {1, song.id}}, menu, 10);
        QCOMPARE(vbr.parse(map), map.size());
        QCOMPARE(vbr.type, 0x4502);
        QCOMPARE(vbr.args[3].toByteArray(), QByteArray(1604, 0));
        for (quint16 type : {0x2205, 0x2005, 0x3201, 0x3203, 0x3503})
            QVERIFY(song.reply({7, type, {}}, menu, 10).isEmpty());
        for (quint16 type : {0x2101, 0x2201, 0x2105, 0x2705}) {
            Message m;
            const auto response = song.reply({8, type, {1, song.id}}, menu, 10);
            QCOMPARE(m.parse(response), response.size());
            QCOMPARE(m.type, type == 0x2705 ? 0x4e02 : 0x4702);
            QCOMPARE(m.args[1].toInt(), 50);
        }
    }

    void emptyCueTable()
    {
        Export song;
        song.id = 76543;
        QList<QVariantList> menu;
        const auto packet = song.reply({ 7, 0x2104, { 0x01080401, song.id } }, menu, 100);
        Message m;
        QCOMPARE(m.parse(packet), packet.size());
        QCOMPARE(m.type, 0x4702);
        QCOMPARE(m.id, 7u);
        QCOMPARE(m.args.size(), 11);
        QCOMPARE(m.args[9].toInt(), 0);
        QVERIFY(m.args[10].toByteArray().isEmpty());
        QCOMPARE(m.args[4].toInt(), 36);
        QVERIFY(m.args[3].toByteArray().isEmpty());
        QVERIFY(m.args[8].toByteArray().isEmpty());
    }

    void onlySelectedFile()
    {
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("abcdef");
        file.flush();
        Export track { 77, file.fileName(), "Song", "Artist", 12, 12800, 1, "song.mp3" };
        const auto call = be(1) + be(0) + be(2) + be(100003) + be(2);
        const auto lookup = call + be(4) + QByteArray(48, 0);
        auto result = track.rpc(lookup + be(3) + "../", 100003, 1, 2, file);
        QCOMPARE(word(result, 24), 2u);
        result = track.rpc(lookup + be(8) + "song.mp3", 100003, 1, 2, file);
        QCOMPARE(word(result, 24), 0u);
        const auto read = call + be(6) + QByteArray(16, 0) + result.mid(28, 32) + be(2) + be(3) + be(3);
        QCOMPARE(track.rpc(read, 100003, 1, 2, file).right(4), QByteArray("cde\0", 4));
        for (int offset : {6, 8}) {
            const auto eof = track.rpc(read.chopped(12) + be(offset) + be(8192) + be(8192), 100003, 1, 2, file);
            QCOMPARE(word(eof, 24), 0u);
            QCOMPARE(eof.size(), 100);
            QCOMPARE(word(eof, 96), 0u);
        }
        for (int i = 0; i < 40; ++i)
            QVERIFY(track.rpc(read.left(i), 100003, 1, 2, file).isEmpty());
    }
};
QTEST_GUILESS_MAIN(LinkTests)
#include "dj_link_tests.moc"
