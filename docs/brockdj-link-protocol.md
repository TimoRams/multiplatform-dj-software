# BROCKDJ Link protocol, version 2 (draft)

BROCKDJ Link lets several DJ applications on one computer or one LAN find each other, show each other's beat position, send tracks and forward controller input. This document specifies the wire format so that other applications can implement it. It is a draft: expect changes until a first version is declared stable.

All integers are big endian. Strings are UTF-8 with a `u16` byte length prefix and no terminator. Floats are IEEE 754. UUIDs are the 16 bytes of RFC 4122.

## Transport

| Purpose | Transport |
| --- | --- |
| Discovery, state, commands, controller messages | UDP multicast `239.255.77.42`, port `50777`. Send on every multicast-capable interface including loopback, join on all of them. |
| File transfer | TCP connection to the port named in the load command |

Because a socket joined on several interfaces can receive one datagram several times, receivers must discard duplicates (see counter).

## Pairing and trust

Computers that should link share a **pairing code**: 16 characters from `ABCDEFGHJKLMNPQRSTUVWXYZ23456789` (80 bits), shown as `XXXX-XXXX-XXXX-XXXX`. It is entered case-insensitively and with or without dashes. A new code is generated randomly by the first application that starts.

- `groupKey = PBKDF2-HMAC-SHA256(password = code (upper case, no dashes), salt = "BROCKDJ-LINK/v2", iterations = 20000, length = 32)`
- `groupId = SHA-256("BROCKDJ-LINK/id" || groupKey)[0..8]` (public; identifies the group, reveals nothing useful)

Applications store the code once and trust it from then on. Instances on the same computer read it from a file in the user's configuration folder (owner read/write only), so they pair without any input. A different computer joins by entering the code once. Creating a new code cuts off every computer that does not know it.

This authenticates senders as group members. It does not encrypt: track titles and playback positions are visible to anyone on the network. Do not use the pairing code anywhere else.

## Envelope

Every UDP datagram is one envelope:

```
u32   magic          0x42524C4B ("BRLK")
u8    version        2
[8]   groupId
[16]  sender         instance UUID, unique per running application
u64   counter        per sender, strictly increasing (see below)
u16   payloadLength
[..]  payload
[32]  tag            HMAC-SHA256(groupKey, all bytes before the tag)
```

Receivers drop a datagram when the magic, version, group id or length is wrong or the tag does not verify (compare in constant time). The sender in the envelope must match the instance UUID inside the payload; otherwise drop.

**Counter and replay protection.** A sender starts its counter at a value derived from its start time (for example `unixMillis << 16`) and increments by one per datagram. A receiver keeps, per sender, the highest counter seen and a 128 bit window of the counters below it. A counter that is older than the window or already seen is dropped. This removes duplicates and prevents replaying recorded datagrams.

## Payloads

The first payload byte is the message type.

### 1 Hello (about once a second, and on change)

```
u8 type=1 | [16] instance | i64 startMs | string name (max 64 bytes)
| u8 manualRole (0 auto, 1 master, 2 client) | i8 manualSlotBase (-1 auto, 0..3)
| u8 slotCount (<=8) | u8 slot[slotCount]    link slots 0..3 (A..D) of the decks this instance shares
| u8 flags (bit0 audioHub, bit1 sharesLibrary)
```

`audioHub` announces a **main device**: all audio and MIDI of the group run there. Among instances announcing it the oldest (`startMs`, then UUID) is the hub. Every other instance plays no audio and shares no decks (`slotCount` 0), sends controller input and tracks to the hub, and returns to normal when no hub is announced any more.

A peer that has sent no Hello for about 3.5 seconds is considered gone.

### 2 State (about 15 times a second per shared deck while it plays, less when idle)

```
u8 type=2 | [16] instance | u8 slot | u8 flags (bit0 hasTrack, bit1 playing, bit2 master, bit3 manual master)
| f64 positionSec | f64 trackBpm | f64 tempoRatio | f64 downbeatSec | i32 downbeatBar
| i64 masterClaimMs | i64 sentAtUs | f64 effectiveBpm | f64 beatPhase | f64 barPosition | f64 keylockLatencySec
| string title (max 120 bytes)
```

**Exact timing.** `positionSec`, `beatPhase`, `barPosition` and the latency are the sender's own sync values (audible position, not a display position) at the instant `sentAtUs` (sender wall clock, microseconds). A receiver keeps, per sender, the minimum of (arrival time - `sentAtUs`) over the last 3 seconds; that is the clock offset plus the smallest network delay. It extrapolates from `sentAtUs + minimumOffset` to now, so single late packets and timer jitter do not move the playhead. Phases advance by `effectiveBpm / 60` per second (beat) and `/ 240` (bar) while `playing`.

**Tempo master.** There is one tempo master in the whole network, and it can be a deck on any computer. A computer sets the master flag on the deck that is its own master and `masterClaimMs` (wall clock) to the time it claimed it. Everyone else treats that deck as the master for sync (tempo and beat phase, derived from `positionSec`, `downbeatSec`, `trackBpm` and `tempoRatio`, extrapolated with the local clock). Rules every implementation applies identically:

- A claim made with the MASTER button (manual) beats any automatic claim; among manual claims the newest wins.
- Among automatic claims the oldest wins, so an existing master is never stolen by a deck that merely starts playing. A deck that is more suitable (playing, with a tempo) than a stopped master takes over.
- A computer whose own master loses releases it and follows the winner; a state older than 1.5 seconds does not count.

`downbeatSec` is a downbeat close to the playhead and `downbeatBar` its bar number, so a remote display can draw a beat grid without the track.

### 3 Command

```
u8 type=3 | [16] sender | [16] target | u8 slot | u8 kind (1 LoadTrack, 2 LoadResult, 3 CatalogRequest, 4 CatalogOffer, 5 FetchRequest, 6 FetchOffer, 7 AnalysisRequest, 8 AnalysisOffer)
| u8 ok | u32 seq | i64 fileSize | u16 tcpPort | u64 token | [32] sha256 | string text (max 1000 bytes)
```

`LoadTrack`: ask `target` to load `text` (a path it can reach) on `slot`. If the target cannot reach the file it connects to `tcpPort` of the sender (see below). `sha256` is the digest of the file, all zero if unknown; a receiver must verify it after a transfer and refuse a mismatch. `LoadResult` answers with `ok` and a human readable reason in `text`. Duplicates are filtered by the envelope counter; `seq` correlates request and result.

**Library browsing.** A peer with `sharesLibrary` set can be asked for its track list. `CatalogRequest` carries in `text` the revision of the copy the asker already holds (empty if none) and is answered with `CatalogOffer`: `ok` with the current revision (SHA-1 of the JSON, hex) in `text`. When the revisions are equal the offer has no TCP part (`tcpPort` 0) and nothing is transferred; otherwise it is a one-shot TCP offer (`tcpPort`, `token`, `fileSize`, `sha256`) of the zlib-compressed (`qCompress` framing) UTF-8 JSON array with one object per audio file (`id`, `title`, `artist`, `album`, `genre`, `key`, `comment`, `bpm`, `durationSec`, `bitrateKbps`, `rating`, `color`, `path`). `FetchRequest` carries one `path` from that list in `text`; the answer `FetchOffer` repeats the path in `text` and offers the file the same way, or has `ok` false. A sender must serve only paths it has listed in its latest catalog and must refuse everything else; a receiver must ignore offers it did not ask for and must verify `sha256`.

### 4 Goodbye

```
u8 type=4 | [16] instance
```

### 5 Control

```
u8 type=5 | [16] sender | [16] target | u8 slot | string suffix (max 80 bytes)
| f32 value | u8 method (0 standard, 1 always dispatch) | u8 jog | u32 seq
```

A `slot` of 255 marks a parameter that belongs to no deck (`crossfader`, `master_level`, `headphone_*`, `sampler_*`, ...); `suffix` is then the complete parameter id and `target` is the computer that plays the audio. A `suffix` starting with `@` is a named deck action (`@togglePlay`, `@cueButtonPress`, `@setBeatLoop`, ...) with its argument in `value`; the receiver runs it on the deck of `slot` from a fixed list and ignores unknown names. A computer that plays no audio hands all its controls, on-screen or hardware, to the audio computer this way.

Forwards one controller parameter to the deck of `slot` on `target`. `suffix` is the parameter name without its deck prefix (`vol`, `cue`, ...); the receiver attaches the letter of its own deck. A receiver ignores controls unless the user allowed remote control, and unless the sender is a known peer of the group.

### 6 Setting

```
u8 type=6 | [16] sender | string key (max 80 bytes) | string value (max 200 bytes) | i64 stampMs
```

Mirrors one shared application setting. The newest `stampMs` (wall clock milliseconds) wins per key. A receiver applies it only when the user switched settings sync on, the sender is a known peer, and the key is on the receiver's own allow-list of harmless settings (never audio devices, MIDI, file paths or roles). A computer sends all its changed settings once when a peer joins and then each change as it happens.

## File transfer (TCP)

1. The sender opens a TCP listener and puts its port and a random 64 bit single-use `token` into `LoadTrack`. The offer expires after 120 seconds.
2. The receiver connects and sends the token (`u64`). The sender closes the connection if the token is wrong or already used, or if nothing arrives within 5 seconds.
3. The sender streams exactly `fileSize` bytes and closes. Files over 4 GiB are refused.
4. The receiver writes to a temporary file, checks size and SHA-256, then renames it.

The TCP stream is not encrypted. Its protection is the single-use token, which only group members receive (the offer travels in an authenticated datagram).

## Limits a receiver should enforce

- Ignore any datagram larger than 1500 bytes.
- Accept loads only for audio file types, and only when the user allows remote loads.
- Treat all strings as untrusted text; never use `text` as a command.
- Roles and slots are resolved identically on every instance from the Hello messages (oldest manual placement wins, then oldest start time, then UUID), so no election messages exist.

## Not yet covered

Encryption of State and TCP data, per-peer permissions, mDNS discovery and a machine readable set of test vectors. They are planned before the format is declared stable.

**Analysis.** `AnalysisRequest` carries a catalog `path` in `text`; `AnalysisOffer` repeats it and offers a UTF-8 JSON object over the one-shot TCP transfer (`title`, `artist`, `album`, `genre`, `comment`, `durationSec`, `key`, `bpm`, `beats` as `{positionSec, beatInBar}` from the first audible beat on, `hotCues`, `loops`), or has `ok` false. The same rules as for `FetchRequest` apply: only catalog paths are answered, unsolicited offers are ignored. A receiver plays the file with this analysis and does not analyse it or add it to its own library.

## Waveform of a deck (WaveformRequest 11 / WaveformOffer 12)

A computer that shows the tempo master deck of another computer asks that computer for the waveform
of the deck (`slot`; `text` = the receiver's track generation). The answer is the usual file offer
(TCP, token) of a qCompress'ed overview: `"BWV2"`, points per second (u16 LE, 600), count (u32 LE),
then 8 bytes per point: min and max (i16 LE), rms, bass, mid, treble. The receiver draws it with the same colour mapping as the deck waveform and adds the beat grid from the deck state. A request for an older track is ignored.
