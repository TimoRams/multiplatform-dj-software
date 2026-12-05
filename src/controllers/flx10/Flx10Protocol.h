#pragma once

#include "waveform/WaveformAggregator.h"

#include <QByteArray>
#include <QChar>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <limits>
#include <span>
#include <vector>

namespace flx10_protocol {

constexpr uint16_t kVid = 0x2B73;
constexpr uint16_t kPid = 0x0041;
constexpr int kScreenInterface = 5;
constexpr int kHidPacketSize = 128;
constexpr double kPreviewDurationSeconds = 30.0;
constexpr double kJogWaveformEntriesPerSecond = 150.0;
constexpr int kMaxWaveformEntries = 0x7FF00;
// Each xx36 packet carries 19 PWV5 entries (38 payload bytes).
constexpr int kXx36EntriesPerWindow = 19;
// A 19-entry window every 10 ms fills a 5-minute track (2368 windows) in
// about 24 s. An earlier pass throttled this to one window per 95 ms after
// reading a "~200 entries/sec" figure in a prose protocol summary; at that
// rate the same track needs nearly four minutes, so the display only ever
// showed scattered half-filled segments around the playhead. The captures
// show Serato pushing its ~420-490 xx36 packets per deck in a burst at
// roughly 1 ms spacing, so 10 ms per window remains well inside what the
// endpoint sustains while still leaving room for xx27 state packets.
// Windows pushed per upload tick. At one window per 10 ms tick a five-minute
// track took over half a minute to reach the screen; four keeps the transfer
// under ten seconds while staying far below what the interrupt endpoint can
// carry, and the platter state has its own priority slot ahead of this queue.
// Keep enough endpoint headroom for the two 200 Hz xx27 streams. Two windows
// per tick still fills a five-minute waveform in about 17 seconds while idle,
// without pushing total traffic close to the one-report-per-USB-frame ceiling.
constexpr int kUploadWindowsPerTick = 2;
constexpr int kUploadTickIntervalMs = 10;
constexpr int kKeepAliveIntervalMs = 250;
// A 65535-entry xx2F grid fits in 2149 fragments. Reserve room for
// one complete maximum-length grid and the normal metadata traffic.
constexpr std::size_t kHidWriteQueueCapacity = 2408;
constexpr std::size_t kWaveformWindowBacklogLimit = 64;
// A screen report normally completes in one USB frame. The previous 250 ms x
// four-attempt policy let one stuck bulk packet freeze the priority platter
// stream for over a second. Eight frames plus one retry tolerate a transient
// miss while bounding a stall to a duration the jog LCD cannot visibly hold.
constexpr int kHidTransferTimeoutMs = 8;
constexpr int kHidTransientRetries = 1;
constexpr int kAlbumArtMaxBytes = 119 + 122 * 254;
constexpr double kJogRingWarningSeconds = 30.0;
constexpr qint64 kJogRingBlinkIntervalMs = 500;
constexpr int kJogRingOnValue = 0x7F;
// The working FLX10 path drives xx27 at 200 Hz. Keeping this independent from
// the 60 Hz UI/display clock is important: applying a 20 ms limiter to a 16.7 ms
// display callback discarded every second callback, so normal playback only
// reached the jog marker at about 30 Hz. Scratch progress signals happened
// between display ticks and masked that scheduling alias.
constexpr int kJogStateIntervalMs = 5;
// Even when the encoded state has not changed, resend it at least this often.
// The firmware needs a continuous stream; permanent dedup on an idle or paused
// deck stops the display updating entirely until something moves again.
constexpr int kXx27HeartbeatIntervalMs = 100;
// 20 Hz playhead keepalive window: the firmware drops the waveform after
// about a minute without it. Independent of the bulk fill above.
constexpr int kXx36TrickleIntervalMs = 50;
constexpr double kJogRevolutionSeconds = 1.8;
constexpr int kJogPhaseTicksPerSecond = 2000;
constexpr int kJogPhaseTicksPerRevolution = 3600;
constexpr int kMaximumDisplayMinutes = 255;

struct VendorUnlockCommand
{
    uint16_t value;
    uint16_t index;
};

struct JogPhaseBytes
{
    uint8_t low = 0;
    uint8_t high = 0;

    [[nodiscard]] constexpr uint16_t value() const noexcept
    {
        return static_cast<uint16_t>(low)
            | (static_cast<uint16_t>(high) << 8);
    }
};

// One control-tick-consistent source-timeline snapshot. Fast display fields
// are encoded from this value object instead of re-reading DjEngine between
// individual bytes while MIDI/transport state may be changing.
struct Xx30Cue
{
    double seconds = 0.0;
    uint8_t code = 0;
    bool present = false;
    bool operator==(const Xx30Cue&) const = default;
};

using Xx30Cues = std::array<Xx30Cue, 8>;

struct Xx39Record
{
    uint8_t style = 0;
    QString text;
    uint8_t flag = 0;
    bool operator==(const Xx39Record&) const = default;
};

using Xx39Overview = std::array<Xx39Record, 9>;
constexpr int kXx39Fragments = 3;

struct CueColors {
    uint8_t cue;
    uint8_t pad;
};

inline constexpr CueColors cueColorsForLed(int led) noexcept
{
    switch (led) {
    case 0x25: return {0x03, 0x25};
    case 0x1d: return {0x04, 0x1f};
    case 0x15: return {0x07, 0x15};
    case 0x11: return {0x0a, 0x0e};
    case 0x01: return {0x0d, 0x01};
    case 0x35: return {0x10, 0x35};
    case 0x3d: return {0x0f, 0x3a};
    default: return {0x01, 0x2a};
    }
}

struct JogCues {
    bool loaded = false;
    double duration = 0.0;
    Xx30Cues cues;
};

struct CueIndicator {
    uint8_t state = 0;
    uint8_t code = 0;
    int slot = -1;
    double cueSeconds = 0.0;
};

inline int cueProximityLevel(double deltaSeconds) noexcept
{
    const double distance = std::abs(deltaSeconds);
    if (!std::isfinite(distance) || distance >= 8.1)
        return 0;
    // The tiny tolerance compensates for subtraction of two source timestamps
    // at an exact half-revolution boundary.
    return std::clamp(5 - static_cast<int>(std::floor((distance + 0.9 + 1e-10) / 1.8)), 0, 5);
}

inline uint16_t cueRelativePhaseTicks(double deltaSeconds) noexcept
{
    if (!std::isfinite(deltaSeconds))
        return 0;
    // Retain sub-millisecond timing until quantizing the wire ticks.
    const double turns = std::fmod(deltaSeconds, kJogRevolutionSeconds);
    const int ticks = static_cast<int>(std::floor(turns * kJogPhaseTicksPerSecond + 1e-9));
    return static_cast<uint16_t>((ticks % kJogPhaseTicksPerRevolution
        + kJogPhaseTicksPerRevolution) % kJogPhaseTicksPerRevolution);
}

inline CueIndicator cueIndicator(const Xx30Cues& cues, double sourceSeconds, int previousSlot = -1) noexcept
{
    if (!std::isfinite(sourceSeconds) || sourceSeconds < 0.0)
        return {};
    constexpr double holdMargin = 0.04;
    CueIndicator result;
    double best = std::numeric_limits<double>::infinity();
    for (int slot = 0; slot < static_cast<int>(cues.size()); ++slot) {
        const auto& cue = cues[slot];
        if (!cue.present || !std::isfinite(cue.seconds) || cue.seconds < 0.0)
            continue;
        const double delta = sourceSeconds - cue.seconds;
        const double score = std::abs(delta) - (slot == previousSlot ? holdMargin : 0.0);
        if (score >= best)
            continue;
        best = score;
        result = {static_cast<uint8_t>(cueProximityLevel(delta)), cue.code, slot, cue.seconds};
    }
    return result;
}

struct DeckDisplaySnapshot
{
    double sourcePositionSec = 0.0;
    double trackDurationSec = 0.0;
    double bpm = 0.0;
    double tempoPercent = 0.0;
    bool playing = false;
    bool scratching = false;
    bool reverse = false;
    uint8_t keyByte = 0x80;
    CueIndicator hotCue;
    uint8_t displayFlags = 0x80;
    uint8_t byte15 = 0x01;
    std::array<uint8_t, 3> bytes32 {0xff, 0xff, 0xff};
    int phaseOverride = -1;
};

struct Xx27TimelineEncoding
{
    qint64 elapsedMilliseconds = 0;
    qint64 durationMilliseconds = 1000;

    [[nodiscard]] double progress() const noexcept
    {
        return durationMilliseconds > 0
            ? std::clamp(static_cast<double>(elapsedMilliseconds)
                             / static_cast<double>(durationMilliseconds),
                         0.0,
                         1.0)
            : 0.0;
    }
};

inline JogPhaseBytes jogPhaseBytes(double fileElapsedSeconds) noexcept
{
    if (!std::isfinite(fileElapsedSeconds) || fileElapsedSeconds <= 0.0)
        return {};

    double revolutionSeconds = std::fmod(fileElapsedSeconds, kJogRevolutionSeconds);
    if (revolutionSeconds < 0.0)
        revolutionSeconds += kJogRevolutionSeconds;
    const int ticks = std::clamp(
        static_cast<int>(std::floor(revolutionSeconds * kJogPhaseTicksPerSecond)),
        0,
        kJogPhaseTicksPerRevolution - 1);
    return {
        static_cast<uint8_t>(ticks & 0xFF),
        static_cast<uint8_t>((ticks >> 8) & 0xFF)
    };
}

inline Xx27TimelineEncoding xx27TimelineEncoding(double sourcePositionSeconds,
                                                 double sourceDurationSeconds) noexcept
{
    const double duration = std::isfinite(sourceDurationSeconds)
        ? std::max(1.0, sourceDurationSeconds) : 1.0;
    const double position = std::clamp(
        std::isfinite(sourcePositionSeconds) ? sourcePositionSeconds : 0.0,
        0.0,
        duration);
    constexpr qint64 maximumDisplayMs = kMaximumDisplayMinutes * 60000LL + 59999LL;
    return {
        std::min(static_cast<qint64>(std::floor(position * 1000.0)), maximumDisplayMs),
        std::min(static_cast<qint64>(std::floor(duration * 1000.0)), maximumDisplayMs)
    };
}

// Resolve one indexed xx36 window inside a sweep whose origin was captured
// once at start. Re-evaluating the origin from a moving playhead between
// packets skips windows and leaves a blank region on the jog display.
inline int waveformSweepWindow(int startWindow, int windowsSent,
                               int totalWindows) noexcept
{
    if (totalWindows <= 0)
        return 0;
    const int normalizedStart = ((startWindow % totalWindows) + totalWindows)
        % totalWindows;
    const int normalizedOffset = std::max(0, windowsSent) % totalWindows;
    return (normalizedStart + normalizedOffset) % totalWindows;
}

constexpr VendorUnlockCommand kVendorUnlockCommands[] = {
    {0x0100, 0xC028},
    {0x0000, 0xC029},
    {0x0200, 0xC013},
    {0x0000, 0xC02B},
    {0x0100, 0xC026},
    {0x0000, 0xC01D},
    {0x0100, 0xC027},
};

constexpr const char* kSessionStart = "F0 00 20 7F 01 02 01 01 22 0F 0C 06 08 04 0A 02 02 05 00 00 0E 0A 0E 03 04 F7";
constexpr const char* kEnterHid = "F0 00 40 05 00 00 04 01 00 03 01 F7";
constexpr const char* kKeepAlive = "F0 00 40 05 00 00 04 01 00 50 31 F7";
constexpr const char* kDeckInit[] = {
    "",
    "F0 00 40 05 00 00 04 01 00 11 00 00 02 0E 0E 05 F7",
    "F0 00 40 05 00 00 04 01 00 12 00 00 02 0E 0E 05 F7",
    "F0 00 40 05 00 00 04 01 00 13 00 00 02 0E 0E 05 F7",
    "F0 00 40 05 00 00 04 01 00 14 00 00 02 0E 0E 05 F7",
};
constexpr const char* kGlobalB = "F0 00 40 05 00 00 04 01 00 0B 31 00 00 00 00 00 F7";
constexpr const char* kGlobalC = "F0 00 40 05 00 00 04 01 00 0C 00 00 02 0E 0E 05 00 01 F7";

inline uint8_t deckByte(int deck)
{
    return static_cast<uint8_t>(std::clamp(deck, 1, 4) * 0x10);
}

inline uint8_t displayDeckState(uint8_t db)
{
    switch (db) {
    case 0x10: return 0x02;
    case 0x20: return 0x01;
    case 0x30: return 0x04;
    case 0x40: return 0x03;
    default: return 0x02;
    }
}

inline QByteArray packet()
{
    return QByteArray(kHidPacketSize, char(0));
}

inline uint8_t camelotKeyByte(int number, QChar side)
{
    static constexpr std::array<uint8_t, 13> kCamelotA = {
        0x80, 0x98, 0x8E, 0x84, 0x92, 0x88, 0x96,
        0x8C, 0x82, 0x90, 0x86, 0x94, 0x8A
    };
    static constexpr std::array<uint8_t, 13> kCamelotB = {
        0x99, 0x97, 0x8D, 0x83, 0x91, 0x87, 0x95,
        0x8B, 0x81, 0x8F, 0x85, 0x93, 0x89
    };

    if (number < 1 || number > 12)
        return 0x80;

    return side.toUpper() == QLatin1Char('B') ? kCamelotB[number] : kCamelotA[number];
}

inline uint8_t musicalKeyByte(QString key)
{
    const QString original = key.trimmed();
    if (original.isEmpty())
        return 0x80;

    static const QRegularExpression camelotRe(
        QStringLiteral("\\b(1[0-2]|[1-9])\\s*([AB])\\b"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch camelotMatch = camelotRe.match(original);
    if (camelotMatch.hasMatch())
        return camelotKeyByte(camelotMatch.captured(1).toInt(), camelotMatch.captured(2).at(0));

    static const QRegularExpression noteRe(
        QStringLiteral("^\\s*([A-GH])\\s*([#♯b♭]?)(.*)$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch noteMatch = noteRe.match(original);
    if (!noteMatch.hasMatch())
        return 0x80;

    QString note = noteMatch.captured(1).toUpper();
    QString accidental = noteMatch.captured(2);
    const QString rest = noteMatch.captured(3).trimmed().toLower();
    accidental.replace(QStringLiteral("♯"), QStringLiteral("#"));
    accidental.replace(QStringLiteral("♭"), QStringLiteral("b"));
    accidental = accidental.toLower();

    int semitone = -1;
    if (note == QLatin1String("C")) semitone = 0;
    else if (note == QLatin1String("D")) semitone = 2;
    else if (note == QLatin1String("E")) semitone = 4;
    else if (note == QLatin1String("F")) semitone = 5;
    else if (note == QLatin1String("G")) semitone = 7;
    else if (note == QLatin1String("A")) semitone = 9;
    else if (note == QLatin1String("B") || note == QLatin1String("H")) semitone = 11;

    if (semitone < 0)
        return 0x80;
    if (accidental == QLatin1String("#"))
        semitone = (semitone + 1) % 12;
    else if (accidental == QLatin1String("b"))
        semitone = (semitone + 11) % 12;

    const bool minor = rest.startsWith(QLatin1Char('m')) && !rest.startsWith(QLatin1String("maj"));
    static constexpr std::array<int, 12> kMajorCamelot = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
    static constexpr std::array<int, 12> kMinorCamelot = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};
    return minor ? camelotKeyByte(kMinorCamelot[semitone], QLatin1Char('A'))
                 : camelotKeyByte(kMajorCamelot[semitone], QLatin1Char('B'));
}

inline QByteArray bytesFromHexString(QString hex)
{
    hex.remove(QLatin1Char(' '));
    hex.remove(QLatin1Char('\n'));
    hex.remove(QLatin1Char('\r'));
    hex.remove(QLatin1Char('\t'));
    return QByteArray::fromHex(hex.toLatin1());
}

inline void put8(QByteArray& p, int index, int value)
{
    if (index < 0 || index >= p.size())
        return;
    p[index] = static_cast<char>(value & 0xFF);
}

inline void putTimelineTime(QByteArray& report, int offset, double seconds)
{
    constexpr auto maxMs = (kMaximumDisplayMinutes + 1) * 60000LL - 1;
    const auto ms = std::llround(std::clamp(std::isfinite(seconds) ? seconds : 0.0,
                                            0.0, maxMs / 1000.0) * 1000.0);
    put8(report, offset, ms / 60000);
    put8(report, offset + 1, (ms / 1000) % 60);
    put8(report, offset + 2, ms % 1000);
    put8(report, offset + 3, (ms % 1000) >> 8);
}

struct Xx2fBeat {
    uint8_t code;
    uint32_t milliseconds;
};

inline std::vector<QByteArray> encodeXx2fPackets(int deck, std::span<const Xx2fBeat> beats)
{
    constexpr int payloadBytes = kHidPacketSize - 6;
    if (beats.size() > 0xffff || !std::ranges::all_of(beats, [](const auto& beat) {
            return beat.milliseconds <= 0xffffff;
        }))
        return {};
    const int count = static_cast<int>(beats.size());
    const int fragmentCount = (2 + 4 * count + payloadBytes - 1) / payloadBytes;
    QByteArray payload(fragmentCount * payloadBytes, '\0');
    put8(payload, 0, count);
    put8(payload, 1, count >> 8);
    for (int i = 0; i < count; ++i) {
        const int offset = 2 + i * 4;
        put8(payload, offset, beats[i].code);
        for (int byte = 0; byte < 3; ++byte)
            put8(payload, offset + 1 + byte, beats[i].milliseconds >> (8 * byte));
    }

    std::vector<QByteArray> packets;
    packets.reserve(fragmentCount);
    for (int i = 0; i < fragmentCount; ++i) {
        auto report = packet();
        put8(report, 0, deckByte(deck));
        put8(report, 1, 0x2f);
        put8(report, 2, i + 1);
        put8(report, 3, (i + 1) >> 8);
        put8(report, 4, fragmentCount);
        put8(report, 5, fragmentCount >> 8);
        std::copy_n(payload.constData() + i * payloadBytes, payloadBytes, report.data() + 6);
        packets.push_back(std::move(report));
    }
    return packets;
}

inline QByteArray encodeXx30Packet(int deck, bool loaded, double duration, const Xx30Cues& cues)
{
    auto report = packet();
    put8(report, 0, deckByte(deck));
    put8(report, 1, 0x30);
    put8(report, 2, 1);
    put8(report, 4, 1);
    if (loaded)
        putTimelineTime(report, 6, duration);
    for (int slot = 0; slot < static_cast<int>(cues.size()); ++slot) {
        const auto& cue = cues[slot];
        const int offset = 10 + slot * 6;
        if (!loaded || !cue.present) {
            put8(report, offset, loaded ? 0 : 0xff);
            continue;
        }
        put8(report, offset, 1);
        put8(report, offset + 1, cue.code);
        putTimelineTime(report, offset + 2, cue.seconds);
    }
    return report;
}

inline Xx30Cues decodeXx30Cues(const QByteArray& report)
{
    Xx30Cues cues {};
    if (report.size() != kHidPacketSize || report[1] != char(0x30))
        return cues;
    const auto byte = [&](int offset) { return static_cast<unsigned char>(report[offset]); };
    for (int i = 0; i < static_cast<int>(cues.size()); ++i) {
        const int offset = 10 + i * 6;
        if (byte(offset) != 1)
            continue;
        const int ms = byte(offset + 2) * 60000 + byte(offset + 3) * 1000
            + (byte(offset + 4) | (byte(offset + 5) << 8));
        cues[i] = {ms / 1000.0, byte(offset + 1), true};
    }
    return cues;
}

inline std::array<QByteArray, kXx39Fragments> encodeXx39Packets(int deck, const Xx39Overview& records)
{
    constexpr int payloadBytes = kHidPacketSize - 6;
    QByteArray payload(payloadBytes * kXx39Fragments, '\0');
    for (int index = 0; index < static_cast<int>(records.size()); ++index) {
        const auto& record = records[index];
        const int offset = index * 32;
        put8(payload, offset, record.style);
        // Keep the 30-byte field terminated by its separate flag byte.
        const QByteArray text = record.text.toLatin1().left(30);
        for (int i = 0; i < text.size(); ++i)
            put8(payload, offset + 1 + i, static_cast<unsigned char>(text[i]));
        put8(payload, offset + 31, record.flag);
    }
    std::array<QByteArray, kXx39Fragments> reports;
    for (int fragment = 0; fragment < kXx39Fragments; ++fragment) {
        auto& report = reports[fragment];
        report = packet();
        put8(report, 0, deckByte(deck));
        put8(report, 1, 0x39);
        put8(report, 2, fragment + 1);
        put8(report, 4, kXx39Fragments);
        std::copy_n(payload.constData() + fragment * payloadBytes, payloadBytes, report.data() + 6);
    }
    return reports;
}

inline QByteArray encodeXx27Packet(int deck, const DeckDisplaySnapshot& snapshot)
{
    const uint8_t db = deckByte(deck);
    QByteArray p = packet();
    put8(p, 0, db);
    put8(p, 1, 0x27);
    put8(p, 2, 0xB4);
    put8(p, 3, snapshot.displayFlags);
    put8(p, 4, 0x01);

    const Xx27TimelineEncoding timeline = xx27TimelineEncoding(
        snapshot.sourcePositionSec, snapshot.trackDurationSec);
    const qint64 elapsedSeconds = timeline.elapsedMilliseconds / 1000;
    const int elapsedSubMs = static_cast<int>(timeline.elapsedMilliseconds % 1000);
    put8(p, 5, (elapsedSeconds / 60) & 0xFF);
    put8(p, 6, (elapsedSeconds % 60) & 0xFF);
    put8(p, 7, elapsedSubMs & 0xFF);
    put8(p, 8, (elapsedSubMs >> 8) & 0x03);

    // Track progress is always sourcePosition / sourceDuration. Tempo affects
    // how quickly sourcePosition evolves, never the absolute timeline scale.
    put8(p, 9, timeline.durationMilliseconds / 60000);
    const int remainingDurationMs = static_cast<int>(
        timeline.durationMilliseconds % 60000);
    put8(p, 10, remainingDurationMs / 1000);
    put8(p, 11, remainingDurationMs % 1000);
    put8(p, 12, (remainingDurationMs % 1000) >> 8);

    const double bpm = std::isfinite(snapshot.bpm)
        ? std::clamp(snapshot.bpm, 0.0, 255.9) : 0.0;
    const int bpmInteger = static_cast<int>(bpm);
    put8(p, 13, bpmInteger);
    put8(p, 14,
         (static_cast<int>(std::round((bpm - bpmInteger) * 10.0)) & 0x0F) << 4);
    put8(p, 15, snapshot.byte15);

    const double tempoPercent = std::isfinite(snapshot.tempoPercent)
        ? std::clamp(snapshot.tempoPercent, -100.0, 100.0) : 0.0;
    const int tempoEncoded = std::clamp(
        static_cast<int>(std::llround(tempoPercent * 100.0)), -32768, 32767);
    const auto tempoWire = static_cast<uint16_t>(tempoEncoded & 0xFFFF);
    put8(p, 16, tempoWire & 0xFF);
    put8(p, 17, (tempoWire >> 8) & 0xFF);
    put8(p, 18, snapshot.hotCue.state);
    put8(p, 19, snapshot.hotCue.code);
    put8(p, 20, 0x0E);

    const auto fallbackPhase = jogPhaseBytes(snapshot.sourcePositionSec);
    const int phase = snapshot.phaseOverride >= 0 ? snapshot.phaseOverride
        : snapshot.hotCue.slot >= 0 ? cueRelativePhaseTicks(snapshot.sourcePositionSec - snapshot.hotCue.cueSeconds)
        : fallbackPhase.low | (fallbackPhase.high << 8);
    put8(p, 21, phase);
    put8(p, 22, phase >> 8);
    put8(p, 25, 0x80);
    put8(p, 29, snapshot.keyByte);
    put8(p, 30, 0x0D);
    put8(p, 31, displayDeckState(db));
    for (int i = 0; i < 3; ++i)
        put8(p, 32 + i, snapshot.bytes32[i]);
    return p;
}

struct PendingDisplayPacket
{
    QByteArray bytes;
    std::uint64_t sequence = 0;
};

inline double compensatedDisplayPosition(double position, double duration,
                                         double latency, bool playing,
                                         bool scratching, bool reverse) noexcept
{
    if (!std::isfinite(position))
        return 0.0;
    if (playing && !scratching && position > 0.0 && position < duration)
        position += reverse ? latency : -latency;
    return std::clamp(position, 0.0, duration);
}

// A tempo refresh only supersedes standalone waveform windows, not the
// ordered track initialization that releases the live-position fence.
template<typename Report>
void discardQueuedWaveformWindows(std::deque<Report>& queue, int deck)
{
    const auto target = static_cast<char>(deckByte(deck));
    std::erase_if(queue, [target](const auto& report) {
        return report.batch == 0 && report.bytes[0] == target && report.bytes[1] == char(0x36);
    });
}

// Live state for a deck must follow its ordered load or clear transaction.
class HidDeckLoadFence
{
public:
    void begin(std::uint64_t epoch) noexcept { m_epoch = epoch; m_ready = false; }
    void delivered(std::uint64_t epoch) noexcept { if (epoch == m_epoch) m_ready = true; }
    [[nodiscard]] bool allows(std::uint64_t epoch) const noexcept { return m_ready && epoch == m_epoch; }

private:
    std::uint64_t m_epoch = 0;
    bool m_ready = false;
};

// Give ordered uploads a turn even when fresh live state is always pending.
class HidPacketFairness
{
public:
    bool takeDisplay(bool displayPending, bool uploadPending) noexcept
    {
        if (displayPending && (!uploadPending || m_displayBurst < 2)) {
            m_displayBurst = std::min(2, m_displayBurst + 1);
            return true;
        }
        m_displayBurst = 0;
        return false;
    }

private:
    int m_displayBurst = 0;
};

// Fixed-size latest-state slots. Callers provide synchronization; keeping this
// policy separate makes the actual coalescing/backlog contract testable without
// USB hardware.
class LatestDisplayPacketSlots
{
public:
    [[nodiscard]] bool publish(const QByteArray& bytes, std::uint64_t sequence)
    {
        const int deck = packetDeck(bytes);
        if (deck < 1 || deck > 4)
            return false;
        const bool replaced = m_pending[static_cast<std::size_t>(deck)].has_value();
        m_pending[static_cast<std::size_t>(deck)] = PendingDisplayPacket {bytes, sequence};
        return replaced;
    }

    [[nodiscard]] std::optional<PendingDisplayPacket> takeNext()
    {
        for (int offset = 0; offset < 4; ++offset) {
            const int deck = 1 + ((m_nextDeck - 1 + offset) % 4);
            auto& slot = m_pending[static_cast<std::size_t>(deck)];
            if (!slot)
                continue;
            auto result = std::move(slot);
            slot.reset();
            m_nextDeck = 1 + (deck % 4);
            return result;
        }
        return std::nullopt;
    }

    void clear()
    {
        for (auto& slot : m_pending)
            slot.reset();
        m_nextDeck = 1;
    }

    void clearDeck(int deck)
    {
        if (deck >= 1 && deck <= 4)
            m_pending[static_cast<std::size_t>(deck)].reset();
    }

    [[nodiscard]] bool empty() const noexcept
    {
        return std::none_of(m_pending.begin(), m_pending.end(),
                            [](const auto& slot) { return slot.has_value(); });
    }

    [[nodiscard]] std::size_t size() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(
            m_pending.begin(), m_pending.end(),
            [](const auto& slot) { return slot.has_value(); }));
    }

private:
    [[nodiscard]] static int packetDeck(const QByteArray& bytes) noexcept
    {
        if (bytes.size() != kHidPacketSize || bytes.at(1) != char(0x27))
            return 0;
        const int value = static_cast<unsigned char>(bytes.at(0));
        return value % 0x10 == 0 ? value / 0x10 : 0;
    }

    std::array<std::optional<PendingDisplayPacket>, 5> m_pending;
    int m_nextDeck = 1;
};

inline QByteArray encodePwv5Entry(int height, int red, int green, int blue)
{
    height = std::clamp(height, 0, 31);
    red = std::clamp(red, 0, 7);
    green = std::clamp(green, 0, 7);
    blue = std::clamp(blue, 0, 7);
    const int value = (red << 13) | (green << 10) | (blue << 7) | (height << 2);
    QByteArray out;
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    return out;
}

// Draw markers into the HID waveform payload. Keep jog-screen contents on
// this path: legacy MIDI jog-display fields can interfere with HID rendering.
// Native HID cue/beat overlay commands are not yet decoded for this mode.
inline int waveformEntryForTimeline(double positionSeconds,
                                    double durationSeconds,
                                    int entryCount) noexcept
{
    if (entryCount <= 0 || !std::isfinite(positionSeconds)
        || !std::isfinite(durationSeconds) || durationSeconds <= 0.0
        || positionSeconds < 0.0 || positionSeconds > durationSeconds) {
        return -1;
    }

    if (entryCount == 1)
        return 0;
    const double progress = std::clamp(positionSeconds / durationSeconds, 0.0, 1.0);
    return std::clamp(static_cast<int>(std::llround(progress * (entryCount - 1))),
                      0, entryCount - 1);
}

inline bool overlayPwv5Marker(QByteArray& waveform, double positionSeconds,
                              double durationSeconds,
                              int radiusEntries, int height,
                              int red, int green, int blue) noexcept
{
    const int entryCount = waveform.size() / 2;
    const int marker = waveformEntryForTimeline(
        positionSeconds, durationSeconds, entryCount);
    if (marker < 0) {
        return false;
    }

    const QByteArray encoded = encodePwv5Entry(height, red, green, blue);
    const int radius = std::max(0, radiusEntries);
    const int first = std::max(0, marker - radius);
    const int last = std::min(entryCount - 1, marker + radius);
    for (int entry = first; entry <= last; ++entry) {
        waveform[entry * 2] = encoded[0];
        waveform[entry * 2 + 1] = encoded[1];
    }
    return true;
}

// Recolour an entry without touching its height. A beat line drawn with
// overlayPwv5Marker() would replace the audio column with a flat bar, which
// invents a transient where the track has none and makes the grid read as part
// of the waveform. Keeping the measured height and changing only the colour
// puts the grid behind the audio instead of on top of it. minimumHeight lifts
// a beat that falls in near-silence just far enough to stay legible; it never
// lowers a loud column.
inline bool tintPwv5Entry(QByteArray& waveform, int entry,
                          int red, int green, int blue,
                          int minimumHeight) noexcept
{
    const int entryCount = waveform.size() / 2;
    if (entry < 0 || entry >= entryCount)
        return false;

    const int value = (static_cast<unsigned char>(waveform[entry * 2]))
        | (static_cast<unsigned char>(waveform[entry * 2 + 1]) << 8);
    const int height = std::max((value >> 2) & 0x1F,
                                std::clamp(minimumHeight, 0, 31));
    const QByteArray encoded = encodePwv5Entry(height, red, green, blue);
    waveform[entry * 2] = encoded[0];
    waveform[entry * 2 + 1] = encoded[1];
    return true;
}

// Adapter only: quantises one shared WaveformColumn into a PWV5 entry. It
// performs no aggregation, no LOD selection and no colour analysis of its own
// — every one of those decisions was already made by
// waveform::aggregateWaveformColumn(), which the desktop renderer uses too.
inline QByteArray encodePwv5Column(const waveform::WaveformColumn& column)
{
    if (!column.hasData)
        return encodePwv5Entry(1, 0, 0, 0);
    // Square root keeps quiet passages legible on the small 5-bit height axis.
    const int height = std::clamp(static_cast<int>(std::lround(
        std::sqrt(column.amplitude()) * 31.0f)), 1, 31);
    const auto to3Bit = [](std::uint8_t value) {
        return std::clamp((static_cast<int>(value) + 15) / 32, 0, 7);
    };
    return encodePwv5Entry(height, to3Bit(column.red), to3Bit(column.green),
                           to3Bit(column.blue));
}

} // namespace flx10_protocol
