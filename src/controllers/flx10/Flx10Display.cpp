#include "DDJFLX10Controller.h"

#include "deck/DjEngine.h"
#include "controllers/midi/MidiControllerManager.h"
#include "domain/TrackData.h"

#include <QDateTime>
#include <QDebug>
#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <utility>

#include "Flx10Protocol.h"
#include "Flx10DisplayPosition.h"
#include <juce_core/juce_core.h>

using namespace flx10_protocol;

namespace {

QByteArray encodeCoverJpeg(const QImage& source, int side, int quality)
{
    if (source.isNull())
        return {};

    QImage canvas(side, side, QImage::Format_RGB888);
    canvas.fill(Qt::black);
    const QImage scaled = source.convertToFormat(QImage::Format_RGB888)
                              .scaled(side, side, Qt::KeepAspectRatio,
                                      Qt::SmoothTransformation);
    QPainter painter(&canvas);
    painter.drawImage((side - scaled.width()) / 2,
                      (side - scaled.height()) / 2,
                      scaled);

    QByteArray encoded;
    QBuffer buffer(&encoded);
    if (!buffer.open(QIODevice::WriteOnly)
        || !canvas.save(&buffer, "JPEG", quality)) {
        return {};
    }
    return encoded;
}

double validTrackDuration(const DjEngine* engine)
{
    if (!engine || !std::isfinite(engine->getDuration()) || engine->getDuration() <= 0.0f)
        return kPreviewDurationSeconds;

    return std::max(1.0, static_cast<double>(engine->getDuration()));
}

double validTrackPosition(const DjEngine* engine, double duration)
{
    if (!engine)
        return 0.0;

    // Match the PerformancePads platter / Waveform: atomic during scratch & release glide,
    // interpolated visual position while playing, frozen atomic when paused.
    const double pos = engine->isScratchVisualActive()
        ? engine->getPlayheadPositionAtomic()
        : (engine->isPlaying() ? engine->getVisualPosition()
                               : engine->getPlayheadPositionAtomic());
    if (!std::isfinite(pos))
        return 0.0;
    return std::clamp(pos, 0.0, duration);
}

} // namespace

void DDJFLX10Controller::resetDisplayPacketState(int deck)
{
    if (deck < 0 || deck >= static_cast<int>(m_deckStateCells.size()))
        return;
    // The dedup state now lives on the display thread, so this can only ask it
    // to stop suppressing. The flag is consumed by the next tick there.
    m_deckStateCells[static_cast<std::size_t>(deck)].forceResend.store(
        true, std::memory_order_release);
}
void DDJFLX10Controller::pushDeckJogDisplay(int deck)
{
    if (deck < 1 || deck > 2)
        return;
    if (m_shuttingDown.load(std::memory_order_acquire) || !m_connected)
        return;

    // Owner thread side: publish the state and drive the jog ring. The xx27
    // packet itself is produced by the display thread, which is why a stall
    // here no longer stops the stream.
    publishDeckState(deck);
    const DeckStateFeed feed = readDeckState(deck);
    updateJogRingWarning(deck,
                         deckDisplayPosition(deck),
                         feed.trackDurationSec,
                         feed.playing);
}

void DDJFLX10Controller::decorateWaveformMarkers(
    int deck, QByteArray& waveform) const
{
    if (deck < 1 || deck > 2 || waveform.isEmpty())
        return;

    const DjEngine* engine = deckEngine(deck);
    const double duration = deckDisplayDuration(deck);
    if (!engine)
        return;

    // Keep the PWV5 grid tint while native xx2F rendering is being validated.
    // Tint before cues and loops, which take visual precedence.
    if (const TrackData* trackData = engine->getTrackData()) {
        const auto beats = trackData->getBeatGridSnapshot();
        const int entryCount = waveform.size() / 2;
        if (beats && !beats->empty() && entryCount > 0 && duration > 0.0) {
            // One entry is ~6.7 ms at the 150 entries/s the jog screen uses, so
            // a beat is a single column and a downbeat is three — wide enough
            // to pick the "1" out of the bar at a glance while scratching.
            for (const auto& beat : *beats) {
                if (!beat.isBeat)
                    continue;
                const int centre = waveformEntryForTimeline(
                    beat.positionSec, duration, entryCount);
                if (centre < 0)
                    continue;
                const int radius = beat.isDownbeat ? 1 : 0;
                const int level = beat.isDownbeat ? 7 : 4;
                const int floorHeight = beat.isDownbeat ? 8 : 5;
                for (int entry = centre - radius; entry <= centre + radius; ++entry)
                    tintPwv5Entry(waveform, entry, level, level, level, floorHeight);
            }
        }
    }

    // The Serato HID mode does not expose a separate loop overlay command.
    // Put loop boundaries into the proven PWV5 render path: saved loops are
    // cyan, while an active loop gets distinct green IN and amber OUT lines.
    const QVariantList savedLoops = engine->savedLoops();
    for (const QVariant& value : savedLoops) {
        const QVariantMap loop = value.toMap();
        if (!loop.value(QStringLiteral("set")).toBool())
            continue;
        overlayPwv5Marker(waveform, loop.value(QStringLiteral("inSec")).toDouble(),
                          duration, 2, 31, 0, 7, 7);
        overlayPwv5Marker(waveform, loop.value(QStringLiteral("outSec")).toDouble(),
                          duration, 2, 31, 0, 7, 7);
    }
    if (engine->loopActive()) {
        overlayPwv5Marker(waveform, engine->loopInPosition(), duration,
                          3, 31, 0, 7, 1);
        overlayPwv5Marker(waveform, engine->loopOutPosition(), duration,
                          3, 31, 7, 4, 0);
    }

    const QVariantList hotCues = engine->hotCues();
    for (const QVariant& value : hotCues) {
        const QVariantMap cue = value.toMap();
        if (!cue.value(QStringLiteral("set")).toBool())
            continue;
        const double positionSec = cue.value(QStringLiteral("positionSec")).toDouble();
        QColor color(cue.value(QStringLiteral("color")).toString());
        if (!color.isValid())
            color = QColor(224, 64, 64);
        const auto to3Bit = [](int channel) {
            return std::clamp((channel + 15) / 32, 0, 7);
        };
        overlayPwv5Marker(waveform, positionSec, duration, 3, 31,
                          to3Bit(color.red()), to3Bit(color.green()),
                          to3Bit(color.blue()));
    }
}

void DDJFLX10Controller::refreshWaveformMarkersAndUpload(int deck)
{
    if (deck < 1 || deck > 2 || m_baseWaveforms[deck].isEmpty())
        return;

    m_waveforms[deck] = m_baseWaveforms[deck];
    decorateWaveformMarkers(deck, m_waveforms[deck]);
    if (!m_connected || m_shuttingDown.load(std::memory_order_acquire))
        return;

    // Never rewind the indexed transfer halfway through. The next sweep reads
    // the decorated bytes and replaces both newly added and deleted markers.
    if (m_uploadActive[deck]) {
        m_uploadResweepPending[deck] = true;
    } else {
        beginWaveformSweep(deck);
        if (!m_uploadTimer.isActive())
            m_uploadTimer.start(kUploadTickIntervalMs);
    }
}
bool DDJFLX10Controller::uploadDeck(int deck, bool startWindowSweep)
{
    const auto* engine = deckEngine(deck);
    if (!engine || !engine->hasTrack() || m_deckClearPending[deck])
        return false;

    // The init sequence is what takes the screen out of its "not loaded" state,
    // so it always goes out as soon as a track exists. Only the window sweep is
    // allowed to wait for the analysis to produce something worth sending.
    if (!m_deckInitialised[deck]) {
        // Reserve room for the entire init plus the maximum cover. Otherwise
        // accepting only part of a segmented upload leaves firmware waiting.
#if defined(BROCKDJ_FLX10_HAS_HID)
        {
            std::lock_guard lock(m_hidWriteMutex);
            const auto reserve = static_cast<std::size_t>(256 + kXx39Fragments + 4);
            if (m_hidWriteQueue.size() + reserve > kHidWriteQueueCapacity)
                return false;
        }
#endif
        if (!sendXx30(deck) || !sendXx39(deck)
            || !uploadCoverArt(deck) || !sendXx35(deck))
            return false;
        m_deckInitialised[deck] = true;
        qInfo() << "[DDJ-FLX10] Deck" << deck << "track display initialization queued";
    }

    if (!startWindowSweep || m_waveforms[deck].isEmpty())
        return true;

    beginWaveformSweep(deck);
    if (!m_uploadTimer.isActive())
        m_uploadTimer.start(kUploadTickIntervalMs);
    return true;
}

void DDJFLX10Controller::beginWaveformSweep(int deck)
{
    if (deck < 1 || deck > 2 || m_waveforms[deck].isEmpty())
        return;

    const int entries = m_waveforms[deck].size() / 2;
    const int totalWindows = (entries + kXx36EntriesPerWindow - 1)
        / kXx36EntriesPerWindow;
    m_uploadWindowsSent[deck] = 0;
    m_uploadStartWindows[deck] = totalWindows > 0
        ? (currentWaveformEntry(deck) / kXx36EntriesPerWindow) % totalWindows
        : 0;
    m_uploadActive[deck] = totalWindows > 0;
}
void DDJFLX10Controller::setMidiManager(MidiControllerManager* midi)
{
    m_midiManager = midi;
}

bool DDJFLX10Controller::sendXx30(int deck)
{
    const auto cues = m_midiManager ? m_midiManager->flx10JogCues(deck) : JogCues{};
    const auto report = encodeXx30Packet(deck, cues.loaded, cues.duration, cues.cues);
    if (m_lastCueReports[deck] == report)
        return true;
    if (!writePacket(report))
        return false;
    m_lastCueReports[deck] = report;
    return true;
}

bool DDJFLX10Controller::sendXx39(int deck)
{
    Xx39Overview overview;
    if (m_midiManager) {
        overview = m_midiManager->flx10PadOverview(deck);
    } else {
        overview[0].text = QStringLiteral("HOT CUE");
        std::fill(overview.begin() + 1, overview.end(), Xx39Record{0x3f, {}, 2});
    }
    if (m_padOverviews[deck] == overview)
        return true;
    const auto reports = encodeXx39Packets(deck, overview);
    if (!writePackets(reports))
        return false;
    m_padOverviews[deck] = overview;
    return true;
}

void DDJFLX10Controller::refreshJogMetadata()
{
    const auto now = m_hidTrafficClock.elapsed();
    if (now < m_nextJogMetadataMs)
        return;
    m_nextJogMetadataMs = now + 50;
    for (int deck = 1; deck <= 4; ++deck) {
        sendXx30(deck);
        sendXx39(deck);
        sendXx2f(deck);
    }
}

QVariantMap DDJFLX10Controller::jogDiagnostics(int deck) const
{
    if (deck < 1 || deck > 4)
        return {};
    const auto* engine = deckEngine(deck);
    const auto format = [](const QByteArray& packet) {
        return QString::fromLatin1(packet.toHex(' ')).toUpper();
    };
    PadReports lastReports;
    QByteArray live, cueReport;
    qint64 sentMs = 0;
#if defined(BROCKDJ_FLX10_HAS_HID)
    {
        std::lock_guard lock(m_hidWriteMutex);
        lastReports = m_lastPadReports[deck];
        live = m_deliveredLiveReports[deck];
        cueReport = m_deliveredCueReports[deck];
        sentMs = m_liveReportSentMs[deck];
    }
#endif
    const auto byte = [&](int offset) { return static_cast<unsigned char>((live.size() > offset ? live[offset] : char(0))); };
    const double source = byte(5) * 60.0 + byte(6) + (byte(7) | (byte(8) << 8)) / 1000.0;
    const auto nativeCues = decodeXx30Cues(cueReport);
    const auto indicator = cueIndicator(nativeCues, source);
    const int phase = byte(21) | (byte(22) << 8);
    const double distance = indicator.slot >= 0 ? source - indicator.cueSeconds : 0.0;
    QStringList reports;
    for (const auto& report : lastReports)
        if (!report.isEmpty())
            reports.append(format(report));
    QVariantList pads;
    if (m_midiManager) {
        for (const auto& pad : m_midiManager->flx10PadOverview(deck))
            pads.append(QVariantMap{{"text", pad.text}, {"style", pad.style}, {"flag", pad.flag}});
    }
    QVariantList cues;
    for (int i = 0; i < 8; ++i) {
        const auto& cue = nativeCues[i];
        cues.append(QVariantMap{{"slot", i + 1}, {"present", cue.present}, {"seconds", cue.seconds}, {"code", cue.code}});
    }
    return {
        {"connected", m_connected}, {"pads", pads}, {"xx39", reports},
        {"cues", cues}, {"xx30", format(cueReport)}, {"xx27", format(live)},
        {"cueSlot", indicator.slot + 1}, {"cueState", byte(18)}, {"cueCode", byte(19)},
        {"displayFlags", byte(3)}, {"byte15", byte(15)}, {"bytes32", format(live.mid(32, 3))},
        {"sourceSeconds", source}, {"phaseTicks", phase}, {"angle", phase / 10.0},
        {"tempoRangePercent", engine ? QVariant(engine->tempoRangePercent()) : QVariant{}},
        {"tempoPercent", engine ? QVariant(engine->getTempoPercent()) : QVariant{}},
        {"sentTempoPercent", live.isEmpty() ? QVariant{}
            : QVariant(static_cast<int16_t>(byte(16) | (byte(17) << 8)) / 100.0)},
        {"lastSent", sentMs > 0 ? QDateTime::fromMSecsSinceEpoch(sentMs).toString(Qt::ISODateWithMs) : QString{}},
        {"gridEntriesQueued", m_queuedGridEntries[deck]},
        {"gridEntriesDelivered", m_deliveredGridEntries[deck].load(std::memory_order_acquire)},
        {"cueSeconds", indicator.cueSeconds}, {"cueDistanceSec", distance},
        {"cueDistanceBeats", engine && engine->getTrackData()
            ? distance * engine->getTrackData()->bpmAt(source) / 60.0 : 0.0}
    };
}

bool DDJFLX10Controller::replayJogReports(int deck, const QString& hex)
{
    if (!m_connected || deck < 1 || deck > 4 || hex.size() > kHidPacketSize * kXx39Fragments * 4)
        return false;
    QByteArray digits;
    for (auto ch : hex) {
        if (ch.isSpace())
            continue;
        const auto c = ch.toLower().toLatin1();
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
        digits.append(c);
    }
    const auto bytes = QByteArray::fromHex(digits);
    if (digits.size() != bytes.size() * 2 || bytes.size() < kHidPacketSize)
        return false;
    if (bytes[1] == char(0x27) && bytes.size() == kHidPacketSize)
        return setJogCueTest(deck, static_cast<unsigned char>(bytes[3]),
                            static_cast<unsigned char>(bytes[18]),
                            static_cast<unsigned char>(bytes[19]));
    if (bytes[1] == char(0x30) && bytes.size() == kHidPacketSize
        && bytes.mid(2, 4) == QByteArray::fromHex("01000100")) {
        auto report = bytes;
        put8(report, 0, deckByte(deck));
        return writePacket(report);
    }
    if (bytes[1] != char(0x39) || bytes.size() != kHidPacketSize * kXx39Fragments)
        return false;
    PadReports reports;
    for (int i = 0; i < kXx39Fragments; ++i) {
        auto& report = reports[i];
        report = bytes.mid(i * kHidPacketSize, kHidPacketSize);
        if (report[1] != char(0x39) || report[2] != char(i + 1)
            || report[3] != 0 || report[4] != char(kXx39Fragments) || report[5] != 0)
            return false;
        put8(report, 0, deckByte(deck));
    }
    return writePackets(reports);
}

bool DDJFLX10Controller::setJogCueTest(int deck, int flags, int state, int code, const QVariantMap& options)
{
    if (!m_connected || deck < 1 || deck > 4 || (flags != 0x80 && flags != 0x88)
        || state < -1 || state > 5 || code < 0 || code > 255)
        return false;
    const int phase = options.value(QStringLiteral("phase"), -1).toInt();
    const int motion = options.value(QStringLiteral("motion"), 0).toInt();
    const int byte15 = options.value(QStringLiteral("byte15"), 1).toInt();
    const auto bytes32Text = options.value(QStringLiteral("bytes32"), QStringLiteral("FFFFFF")).toString();
    static const QRegularExpression hexBytes(QStringLiteral("^[0-9A-Fa-f]{6}$"));
    if (phase < -1 || phase >= 3600 || motion < 0 || motion > 2
        || (byte15 != 1 && byte15 != 4) || !hexBytes.match(bytes32Text).hasMatch())
        return false;
    const bool reset = state < 0 && flags == 0x80 && options.isEmpty();
    if (deck > 2 && !reset)
        return false;
    const auto bytes = QByteArray::fromHex(bytes32Text.toLatin1());
    m_cueTests[deck] = {state, code, static_cast<uint8_t>(flags), static_cast<uint8_t>(byte15),
        {static_cast<uint8_t>(bytes[0]), static_cast<uint8_t>(bytes[1]), static_cast<uint8_t>(bytes[2])},
        phase, motion, std::chrono::steady_clock::now()};
    if (reset) {
        m_lastCueReports[deck].clear();
        m_padOverviews[deck].reset();
        m_nextJogMetadataMs = 0;
    }
    publishDeckState(deck);
    return true;
}
bool DDJFLX10Controller::sendXx33Album(int deck, const QByteArray& jpeg)
{
    if (jpeg.isEmpty())
        return true;

    const int firstCapacity = 119;
    const int nextCapacity = 122;
    const int maxBytes = kAlbumArtMaxBytes;
    const int jpegSize = std::min(static_cast<int>(jpeg.size()), maxBytes);
    const int totalPackets = jpegSize <= firstCapacity
                                 ? 1
                                 : 1 + ((jpegSize - firstCapacity + nextCapacity - 1) / nextCapacity);

    std::vector<QByteArray> reports;
    reports.reserve(totalPackets);
    int offset = 0;
    for (int segment = 1; segment <= totalPackets; ++segment) {
        QByteArray p = packet();
        put8(p, 0, deckByte(deck));
        put8(p, 1, 0x33);
        put8(p, 2, segment);
        put8(p, 4, totalPackets);

        if (segment == 1) {
            put8(p, 6, jpegSize);
            put8(p, 7, jpegSize >> 8);
            const int take = std::min(firstCapacity, jpegSize - offset);
            p.replace(9, take, jpeg.constData() + offset, take);
            offset += take;
        } else {
            const int take = std::min(nextCapacity, jpegSize - offset);
            p.replace(6, take, jpeg.constData() + offset, take);
            offset += take;
        }

        reports.push_back(std::move(p));
    }
    return writePackets(reports);
}
bool DDJFLX10Controller::sendXx35(int deck)
{
    // Verified against PioneerDDJFLX10-screen.js v1.0 (_sendInit35): one
    // all-zero packet followed by two packets carrying the CONSTANTS
    // 0x0e/0xe3 at [2]/[3]. An earlier pass here reinterpreted those two
    // bytes as a little-endian PWV5 entry count (0xe30e == 58126 == 387.5 s
    // at 150 entries/s looked like a captured track length). The working
    // implementation sends them unchanged for every track, so they are a
    // fixed header, not a length.
    std::array reports {packet(), packet(), packet()};
    for (auto& report : reports) {
        put8(report, 0, deckByte(deck));
        put8(report, 1, 0x35);
    }
    for (int i = 1; i < static_cast<int>(reports.size()); ++i) {
        put8(reports[i], 2, 0x0E);
        put8(reports[i], 3, 0xE3);
    }
    return writePackets(reports, m_waveformRequestEpoch[deck]);
}
bool DDJFLX10Controller::sendXx36Window(int deck, const QByteArray& waveform, int entry)
{
    const int entryCount = waveform.size() / 2;
    if (entryCount <= 0)
        return false;

    entry = std::clamp(entry, 0, std::max(0, entryCount - 19));
    const int take = std::min(19, entryCount - entry);

    QByteArray p = packet();
    put8(p, 0, deckByte(deck));
    put8(p, 1, 0x36);
    put8(p, 2, 0x01);
    put8(p, 4, 0x01);
    put8(p, 6, 0x13);
    // Byte layout verified against PioneerDDJFLX10-screen.js v1.0
    // (_uploadWaveform), which is byte-for-byte checked against Serato
    // captures: [2]=0x01 constant (NOT a segment counter), [4]=0x01,
    // [6]=0x13 (19 entries), LE32 entry position at [10..13], payload at
    // [14]. An earlier pass moved the position to [8..11] on the strength of
    // a prose summary; the working implementation disagrees and wins.
    put8(p, 10, entry);
    put8(p, 11, entry >> 8);
    put8(p, 12, entry >> 16);
    put8(p, 13, entry >> 24);
    p.replace(14, take * 2, waveform.mid(entry * 2, take * 2));
    return writePacket(p);
}
bool DDJFLX10Controller::sendXx2f(int deck)
{
    const auto* engine = deckEngine(deck);
    const auto* track = engine && engine->hasTrack() ? engine->getTrackData() : nullptr;
    const auto grid = track ? track->getBeatGridSnapshot() : nullptr;
    if (m_queuedGridEntries[deck] != -1 && m_queuedGrids[deck] == grid)
        return true;

    std::vector<Xx2fBeat> beats;
    bool overflow = false;
    if (grid) {
        const double duration = engine->getDuration();
        beats.reserve(std::min<std::size_t>(grid->size(), 0x10000));
        for (const auto& marker : *grid) {
            if (!marker.isBeat || !std::isfinite(marker.positionSec)
                || marker.positionSec < 0.0 || marker.positionSec > duration)
                continue;
            if (!marker.isDownbeat && (marker.beatInBar < 1 || marker.beatInBar > 4))
                continue;
            if (marker.positionSec > 0xffffff / 1000.0 || beats.size() >= 0xffff) {
                overflow = true;
                beats.clear();
                break;
            }
            const auto time = std::llround(marker.positionSec * 1000.0);
            const auto code = static_cast<uint8_t>(marker.isDownbeat || marker.beatInBar == 1
                ? 0 : marker.beatInBar);
            beats.push_back({code, static_cast<uint32_t>(time)});
        }
    }

    const auto reports = encodeXx2fPackets(deck, beats);
    if (!writePackets(reports))
        return false;
    m_queuedGrids[deck] = grid;
    m_queuedGridEntries[deck] = overflow ? -2 : static_cast<int>(beats.size());
    return true;
}
bool DDJFLX10Controller::clearDeckDisplay(int deck)
{
    m_uploadActive[deck] = false;
    m_uploadWindowsSent[deck] = 0;
    m_uploadStartWindows[deck] = 0;

    constexpr std::array commands {0x27, 0x30, 0x33, 0x35, 0x36};
    std::array<QByteArray, commands.size()> reports;
    for (std::size_t i = 0; i < commands.size(); ++i) {
        reports[i] = packet();
        put8(reports[i], 0, deckByte(deck));
        put8(reports[i], 1, commands[i]);
    }
    const std::optional<std::uint64_t> idleEpoch = m_waveformTrackPaths[deck].isEmpty()
        ? std::optional{m_waveformRequestEpoch[deck]} : std::nullopt;
    m_deckClearPending[deck] = !writePackets(reports, idleEpoch);
    return !m_deckClearPending[deck];
}
bool DDJFLX10Controller::sendXx27(int deck, const DeckDisplaySnapshot& snapshot,
                                  qint64 nowMs, const QByteArray& cueBasis, std::uint64_t loadEpoch)
{
    const QByteArray p = encodeXx27Packet(deck, snapshot);

    // Suppressing byte-identical packets indefinitely made the firmware treat
    // the state stream as stopped: while scratching the position changes every
    // tick so packets differ and flow, but on a paused or idle deck the packet
    // is identical forever and nothing was sent at all. That is exactly the
    // "display only updates while I scratch" behaviour. Dedup still bounds the
    // rate, but an unchanged state is refreshed as a heartbeat.
    if (deck < 0 || deck >= static_cast<int>(m_displayLastPacket.size()))
        return false;

    if (m_displayLastPacket[deck] == p
        && nowMs - m_displayLastSentMs[deck] < kXx27HeartbeatIntervalMs) {
        return true;
    }

    // Keep the latest position, but never turn a burst into an unbounded
    // stream of USB interrupt reports.
    if (nowMs - m_displayLastSentMs[deck] < kJogStateIntervalMs)
        return true;

    const bool ok = writePacket(p, &cueBasis, loadEpoch);
    if (ok) {
        m_displayLastPacket[deck] = p;
        m_displayLastSentMs[deck] = nowMs;
    }
    return ok;
}
QByteArray DDJFLX10Controller::generateCoverJpeg(int deck) const
{
    const DjEngine* engine = deckEngine(deck);
    if (!engine || !engine->hasTrack())
        return {};
    if (!engine->hasCoverArt()) {
        // The deck never reported artwork for this track. Distinguish that from
        // "artwork present but unusable" so the log names the actual stage that
        // dropped the picture instead of leaving the whole path silent.
        qInfo() << "[DDJ-FLX10] Deck" << deck
                << "reports no cover art for" << engine->trackTitle();
        return {};
    }

    const QImage cover = engine->currentCoverImage();
    if (cover.isNull())
        return {};

    for (const auto [side, quality] : {std::pair{240, 86}, std::pair{240, 74}, std::pair{180, 72}, std::pair{160, 66}}) {
        const QByteArray jpeg = encodeCoverJpeg(cover, side, quality);
        if (!jpeg.isEmpty() && jpeg.size() <= kAlbumArtMaxBytes)
            return jpeg;
    }

    // Every attempt produced nothing or something too large for the xx33
    // segment stream. Say so rather than failing silently: a bail-out here is
    // indistinguishable from "this track has no artwork" in the log.
    qWarning() << "[DDJ-FLX10] Deck" << deck
               << "has cover art" << cover.size()
               << "but no encoding fit the" << kAlbumArtMaxBytes
               << "byte album-art budget";
    return {};
}
bool DDJFLX10Controller::uploadCoverArt(int deck)
{
    const QByteArray jpeg = generateCoverJpeg(deck);
    if (jpeg.isEmpty()) {
        // No artwork yet — either the file carries none, or extraction has not
        // finished. Leave the remembered URL empty so the metadata handler
        // retries once a picture becomes available.
        return true;
    }

    qInfo() << "[DDJ-FLX10] Deck" << deck << "uploading cover art bytes" << jpeg.size();
    if (!sendXx33Album(deck, jpeg))
        return false;

    if (const DjEngine* engine = deckEngine(deck))
        m_lastCoverUrls[deck] = engine->coverArtUrl();
    return true;
}
double DDJFLX10Controller::deckDisplayDuration(int deck) const
{
    return validTrackDuration(deckEngine(deck));
}
double DDJFLX10Controller::deckDisplayPosition(int deck) const
{
    return validTrackPosition(deckEngine(deck), deckDisplayDuration(deck));
}
DDJFLX10Controller::DeckStateFeed
DDJFLX10Controller::captureDeckStateFeed(int deck) const
{
    DeckStateFeed feed;
    if (deck < 1 || deck > 2)
        return feed;
    feed.loadEpoch = m_waveformRequestEpoch[deck];

    const DjEngine* engine = deckEngine(deck);
    feed.trackDurationSec = deckDisplayDuration(deck);
    if (!engine)
        return feed;

    feed.hasEngine = true;
    feed.bpm = std::max(0.0, engine->getCurrentBpm());
    feed.tempoPercent = engine->getTempoPercent();
    feed.playing = engine->isPlaying();
    feed.scratching = engine->isScratchVisualActive();
    feed.reverse = engine->isReverse();
    feed.fastSearch = engine->fastSearchActive();
    feed.trackGeneration = engine->displayTrackGeneration();
    feed.latencyCompensationSec = engine->visualLatencyCompensationSeconds();
    feed.keyByte = m_cachedDeckKeyBytes[deck];
    feed.cueTest = m_cueTests[deck];
    return feed;
}

void DDJFLX10Controller::publishDeckState(int deck)
{
    if (deck < 1 || deck > 2)
        return;
    const DeckStateFeed feed = captureDeckStateFeed(deck);
    auto& cell = m_deckStateCells[static_cast<std::size_t>(deck)];
    const std::lock_guard lock(cell.mutex);
    cell.value = feed;
}

DDJFLX10Controller::DeckStateFeed DDJFLX10Controller::readDeckState(int deck) const
{
    if (deck < 0 || deck >= static_cast<int>(m_deckStateCells.size()))
        return {};
    const auto& cell = m_deckStateCells[static_cast<std::size_t>(deck)];
    const std::lock_guard lock(cell.mutex);
    return cell.value;
}

void DDJFLX10Controller::startDisplayThread()
{
    stopDisplayThread();
    m_displayThreadStopping.store(false, std::memory_order_release);
    m_displayLastPacket.fill({});
    m_displayLastSentMs.fill(-kJogStateIntervalMs);
    m_displayThread = std::thread([this] { displayThreadLoop(); });
}

void DDJFLX10Controller::stopDisplayThread() noexcept
{
    m_displayThreadStopping.store(true, std::memory_order_release);
    if (m_displayThread.joinable())
        m_displayThread.join();
}

void DDJFLX10Controller::displayThreadLoop()
{
    // A fixed wake-up grid rather than "sleep 5 ms after the work": the period
    // is what the firmware watches, and letting it drift with the cost of a
    // packet is what turns a busy moment into a visible stutter. A tick that
    // arrives after its slot is counted and the grid is re-based, so the loop
    // never tries to catch up by sending a burst.
    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::milliseconds(kJogStateIntervalMs);
    const auto epoch = clock::now();
    auto next = epoch + period;
    std::array<QByteArray, 5> cueBasis;
    std::array<Xx30Cues, 5> cueTables {};
    std::array<int, 5> lastCueSlots {-1, -1, -1, -1, -1};

    while (!m_displayThreadStopping.load(std::memory_order_acquire)) {
        std::this_thread::sleep_until(next);
        const auto now = clock::now();
        if (now >= next + period) {
            m_displayTicksLate.fetch_add(1, std::memory_order_relaxed);
            next = now + period;
        } else {
            next += period;
        }
        if (m_displayThreadStopping.load(std::memory_order_acquire))
            break;
        if (!m_displayFeedActive.load(std::memory_order_acquire))
            continue;

        m_displayTicks.fetch_add(1, std::memory_order_relaxed);
        const auto nowMs = static_cast<qint64>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - epoch)
                .count());

        for (int deck = 1; deck <= 2; ++deck) {
            auto& cell = m_deckStateCells[static_cast<std::size_t>(deck)];
            if (cell.forceResend.exchange(false, std::memory_order_acq_rel)) {
                m_displayLastPacket[deck].clear();
                lastCueSlots[deck] = -1;
            }

            const DeckStateFeed feed = readDeckState(deck);
            DeckDisplaySnapshot snapshot;
            snapshot.trackDurationSec = feed.trackDurationSec;
            snapshot.bpm = feed.bpm;
            snapshot.tempoPercent = feed.tempoPercent;
            snapshot.playing = feed.playing;
            snapshot.scratching = feed.scratching;
            snapshot.reverse = feed.reverse;
            snapshot.keyByte = feed.keyByte;

            const std::atomic<double>* sink =
                m_deckPlayheadSinks[static_cast<std::size_t>(deck)].load(
                    std::memory_order_acquire);
            if (!feed.hasEngine || sink == nullptr) {
                // No deck attached, so there is no position to show. An earlier
                // pass free-ran a synthetic sweep here to keep an unbound screen
                // looking alive; that turned a wiring fault into a platter that
                // spun smoothly and meant nothing, which is far harder to spot
                // than a platter that stands still. Stand still.
                snapshot.sourcePositionSec = 0.0;
                snapshot.playing = false;
            } else {
                const auto* presentationClock =
                    m_deckPresentationClocks[static_cast<std::size_t>(deck)].load(
                        std::memory_order_acquire);
                const auto presentation = presentationClock
                    ? presentationClock->snapshot() : AudioPresentationPosition{};
                snapshot.sourcePositionSec = flx10::displayPosition(
                    presentation, feed.trackGeneration,
                    sink->load(std::memory_order_acquire), snapshot.trackDurationSec,
                    feed.latencyCompensationSec,
                    juce::Time::getMillisecondCounterHiRes() * 0.001,
                    feed.playing, feed.scratching, feed.reverse, feed.fastSearch);
            }

#if defined(BROCKDJ_FLX10_HAS_HID)
            QByteArray delivered;
            {
                std::lock_guard lock(m_hidWriteMutex);
                delivered = m_deliveredCueReports[deck];
            }
            if (cueBasis[deck] != delivered) {
                cueBasis[deck] = std::move(delivered);
                cueTables[deck] = decodeXx30Cues(cueBasis[deck]);
                lastCueSlots[deck] = -1;
            }
#endif
            snapshot.hotCue = cueIndicator(cueTables[deck], snapshot.sourcePositionSec, lastCueSlots[deck]);
            lastCueSlots[deck] = snapshot.hotCue.slot;
            const auto& test = feed.cueTest;
            snapshot.displayFlags = test.flags;
            snapshot.byte15 = test.byte15;
            snapshot.bytes32 = test.bytes32;
            snapshot.phaseOverride = test.phase;
            if (test.state >= 0) {
                snapshot.hotCue.state = static_cast<uint8_t>(test.state);
                snapshot.hotCue.code = static_cast<uint8_t>(test.code);
            }
            if (test.motion != 0) {
                const double elapsed = std::chrono::duration<double>(now - test.started).count();
                if (test.motion == 1) {
                    snapshot.phaseOverride = cueRelativePhaseTicks(elapsed);
                } else {
                    const double delta = std::fmod(std::max(0.0, elapsed), 18.0) - 9.0;
                    snapshot.hotCue.state = static_cast<uint8_t>(cueProximityLevel(delta));
                    snapshot.hotCue.code = static_cast<uint8_t>(test.code);
                    snapshot.phaseOverride = cueRelativePhaseTicks(delta);
                }
            }
            sendXx27(deck, snapshot, nowMs, cueBasis[deck], feed.loadEpoch);
        }
    }
}

QString DDJFLX10Controller::deckKey(int deck) const
{
    const DjEngine* engine = deckEngine(deck);
    if (!engine)
        return {};

    if (const TrackData* trackData = engine->getTrackData()) {
        const QString detectedKey = trackData->getDetectedKey().trimmed();
        if (!detectedKey.isEmpty())
            return detectedKey;
    }

    return engine->trackKey().trimmed();
}
uint8_t DDJFLX10Controller::deckKeyByte(int deck) const
{
    return musicalKeyByte(deckKey(deck));
}
int DDJFLX10Controller::currentWaveformEntry(int deck) const
{
    const QByteArray& waveform = m_waveforms[deck];
    const int entries = waveform.size() / 2;
    if (entries <= 19 || m_clockStartMs <= 0)
        return 0;

    const DjEngine* engine = deckEngine(deck);
    if (engine && engine->getDuration() > 0.0f) {
        const double duration = validTrackDuration(engine);
        const double position = validTrackPosition(engine, duration);
        const int entry = waveformEntryForTimeline(position, duration, entries);
        return std::clamp(entry, 0, entries - 19);
    }

    const double elapsed = (QDateTime::currentMSecsSinceEpoch() - m_clockStartMs) / 1000.0;
    const double duration = std::max(1.0, m_waveformDurations[deck]);
    const double fraction = std::fmod(std::max(0.0, elapsed), duration) / duration;
    return std::clamp(static_cast<int>(fraction * entries), 0, entries - 19);
}
