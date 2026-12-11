#include "controllers/flx10/Flx10Protocol.h"
#include "controllers/flx10/Flx10DisplayPosition.h"
#include "controllers/flx10/Flx10ConnectionPolicy.h"
#include "controllers/flx10/Flx10WaveformRefresh.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include "controllers/flx10/Flx10HidReport.h"
#include "controllers/flx10/Flx10HidSupport.h"
#if defined(Q_OS_MACOS)
#include "controllers/flx10/Flx10MacHidTransport.h"
#include <IOKit/IOReturn.h>
#if !defined(BROCKDJ_FLX10_HAS_HID)
#error macOS HID must be available without libusb
#endif
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_ARM_64)
#if !defined(BROCKDJ_FLX10_HAS_WIN_HID) || !defined(BROCKDJ_FLX10_HAS_HID)
#error Windows ARM64 HID must be available without libusb
#endif
#elif defined(Q_OS_LINUX) && !defined(BROCKDJ_HAS_LIBUSB)
#if defined(BROCKDJ_FLX10_HAS_HID)
#error Linux HID must not be enabled without libusb
#endif
#elif !defined(Q_OS_LINUX)
#if defined(BROCKDJ_FLX10_HAS_HID)
#error HID must not be advertised on unsupported platforms
#endif
#endif

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>

namespace {

using flx10_protocol::jogPhaseBytes;
using flx10_protocol::kJogPhaseTicksPerRevolution;
using flx10_protocol::kJogPhaseTicksPerSecond;
using flx10_protocol::kJogRevolutionSeconds;

void connectionRetriesRequireAReason()
{
    using flx10::ConnectionFailure;
    flx10::ConnectionPolicy policy;
    int opened = 0;
    auto poll = [&](const QString& identity, int now) { if (policy.shouldAttempt(identity, now)) ++opened; };
    for (const auto failure : {ConnectionFailure::Absent, ConnectionFailure::Incompatible,
                               ConnectionFailure::Denied, ConnectionFailure::Ambiguous}) {
        policy.enable("device-1"); policy.failed(failure, 0);
        for (int tick = 0; tick < 1000; ++tick) poll("device-1", tick * 5000);
        assert(opened == 0); // Stable errors must never reopen the transport.
    }
    poll("device-2", 5000000); assert(opened == 1);
    policy.connected(); poll("device-2", 6000000); assert(opened == 1);
    policy.failed(ConnectionFailure::Transient, 6000000);
    poll("device-2", 6004999); assert(opened == 1);
    poll("device-2", 6005000); assert(opened == 2);
    policy.failed(ConnectionFailure::Transient, 6005000);
    poll("device-2", 6019999); assert(opened == 2);
    poll("device-2", 6020000); assert(opened == 3);
    policy.failed(ConnectionFailure::Transient, 6020000);
    for (int tick = 0; tick < 1000; ++tick) poll("device-2", 6020000 + tick * 5000);
    assert(opened == 3);
    policy.reset("device-2"); // Manual refresh gets a new retry budget.
    policy.failed(ConnectionFailure::Transient, 0); poll("device-2", 5000); assert(opened == 4);
    policy.disable(); poll("device-3", 10000000); assert(opened == 4);
    policy.enable(""); policy.failed(ConnectionFailure::Absent, 0);
    poll("", 10000000); assert(opened == 4);
    poll("replugged", 10000001); assert(opened == 5);

    // An opened interface can still fail its first report. Only confirmed
    // report delivery should restore the full reconnect budget.
    policy.enable("screen");
    policy.failed(ConnectionFailure::Transient, 0);
    assert(policy.shouldAttempt("screen", 5000));
    policy.failed(ConnectionFailure::Transient, 5100);
    assert(!policy.shouldAttempt("screen", 10100));
    assert(policy.shouldAttempt("screen", 20100));
    policy.failed(ConnectionFailure::Transient, 20200);
    assert(!policy.retryPending());
    policy.connected();
    policy.failed(ConnectionFailure::Transient, 20300);
    assert(policy.shouldAttempt("screen", 25300));
}

void waveformRefreshDeliversTheFinalPublication()
{
    Flx10WaveformRefresh refresh;
    int sourceRevision = 0;
    int deliveredRevision = -1;
    int calls = 0;
    refresh.setCallback([&] { deliveredRevision = sourceRevision; ++calls; });
    auto wait = [](int milliseconds) {
        QEventLoop loop;
        QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
        loop.exec();
    };
    refresh.request(); // Track loaded before the waveform is available.
    assert(calls == 1 && deliveredRevision == 0);
    for (int revision = 1; revision <= 100; ++revision) {
        sourceRevision = revision;
        refresh.request();
    }
    assert(calls == 1);
    wait(350);
    assert(calls == 2 && deliveredRevision == 100);
    wait(300);
    assert(calls == 2); // No polling or redundant work after the burst.
    refresh.request();
    assert(calls == 3);
    refresh.request();
    refresh.reset(); // Eject / disconnect cancels delayed work.
    wait(350);
    assert(calls == 3);
    refresh.request();
    assert(calls == 4); // A new track starts immediately.
}

void nativeHidReportLayout()
{
    using namespace flx10_protocol;
    AudioPresentationPosition clock {2.0, 100.0, 1.0, 10.0, 1.0, 3.0, 7, 0};
    // The control-thread fallback deliberately stays fixed while audio advances.
    assert(std::abs(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.01, 100.04,
                                           true, false, false, false) - 2.03) < 1e-9);
    clock.seconds = 2.99;
    assert(std::abs(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.0, 100.02,
                                           true, false, false, false) - 1.01) < 1e-9);
    assert(flx10::displayPosition(clock, 8, 0.5, 10.0, 0.0, 100.02,
                                  true, false, false, false) == 0.5);
    assert(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.01, 100.02,
                                  true, true, false, false) == 0.5);
    assert(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.01, 100.02,
                                  false, false, false, false) == 0.5);
    assert(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.01, 100.02,
                                  true, false, false, true) == 0.5);
    clock = {1.01, 100.0, -1.0, 10.0, 1.0, 3.0, 7, 0};
    assert(std::abs(flx10::displayPosition(clock, 7, 0.5, 10.0, 0.0, 100.02,
                                           true, false, true, false) - 2.99) < 1e-9);
    for (double latency : {0.0, 0.005, 0.025, 0.1}) {
        assert(compensatedDisplayPosition(1.0, 1.0, latency, true, false, false) == 1.0);
        assert(compensatedDisplayPosition(0.0, 1.0, latency, true, false, true) == 0.0);
    }
    assert(compensatedDisplayPosition(0.5, 1.0, 0.025, true, false, false) == 0.475);
    assert(compensatedDisplayPosition(0.5, 1.0, 0.025, true, true, false) == 0.5);
    HidDeckLoadFence deckA, deckB;
    deckA.begin(1);
    deckB.begin(1);
    deckB.delivered(1);
    assert(!deckA.allows(1) && deckB.allows(1)); // A PLAY update cannot overtake the load.
    deckA.begin(2);
    deckA.delivered(1);
    assert(!deckA.allows(1) && !deckA.allows(2)); // Track A was replaced during upload.
    deckA.delivered(2);
    assert(!deckA.allows(1) && deckA.allows(2) && deckB.allows(1));
    struct QueuedReport {
        QByteArray bytes;
        std::uint64_t batch = 0;
        std::optional<std::uint64_t> enableLiveEpoch = {};
    };
    const auto report = [](int deck, int command) {
        QByteArray bytes(kHidPacketSize, '\0');
        put8(bytes, 0, deckByte(deck));
        put8(bytes, 1, command);
        return bytes;
    };
    deckA.begin(3);
    auto queue = std::deque<QueuedReport>{
        {report(1, 0x36)}, {report(2, 0x36)}, {report(1, 0x30), 4},
        {report(1, 0x35), 5, 3}, {report(1, 0x36)},
    };
    discardQueuedWaveformWindows(queue, 1);
    assert(queue.size() == 3 && queue[0].bytes == report(2, 0x36)
           && queue[1].bytes == report(1, 0x30));
    assert(!deckA.allows(3) && queue.back().enableLiveEpoch == 3);
    deckA.delivered(*queue.back().enableLiveEpoch);
    queue.push_back({report(1, 0x36)});
    discardQueuedWaveformWindows(queue, 1);
    assert(queue.size() == 3 && deckA.allows(3) && deckB.allows(1));
    HidPacketFairness fairness;
    int uploaded = 0;
    int burst = 0;
    // A slow transport always has fresh status pending at each completion.
    // Every third opportunity must nevertheless advance track initialization.
    for (int opportunity = 0; opportunity < 300; ++opportunity) {
        if (fairness.takeDisplay(true, true)) {
            assert(++burst <= 2);
        } else {
            ++uploaded;
            burst = 0;
        }
    }
    assert(uploaded == 100);
    for (int opportunity = 0; opportunity < 10; ++opportunity)
        assert(fairness.takeDisplay(true, false));
    assert(!fairness.takeDisplay(false, true));
#if defined(Q_OS_MACOS)
    static_assert(flx10::kHidTransportAvailable);
#elif !defined(BROCKDJ_FLX10_HAS_HID)
    static_assert(!flx10::kHidTransportAvailable);
#endif
    const QByteArray descriptor = QByteArray::fromHex(
        "0600ff0901a101150026ff00750896800009019102c0");
    assert(isScreenHidInterface(5, descriptor));
    assert(!isScreenHidInterface(4, descriptor));
    assert(!isScreenHidInterface(-1, descriptor));
    assert(!isScreenReportDescriptor({}));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("7508968000")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("7508957f9102")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("75089681009102")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("851075089680009102")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("850075089680009102")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("75089680")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("b475089680009102")));
    assert(!isScreenReportDescriptor(QByteArray::fromHex("fe010000")));
    assert(isScreenReportDescriptor(QByteArray::fromHex("7508954091029102")));
    assert(isScreenReportDescriptor(QByteArray::fromHex(
        "75089540a475109520b491029102")));

    for (int deck = 1; deck <= 4; ++deck) {
        const QByteArray packet = encodeXx27Packet(deck, {});
        const auto report = nativeScreenReport(packet);
        assert(report && report->id == 0);
        assert(report->bytes.size() == kHidPacketSize);
        assert(report->bytes.data() == packet.constData());
        assert(static_cast<std::uint8_t>(report->bytes[0]) == deckByte(deck));
        assert(report->bytes[1] == char(0x27));
        assert(!nativeScreenReport(QByteArray(1, '\0') + packet));
        assert(!nativeScreenReport(packet.first(kHidPacketSize - 1)));
        const auto windowsReport = windowsScreenReport(packet);
        assert(windowsReport && windowsReport->front() == '\0');
        assert(QByteArrayView(windowsReport->data() + 1, kHidPacketSize) == QByteArrayView(packet));
        assert(!windowsScreenReport(QByteArray(1, '\0') + packet));
        assert(!windowsScreenReport(packet.first(kHidPacketSize - 1)));
    }
#if defined(Q_OS_MACOS)
    Flx10MacHidTransport transport;
    int transferred = -1;
    assert(transport.write(QByteArray(kHidPacketSize, '\0'), transferred)
           == kIOReturnNoDevice);
    assert(transferred == 0);
    transport.close();
    transport.close();
#endif
}

void basicEncoding()
{
    assert(jogPhaseBytes(0.0).value() == 0);
    assert(jogPhaseBytes(0.128).value() == 256);
    assert(jogPhaseBytes(0.5).value() == 1000);
    assert(jogPhaseBytes(kJogRevolutionSeconds).value() == 0);
    assert(jogPhaseBytes(std::numeric_limits<double>::quiet_NaN()).value() == 0);
    assert(jogPhaseBytes(std::numeric_limits<double>::infinity()).value() == 0);
}

void continuousAtDisplayRate()
{
    constexpr double displayPeriod = 1.0 / 60.0;
    std::uint16_t previous = jogPhaseBytes(0.0).value();
    for (int frame = 1; frame < 60 * 60 * 4; ++frame) {
        const std::uint16_t current = jogPhaseBytes(frame * displayPeriod).value();
        const int circularDelta = (static_cast<int>(current) - static_cast<int>(previous)
                                   + kJogPhaseTicksPerRevolution)
            % kJogPhaseTicksPerRevolution;
        const int expected = static_cast<int>(displayPeriod * kJogPhaseTicksPerSecond);
        assert(circularDelta >= expected - 1);
        assert(circularDelta <= expected + 1);
        previous = current;
    }
}

void jogStateUsesProtocolCadence()
{
    static_assert(flx10_protocol::kJogStateIntervalMs == 5,
                  "FLX10 xx27 state must remain on its 200 Hz protocol clock");
}

void waveformMarkersUseTheVisiblePwv5Path()
{
    QByteArray waveform;
    for (int index = 0; index < 300; ++index)
        waveform += flx10_protocol::encodePwv5Entry(4, 1, 2, 3);

    assert(flx10_protocol::overlayPwv5Marker(
        waveform, 1.0, 2.0, 1, 31, 7, 4, 0));
    const QByteArray amber = flx10_protocol::encodePwv5Entry(31, 7, 4, 0);
    for (int entry = 149; entry <= 151; ++entry)
        assert(waveform.mid(entry * 2, 2) == amber);
    assert(!flx10_protocol::overlayPwv5Marker(
        waveform, -1.0, 2.0, 1, 31, 7, 7, 7));
    assert(!flx10_protocol::overlayPwv5Marker(
        waveform, 20.0, 2.0, 1, 31, 7, 7, 7));

    assert(flx10_protocol::waveformEntryForTimeline(60.0, 120.0, 301) == 150);
    assert(flx10_protocol::waveformEntryForTimeline(120.0, 120.0, 301) == 300);
    assert(flx10_protocol::waveformEntryForTimeline(1.0, 0.0, 301) == -1);

    static_assert(flx10_protocol::kUploadWindowsPerTick == 2);
    static_assert(flx10_protocol::kHidTransferTimeoutMs <= 8);
    static_assert(flx10_protocol::kHidTransientRetries == 1);
    static_assert(flx10_protocol::kXx36TrickleIntervalMs == 50,
                  "each loaded FLX10 deck needs its own 20 Hz waveform keepalive");
}

void longPositionDoesNotOverflow()
{
    for (double seconds : {60.0, 3600.0, 86400.0, 1.0e6, 1.0e9}) {
        const auto phase = jogPhaseBytes(seconds);
        assert(phase.value() < kJogPhaseTicksPerRevolution);
        assert(phase.high <= 0x0E);
    }
}

void tempoDoesNotMoveAbsoluteProgress()
{
    flx10_protocol::DeckDisplaySnapshot snapshot;
    snapshot.sourcePositionSec = 300.0;
    snapshot.trackDurationSec = 600.0;
    snapshot.bpm = 120.0;
    snapshot.tempoPercent = 0.0;
    const QByteArray neutral = flx10_protocol::encodeXx27Packet(1, snapshot);

    snapshot.tempoPercent = 10.0;
    snapshot.bpm = 132.0;
    const QByteArray faster = flx10_protocol::encodeXx27Packet(1, snapshot);
    snapshot.tempoPercent = -10.0;
    snapshot.bpm = 108.0;
    const QByteArray slower = flx10_protocol::encodeXx27Packet(1, snapshot);

    // Position and source duration fields stay byte-identical. Only BPM/tempo
    // metadata may differ when the fader moves at a fixed source cursor.
    assert(neutral.mid(5, 8) == faster.mid(5, 8));
    assert(neutral.mid(5, 8) == slower.mid(5, 8));
    assert(neutral.mid(13, 5) != faster.mid(13, 5));
    assert(neutral.mid(13, 5) != slower.mid(13, 5));

    const auto timeline = flx10_protocol::xx27TimelineEncoding(
        snapshot.sourcePositionSec, snapshot.trackDurationSec);
    assert(std::abs(timeline.progress() - 0.5) < 1.0e-12);
}

void latestDisplayStateWinsWithoutBacklog()
{
    flx10_protocol::LatestDisplayPacketSlots pendingDisplay;
    bool replaced = false;
    for (std::uint64_t sequence = 1; sequence <= 1000; ++sequence) {
        flx10_protocol::DeckDisplaySnapshot snapshot;
        snapshot.sourcePositionSec = static_cast<double>(sequence) * 0.001;
        snapshot.trackDurationSec = 120.0;
        replaced = pendingDisplay.publish(
            flx10_protocol::encodeXx27Packet(1, snapshot), sequence);
    }
    assert(replaced);
    assert(pendingDisplay.size() == 1);

    flx10_protocol::DeckDisplaySnapshot deckTwo;
    deckTwo.sourcePositionSec = 42.0;
    deckTwo.trackDurationSec = 120.0;
    assert(!pendingDisplay.publish(flx10_protocol::encodeXx27Packet(2, deckTwo), 2000));
    assert(pendingDisplay.size() == 2);

    const auto deckOneLatest = pendingDisplay.takeNext();
    const auto deckTwoLatest = pendingDisplay.takeNext();
    assert(deckOneLatest && deckOneLatest->sequence == 1000);
    assert(deckTwoLatest && deckTwoLatest->sequence == 2000);
    assert(pendingDisplay.empty());
}

void nativeCueAndPadReports()
{
    using namespace flx10_protocol;
    const Xx30Cues cues {{
        {16.129, 1, true}, {18.100, 3, true}, {18.322, 0x0d, true}, {19.952, 4, true},
        {19.435, 7, true}, {19.763, 0x10, true}, {17.269, 0x0a, true}, {19.663, 0x0f, true}
    }};
    const auto report = encodeXx30Packet(2, true, 183.589, cues);
    assert(report.size() == 128);
    assert(report.left(10) == QByteArray::fromHex("20300100010003034d02"));
    assert(report.mid(10, 48) == QByteArray::fromHex(
        "010100108100010300126400010d0012420101040013b803"
        "01070013b30101100013fb02010a00110d01010f00139702"));
    assert(report.mid(58) == QByteArray(70, '\0'));
    auto edited = cues;
    edited[1] = {};
    edited[2].code = 7;
    const auto updated = encodeXx30Packet(4, true, 183.589, edited);
    assert(updated[0] == char(0x40));
    assert(updated.mid(16, 6) == QByteArray(6, '\0'));
    assert(updated.mid(22, 6) == QByteArray::fromHex("010700124201"));
    assert(encodeXx30Packet(4, false, 183.589, edited)[10] == char(0xff));

    Xx39Overview overview;
    const std::array styles {0x2a, 0x25, 0x01, 0x1f, 0x15, 0x35, 0x0e, 0x3a};
    const QStringList labels {"00:16", "00:18", "00:18", "00:20", "00:19", "00:20", "00:17", "00:20"};
    overview[0].text = QStringLiteral("HOT CUE");
    for (int i = 0; i < 8; ++i)
        overview[i + 1] = {static_cast<uint8_t>(styles[i]), labels[i], 2};
    const auto fragments = encodeXx39Packets(1, overview);
    QByteArray payload;
    for (int i = 0; i < kXx39Fragments; ++i) {
        assert(fragments[i].size() == 128);
        assert(fragments[i].left(6) == QByteArray::fromHex(QByteArray("10390") + QByteArray::number(i + 1) + "000300"));
        payload += fragments[i].mid(6);
    }
    QByteArray expected = QByteArray(1, '\0') + QByteArray("HOT CUE").leftJustified(31, '\0');
    for (int i = 0; i < 8; ++i)
        expected += QByteArray(1, static_cast<char>(styles[i]))
            + labels[i].toLatin1().leftJustified(30, '\0') + char(2);
    assert(payload == expected.leftJustified(366, '\0'));
    overview[4] = {0x3f, {}, 2};
    const auto changed = encodeXx39Packets(3, overview);
    assert(changed[1][0] == char(0x30));
    assert(changed[1][12] == char(0x3f)); // Slot 4 starts at 128; fragment 2 starts at 122.

    const auto checkIndicator = [&](double position, int state, int code) {
        DeckDisplaySnapshot frame;
        frame.sourcePositionSec = position;
        frame.trackDurationSec = 183.589;
        frame.hotCue = cueIndicator(cues, position);
        const auto packet = encodeXx27Packet(1, frame);
        assert(packet[3] == char(0x80));
        assert(packet[18] == char(state) && packet[19] == char(code));
        frame.displayFlags = 0x88;
        const auto experimental = encodeXx27Packet(1, frame);
        assert(experimental[3] == char(0x88) && experimental.mid(4) == packet.mid(4));
    };
    checkIndicator(2.0, 0, 1);
    checkIndicator(13.941, 4, 1);
    checkIndicator(15.063, 4, 1);
    checkIndicator(16.148, 5, 1);
    checkIndicator(17.042, 5, 0x0a);
    checkIndicator(17.274, 5, 0x0a);
    checkIndicator(19.963, 5, 4);
    checkIndicator(16.08, 5, 1);
    checkIndicator(21.940, 4, 4);
    assert(cueIndicator({}, 16.148).slot == -1);
}

void nativeCueProgress()
{
    using namespace flx10_protocol;
    for (const int sign : {-1, 1}) {
        for (int step = 0; step < 5; ++step) {
            const int boundaryMs = 900 + step * 1800;
            assert(cueProximityLevel(sign * (boundaryMs - 1) / 1000.0) == 5 - step);
            assert(cueProximityLevel(sign * boundaryMs / 1000.0) == 4 - step);
        }
    }
    for (const auto& [ms, ticks] : std::array<std::pair<int, int>, 9> {{
             {-1800, 0}, {-900, 1800}, {-100, 3400}, {-1, 3598}, {0, 0},
             {1, 2}, {100, 200}, {900, 1800}, {1800, 0}
         }})
        assert(cueRelativePhaseTicks(ms / 1000.0) == ticks);
    assert(cueRelativePhaseTicks(-0.0004) == 3599 && cueRelativePhaseTicks(0.0006) == 1);
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    assert(cueProximityLevel(nan) == 0 && cueRelativePhaseTicks(nan) == 0);

    Xx30Cues cues {};
    cues[3] = {19.952, 4, true};
    assert(decodeXx30Cues(encodeXx30Packet(2, true, 183.589, cues)) == cues);
    for (const auto& [seconds, level, phase] : std::array<std::tuple<double, int, int>, 8> {{
             {19.952, 5, 0}, {19.963, 5, 22}, {20.871, 4, 1838}, {22.661, 3, 1821},
             {24.468, 2, 1833}, {26.261, 1, 1819}, {28.066, 0, 1828}, {30.544, 0, 3184}
         }}) {
        DeckDisplaySnapshot frame;
        frame.sourcePositionSec = seconds;
        frame.trackDurationSec = 183.589;
        frame.hotCue = cueIndicator(cues, seconds);
        const auto report = encodeXx27Packet(2, frame);
        const int angle = static_cast<unsigned char>(report[21]) | (static_cast<unsigned char>(report[22]) << 8);
        const int difference = std::abs(angle - phase);
        assert(std::min(difference, 3600 - difference) <= 4);
        assert(report[18] == char(level) && report[19] == 4);
        assert(report[3] == char(0x80) && report[15] == 1 && report.mid(32, 3) == QByteArray::fromHex("ffffff"));
    }
    cues[0] = {nan, 2, true};
    cues[2] = {18.0, 3, true};
    cues[5] = cues[2];
    cues[3].seconds = 20.0;
    assert(cueIndicator(cues, 19.0).slot == 2);
    assert(cueIndicator(cues, 19.0, 3).slot == 3);
    assert(cueIndicator(cues, nan).slot == -1);
    cues[3] = {};
    assert(cueIndicator(cues, 20.0).slot == 2);
}

void nativeGridReports()
{
    using namespace flx10_protocol;
    std::vector<Xx2fBeat> beats {
        {0, 189}, {2, 784}, {3, 1378}, {4, 1973},
        {0, 2568}, {2, 3163}, {3, 3757}, {4, 4352}
    };
    // Capture prefix followed by synthetic variable-length intervals to
    // exercise record reassembly at both aligned and unaligned boundaries.
    while (beats.size() < 523)
        beats.push_back({2, beats.back().milliseconds + (beats.size() % 3 == 0 ? 501u : 692u)});
    const auto reports = encodeXx2fPackets(2, beats);
    assert(reports.size() == 18);
    QByteArray payload;
    for (int i = 0; i < 18; ++i) {
        assert(reports[i].size() == 128);
        assert(reports[i][0] == char(0x20) && reports[i][1] == char(0x2f));
        assert(reports[i][2] == char(i + 1) && reports[i][3] == 0);
        assert(reports[i][4] == 18 && reports[i][5] == 0);
        payload += reports[i].mid(6);
    }
    assert(payload.left(34) == QByteArray::fromHex(
        "0b0200bd0000021003000362050004b5070000080a00025b0c0003ad0e0004001100"));
    for (std::size_t i = 0; i < beats.size(); ++i) {
        const auto offset = static_cast<qsizetype>(2 + 4 * i);
        const auto* record = reinterpret_cast<const unsigned char*>(payload.constData() + offset);
        assert(record[0] == beats[i].code);
        assert((record[1] | (record[2] << 8) | (record[3] << 16))
            == static_cast<int>(beats[i].milliseconds));
    }
    assert(payload.mid(2 + 523 * 4) == QByteArray(18 * 122 - 2 - 523 * 4, '\0'));
    const auto empty = encodeXx2fPackets(4, {});
    assert(empty.size() == 1 && empty[0].left(8) == QByteArray::fromHex("402f010001000000"));
    beats[0].milliseconds = 0x1000000;
    assert(encodeXx2fPackets(4, beats).empty());
}

void waveformSweepKeepsItsOriginAndCoversEveryWindow()
{
    constexpr int totalWindows = 37;
    constexpr int capturedStartWindow = 19;
    std::array<bool, totalWindows> seen {};
    for (int sent = 0; sent < totalWindows; ++sent) {
        const int window = flx10_protocol::waveformSweepWindow(
            capturedStartWindow, sent, totalWindows);
        assert(window >= 0 && window < totalWindows);
        assert(!seen[static_cast<std::size_t>(window)]);
        seen[static_cast<std::size_t>(window)] = true;
    }
    assert(std::all_of(seen.begin(), seen.end(), [](bool value) { return value; }));
    assert(flx10_protocol::waveformSweepWindow(-1, 0, totalWindows)
           == totalWindows - 1);
    assert(flx10_protocol::waveformSweepWindow(8, 123, 0) == 0);
}

// The grid is drawn by recolouring, so it must never change what the waveform
// says about loudness. A marker overlay does change it, which is exactly why
// the grid cannot reuse that path.
void beatgridTintsWithoutInventingTransients()
{
    QByteArray waveform;
    for (int index = 0; index < 300; ++index)
        waveform += flx10_protocol::encodePwv5Entry(index % 32, 1, 2, 3);

    const auto heightAt = [&waveform](int entry) {
        const int value = static_cast<unsigned char>(waveform[entry * 2])
            | (static_cast<unsigned char>(waveform[entry * 2 + 1]) << 8);
        return (value >> 2) & 0x1F;
    };
    const auto colourAt = [&waveform](int entry) {
        const int value = static_cast<unsigned char>(waveform[entry * 2])
            | (static_cast<unsigned char>(waveform[entry * 2 + 1]) << 8);
        return std::array<int, 3> {(value >> 13) & 0x7, (value >> 10) & 0x7,
                                   (value >> 7) & 0x7};
    };

    // A loud column keeps its height and only changes colour.
    const int loud = 31;   // height 31 % 32 == 31
    assert(heightAt(loud) == 31);
    assert(flx10_protocol::tintPwv5Entry(waveform, loud, 7, 7, 7, 8));
    assert(heightAt(loud) == 31);
    assert((colourAt(loud) == std::array<int, 3> {7, 7, 7}));

    // A near-silent column is lifted to the floor, never above it.
    const int quiet = 32;   // height 32 % 32 == 0
    assert(flx10_protocol::tintPwv5Entry(waveform, quiet, 4, 4, 4, 5));
    assert(heightAt(quiet) == 5);

    // A column already louder than the floor is not pulled down to it.
    const int medium = 20;
    assert(heightAt(medium) == 20);
    assert(flx10_protocol::tintPwv5Entry(waveform, medium, 4, 4, 4, 5));
    assert(heightAt(medium) == 20);

    assert(!flx10_protocol::tintPwv5Entry(waveform, -1, 7, 7, 7, 8));
    assert(!flx10_protocol::tintPwv5Entry(waveform, 300, 7, 7, 7, 8));
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    connectionRetriesRequireAReason();
    waveformRefreshDeliversTheFinalPublication();
    nativeHidReportLayout();
    basicEncoding();
    continuousAtDisplayRate();
    jogStateUsesProtocolCadence();
    waveformMarkersUseTheVisiblePwv5Path();
    longPositionDoesNotOverflow();
    tempoDoesNotMoveAbsoluteProgress();
    nativeCueAndPadReports();
    nativeCueProgress();
    nativeGridReports();
    latestDisplayStateWinsWithoutBacklog();
    waveformSweepKeepsItsOriginAndCoversEveryWindow();
    beatgridTintsWithoutInventingTransients();
    return 0;
}
