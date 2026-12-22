#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QUuid>

#include <cmath>
#include <cstdint>
#include <optional>

#include "link/brock/BrockLinkCodec.h"

// BROCKDJ Link message payloads. Each one is carried inside an authenticated
// envelope (BrockLinkSecurity.h); the first payload byte is the message type.
// The byte layouts are specified in docs/brockdj-link-protocol.md.
namespace brocklink {

inline constexpr quint16 kPort = 50777;
inline constexpr const char* kGroup = "239.255.77.42";
inline constexpr int kMaxSlots = 4;
inline constexpr int kMaxPathBytes = 1000;

enum class MessageType : quint8 { Hello = 1, State = 2, Command = 3, Goodbye = 4, Control = 5, Setting = 6 };
enum class ManualRole : quint8 { Auto = 0, Master = 1, Client = 2 };
// LoadTrack/LoadResult: push a track to a player of the peer.
// CatalogRequest/CatalogOffer: ask a peer for the list of tracks in its library; the
// answer is a JSON file offered over the TCP transfer. FetchRequest/FetchOffer: ask a
// peer for one file of that catalog (text = the path as listed in the catalog).
// AnalysisRequest/AnalysisOffer: the peer's analysis of that file (beat grid, cues, loops) as a
// DeckPathRequest/DeckPathReply: which file a player of the peer (slot) has loaded right now, so a
// computer that plays no audio can show the same deck.
// WaveformRequest/WaveformOffer: a compact overview of the waveform of a player (slot), offered as a
// file, so another computer can draw the master deck's waveform without having its audio file.
// JSON object, so the file can be played without being analysed or stored in the own library.
enum class CommandKind : quint8 {
    LoadTrack = 1, LoadResult = 2, CatalogRequest = 3, CatalogOffer = 4, FetchRequest = 5, FetchOffer = 6,
    AnalysisRequest = 7, AnalysisOffer = 8, DeckPathRequest = 9, DeckPathReply = 10,
    WaveformRequest = 11, WaveformOffer = 12
};

struct Hello {
    QUuid instance;
    qint64 startMs = 0;
    QString name;
    ManualRole manualRole = ManualRole::Auto;
    qint8 manualSlotBase = -1; // -1: automatic
    QList<quint8> deckSlots;   // link slots of the decks this instance shares
    bool audioHub = false;     // main device: all audio and MIDI run here
    bool sharesLibrary = false; // other players may browse this instance's library
};

struct DeckState {
    QUuid instance;
    quint8 slot = 0;
    bool hasTrack = false;
    bool playing = false;
    double positionSec = 0.0;  // track time
    double trackBpm = 0.0;
    double tempoRatio = 1.0;
    double downbeatSec = 0.0;  // a downbeat near the playhead
    qint32 downbeatBar = 1;    // display bar number of that downbeat
    // Tempo master of the whole network: only one deck is master at a time.
    bool isMaster = false;
    bool masterManual = false; // chosen with the MASTER button (beats automatic claims)
    qint64 masterClaimMs = 0;  // wall clock time this deck became master
    // Exact timing for tempo sync across computers. All values belong to the
    // moment `sentAtUs` (sender's wall clock, microseconds); receivers
    // extrapolate from there, which removes network and timer jitter.
    qint64 sentAtUs = 0;
    double effectiveBpm = 0.0;        // trackBpm * tempo, as the sender's sync sees it
    double beatPhase = 0.0;           // 0..1 inside the beat, as the sender's sync sees it
    double barPosition = 0.0;         // 0..1 inside the bar
    double keylockLatencySec = 0.0;   // pipeline latency the phase has to be corrected by
    double visualLeadSec = 0.0;       // how far the sender's own display runs ahead of its audible position
    QString title;
};

// Command from one instance to a player slot of another. LoadTrack asks the
// target to load `text` (a file path it may reach, or else fetch over TCP);
// LoadResult is the answer.
struct Command {
    QUuid sender;
    QUuid target;
    quint8 slot = 0;
    CommandKind kind = CommandKind::LoadTrack;
    bool ok = false;      // LoadResult
    QString text;         // path (LoadTrack) or reason (LoadResult)
    quint32 seq = 0;
    // LoadTrack: the file can be fetched over TCP from the sender.
    qint64 fileSize = 0;
    quint16 port = 0;
    quint64 token = 0;
    QByteArray sha256;    // 32 bytes of the file, or empty
};

// A controller parameter for a deck owned by another instance. `suffix` is the
// parameter name without its "deckX_" prefix; the receiver re-attaches its own
// local deck letter for the addressed player slot.
// Slot value of a control that belongs to no deck (crossfader, master, headphones, sampler, fx).
// Its suffix is the complete parameter id.
inline constexpr quint8 kGlobalControlSlot = 0xFF;

struct Control {
    QUuid sender;
    QUuid target;
    quint8 slot = 0;
    QString suffix;
    float value = 0.0f;
    quint8 method = 0;    // 0 standard, 1 always-dispatch (buttons, encoders)
    bool jog = false;
    quint32 seq = 0;
};

inline QByteArray encode(const Hello& h)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::Hello)).uuid(h.instance).i64(h.startMs).string(h.name, 64)
        .u8(static_cast<quint8>(h.manualRole)).i8(h.manualSlotBase)
        .u8(static_cast<quint8>(std::min<qsizetype>(h.deckSlots.size(), 8)));
    for (qsizetype i = 0; i < h.deckSlots.size() && i < 8; ++i)
        w.u8(h.deckSlots[i]);
    w.u8(static_cast<quint8>((h.audioHub ? 1 : 0) | (h.sharesLibrary ? 2 : 0))); // flags
    return w.take();
}

inline QByteArray encode(const DeckState& d)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::State)).uuid(d.instance).u8(d.slot)
        .u8(static_cast<quint8>((d.hasTrack ? 1 : 0) | (d.playing ? 2 : 0) | (d.isMaster ? 4 : 0)
                                | (d.masterManual ? 8 : 0)))
        .f64(d.positionSec).f64(d.trackBpm).f64(d.tempoRatio).f64(d.downbeatSec).i32(d.downbeatBar)
        .i64(d.masterClaimMs).i64(d.sentAtUs).f64(d.effectiveBpm).f64(d.beatPhase).f64(d.barPosition)
        .f64(d.keylockLatencySec).f64(d.visualLeadSec).string(d.title, 120);
    return w.take();
}

inline QByteArray encode(const Command& c)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::Command)).uuid(c.sender).uuid(c.target).u8(c.slot)
        .u8(static_cast<quint8>(c.kind)).boolean(c.ok).u32(c.seq).i64(c.fileSize).u16(c.port).u64(c.token);
    QByteArray hash = c.sha256.left(32);
    hash.resize(32, '\0');
    w.bytes(hash).string(c.text, kMaxPathBytes);
    return w.take();
}

inline QByteArray encode(const Control& c)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::Control)).uuid(c.sender).uuid(c.target).u8(c.slot)
        .string(c.suffix, 80).f32(c.value).u8(c.method).boolean(c.jog).u32(c.seq);
    return w.take();
}

// One shared setting (last writer wins by `stampMs`, wall clock milliseconds).
struct Setting {
    QUuid sender;
    QString key;
    QString value;
    qint64 stampMs = 0;
};

inline QByteArray encode(const Setting& s)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::Setting)).uuid(s.sender).string(s.key, 80).string(s.value, 200).i64(s.stampMs);
    return w.take();
}

inline std::optional<Setting> decodeSetting(const QByteArray& data)
{
    Reader r(data);
    Setting s;
    if (r.u8() != static_cast<quint8>(MessageType::Setting))
        return std::nullopt;
    s.sender = r.uuid();
    s.key = r.string();
    s.value = r.string();
    s.stampMs = r.i64();
    if (!r.ok() || !r.atEnd() || s.sender.isNull() || s.key.isEmpty() || s.stampMs <= 0)
        return std::nullopt;
    return s;
}

inline QByteArray encodeGoodbye(const QUuid& instance)
{
    Writer w;
    w.u8(static_cast<quint8>(MessageType::Goodbye)).uuid(instance);
    return w.take();
}

inline std::optional<MessageType> peekType(const QByteArray& payload)
{
    if (payload.isEmpty())
        return std::nullopt;
    const auto type = static_cast<quint8>(payload[0]);
    if (type < 1 || type > 6)
        return std::nullopt;
    return static_cast<MessageType>(type);
}

inline std::optional<Hello> decodeHello(const QByteArray& data)
{
    Reader r(data);
    Hello h;
    if (r.u8() != static_cast<quint8>(MessageType::Hello))
        return std::nullopt;
    h.instance = r.uuid();
    h.startMs = r.i64();
    h.name = r.string().left(64);
    const quint8 role = r.u8();
    h.manualSlotBase = r.i8();
    const quint8 count = r.u8();
    if (!r.ok() || role > 2 || count > 8 || h.manualSlotBase < -1 || h.manualSlotBase >= kMaxSlots)
        return std::nullopt;
    h.manualRole = static_cast<ManualRole>(role);
    for (quint8 i = 0; i < count; ++i) {
        const quint8 slot = r.u8();
        if (slot < kMaxSlots)
            h.deckSlots.push_back(slot);
    }
    const quint8 flags = r.u8();
    if (!r.ok() || !r.atEnd() || h.instance.isNull())
        return std::nullopt;
    h.audioHub = flags & 1;
    h.sharesLibrary = flags & 2;
    return h;
}

inline std::optional<DeckState> decodeState(const QByteArray& data)
{
    Reader r(data);
    DeckState d;
    if (r.u8() != static_cast<quint8>(MessageType::State))
        return std::nullopt;
    d.instance = r.uuid();
    d.slot = r.u8();
    const quint8 flags = r.u8();
    d.positionSec = r.f64();
    d.trackBpm = r.f64();
    d.tempoRatio = r.f64();
    d.downbeatSec = r.f64();
    d.downbeatBar = r.i32();
    d.masterClaimMs = r.i64();
    d.sentAtUs = r.i64();
    d.effectiveBpm = r.f64();
    d.beatPhase = r.f64();
    d.barPosition = r.f64();
    d.keylockLatencySec = r.f64();
    d.visualLeadSec = r.f64();
    d.title = r.string();
    if (!r.ok() || !r.atEnd() || d.slot >= kMaxSlots || d.instance.isNull()
        || !std::isfinite(d.positionSec) || !std::isfinite(d.trackBpm)
        || !std::isfinite(d.tempoRatio) || !std::isfinite(d.downbeatSec) || !std::isfinite(d.effectiveBpm)
        || !std::isfinite(d.beatPhase) || !std::isfinite(d.barPosition) || !std::isfinite(d.keylockLatencySec)
        || !std::isfinite(d.visualLeadSec))
        return std::nullopt;
    d.hasTrack = flags & 1;
    d.playing = flags & 2;
    d.isMaster = flags & 4;
    d.masterManual = (flags & 8) && d.isMaster;
    return d;
}

inline std::optional<Command> decodeCommand(const QByteArray& data)
{
    Reader r(data);
    Command c;
    if (r.u8() != static_cast<quint8>(MessageType::Command))
        return std::nullopt;
    c.sender = r.uuid();
    c.target = r.uuid();
    c.slot = r.u8();
    const quint8 kind = r.u8();
    c.ok = r.boolean();
    c.seq = r.u32();
    c.fileSize = r.i64();
    c.port = r.u16();
    c.token = r.u64();
    c.sha256 = r.take(32);
    c.text = r.string();
    if (!r.ok() || !r.atEnd() || c.slot >= kMaxSlots || kind < 1 || kind > 12 || c.sender.isNull())
        return std::nullopt;
    if (c.sha256 == QByteArray(32, '\0'))
        c.sha256.clear();
    c.kind = static_cast<CommandKind>(kind);
    return c;
}

inline std::optional<Control> decodeControl(const QByteArray& data)
{
    Reader r(data);
    Control c;
    if (r.u8() != static_cast<quint8>(MessageType::Control))
        return std::nullopt;
    c.sender = r.uuid();
    c.target = r.uuid();
    c.slot = r.u8();
    c.suffix = r.string();
    c.value = r.f32();
    c.method = r.u8();
    c.jog = r.boolean();
    c.seq = r.u32();
    if (!r.ok() || !r.atEnd() || (c.slot >= kMaxSlots && c.slot != kGlobalControlSlot) || c.sender.isNull() || c.suffix.isEmpty()
        || c.method > 1 || !std::isfinite(c.value))
        return std::nullopt;
    return c;
}

inline std::optional<QUuid> decodeGoodbye(const QByteArray& data)
{
    Reader r(data);
    if (r.u8() != static_cast<quint8>(MessageType::Goodbye))
        return std::nullopt;
    const QUuid id = r.uuid();
    if (!r.ok() || !r.atEnd() || id.isNull())
        return std::nullopt;
    return id;
}

} // namespace brocklink
