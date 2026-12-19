# DJ network

Open **DJ-Netzwerk** in Prepare. Choose the IPv4 adapter facing the players. Use an isolated, trusted DJ network. BrockDJ starts disconnected. Passive mode listens for broadcasts. For live deck data select **Deck-Monitor**. LINK Export is an independent switch in the same session. Wait at least four seconds for player number checks. Close competing applications using the same ports.

## Automatic adapter selection

Choose **Automatisch · DJ-Netz finden** and connect. The session listens for a player announcement or player status on the available IPv4 networks. It checks sender subnet and incoming interface where available. Overlapping subnets without a unique match require manual selection. Discovery ignores mixer and laptop announcements. The first matching player selects the interface until disconnect. Reconnect after adding an adapter or changing networks. Use manual selection for StageLinQ-only setups.

Requesting library sharing in automatic mode waits for discovery before presenting the confirmation with the actual adapter and address. Verify that address before approving. Discovery alone cannot authenticate a player. Closing the page while waiting cancels the pending confirmation. The monitor can stay connected without sharing.

## Share the collection

1. Connect the laptop and players to the same isolated LAN. Select the physical Ethernet interface. A virtual adapter is only needed for a local emulator.
2. Open **DJ-Netzwerk** in Prepare. On narrow windows use **Sammlung → DJ-Netzwerk**. Select a specific adapter to share before any player is online, or let BrockDJ detect the player network.
3. Enable **Bibliothek freigeben**. Confirm the adapter. This starts Show Control if necessary. After the number check, recognized players on the selected network gain read access to the audio files, including players joining later. The player count updates automatically. An expired player loses access until rediscovered. No share is automatically restored at startup.
4. On the player, select BrockDJ and browse ARTIST, ALBUM, TRACK, PLAYLIST or SEARCH. A folder with its own tracks contains an extra playlist with the same name. Search matches title, artist and album. ARTIST groups albums and offers ALL for multiple albums. ALBUM groups matching album titles across artists. Missing tags appear under Unknown. To refresh after library changes, stop the share after unloading and enable it again.

5. Close the network window to see the player strip at the bottom of Prepare. The master readout follows the player reporting MASTER. A dash means no valid tempo has arrived. Click **DJ-Netzwerk** to reopen the waveforms.
6. Drag a local library track onto a player or select a track and click **Laden**. Confirm replacement for an occupied deck. A load needs a mounted laptop source, a recent player status (under 750 ms), stopped playback and no On Air flag. The strip waits for a matching source and track ID for up to twelve seconds. It never retries automatically or starts playback.

The interaction follows the [rekordbox LINK status workflow](https://cdn.rekordbox.com/files/20201111111952/rekordbox6.3.0_manual_EN.pdf#page=95). The [load message](https://github.com/chrisle/rbxport/blob/e69b807/crates/rbl-prolink/src/lib.rs#L1148-L1174) uses the exported location ID, source 17, slot 4 and the zero-based target deck. Only the selected player's address receives the request.

The server builds a read-only SQLite snapshot on its own thread. It indexes one available MP3, M4A, FLAC, WAV or AIFF location per local track, skipping symbolic links and files outside the NFS v2 size limit. NFS requests resolve only opaque aliases and IDs in this snapshot. No host paths, playlists or database files are served as files. Do not modify the source files during playback. Treat all devices sharing an approved IP as having access. Use a dedicated network because IP restrictions do not authenticate the player.

## CDJ3K Emulator on the same Linux laptop

The [emulator's network guide](https://github.com/ntsr-division/cdj3k-emu/blob/v0.5.0/docs/network.md) describes the limitations of NAT and macvtap. The host needs to share the broadcast domain with the player.

1. With NetworkManager installed, use **Development Controls → CDJ3K TAP** or the emulator setup button and confirm creation of a persistent user-owned TAP named `brockdj0` with address `169.254.77.1/16`. NetworkManager automatically activates the profile at boot. This does not bridge Wi-Fi or provide a default route.
2. Select **Network → brockdj0** in the emulator. Restart the slot if necessary. Refresh the adapters in BrockDJ and select the same TAP.
3. Connect in monitor mode, then load a track from an emulated USB library. Check the player number, track, tempo and waveform. Use **Neu abrufen** to retry metadata retrieval.
4. To remove the saved adapter, close the emulator slot and disconnect BrockDJ first. For the profile created above, use `nmcli connection delete id brockdj0`.

## What is exchanged

The monitor announces a free player identity (5 or 6). Deck identity combines IPv4 address and logical player number. Incoming status drives the playhead. The monitor identity remains advertised alongside laptop 17 after mounting. In a CDJ3K emulator session the 292-byte status frames continued when the monitor expired, but the 60-byte precision packets stopped. Reintroducing the monitor restored them. The 0x0B source time is authoritative, even on a paused deck. Closely spaced timestamps give signed motion with at most 25 ms of extrapolation. A repeated position holds still. An implausibly fast jump changes the anchor without predicting further movement. The [secondary play state](https://djl-analysis.deepsymmetry.org/djl-analysis/vcdj.html) can stop the estimate when the jog is held while PLAY remains lit. The player transport state can report playback even without the separate play flag. During an export, a gap in status traffic triggers a new laptop greeting without remounting the source. When those are missing, the monitor interpolates from status updates and realigns to reported beats in the saved grid. Without a grid it estimates from beat number, tempo and elapsed playback time. Estimates are marked ≈ and can be inaccurate after seeks, during scratching or when joining mid-track. In status-only mode, after 750 ms without a new anchor the cursor stops advancing. This display clock never drives audio, loops or sync. Where DBServer permits, a worker fetches title, artist, key, duration, blue overview and grid. BrockDJ requests PWV5 RGB detail and falls back to 150 Hz blue detail. The compact overview and centered scrolling view share the detail columns. The zoom buttons show 2–32 seconds. If the player supplies only an overview, no detail is synthesized. Show Control reuses the same columns and grid served to the player for locally shared tracks. Library data can be unavailable even while status packets arrive.

LINK Export additionally announces laptop 17. To share a single track instead of the collection, load a local MP3, M4A, FLAC, WAV or AIFF into Prepare A. Confirm **Track freigeben** for the selected player. This serves one read-only file and metadata to the selected IP, without exposing library directories. Peers sharing an IP share this access. IP filtering is not authentication. Transfer is unencrypted. Files must fit in the 32-bit NFS size field. Select the laptop on the player if required. **Auf Deck laden** requests replacement on a stopped, off-air deck. Sending a request does not prove that the player accepted it. Keep the application connected until the track is unloaded. Returning to Prepare keeps the share active. Requesting application exit dismisses the modal Link view without stopping the server. Cancelling exit reopens the view. Confirming exit ends the share.

StageLinQ supports discovery and an optional StateMap deck subscription. File browsing and transfer via StageLinQ are unavailable. Encrypted PRO DJ LINK sessions are unsupported. No firmware or encryption settings are modified.

## All-in-one players

For a wired setup select the DJ LAN in **Deck-Monitor**. Enable **Bibliothek freigeben** on a trusted network to browse from the player while monitoring. A shared library, a mounted source and a stream of deck status reports are three distinct states.

BrockDJ counts logical decks separately from addresses. Discovery types 1 and 7 with player numbers 1–6, or actual player status for those numbers, identify decks. The monitor reports how many have live status. Mixer 33 and laptop 17 do not contribute to the deck count. Two decks on one IP share one file access grant. Each retains its own playhead, track, load confirmation and beatgrid. Laptop media queries for device 17 echo the requested slot (4 or legacy 3), following [rbxport's interoperability notes](https://github.com/chrisle/rbxport/blob/e69b807/crates/rbl-link/src/beacon.rs#L1344).

On the XDJ-AZ, [PRO DJ LINK Mode](https://downloads.support.alphatheta.com/manuals/all-in-one-dj-systems/XDJ-AZ/XDJ-AZ_DRI1936B_manual.pdf#page=133) enables external players and disables internal decks 3 and 4. [Protocol observations](https://djl-analysis.deepsymmetry.org/djl-analysis/startup.html) describe two network decks. Do not infer four telemetry streams from the four-channel mixer or successful browsing. Test the AZ with each mode separately. Confirm discovery, browsing, independent loads, master changes, scratching and disconnecting one deck while the other plays. Record firmware and transport. Hardware compatibility remains unverified.

## External display preferences

Open **Settings → DJ-Netzwerk**. The defaults are **Halb**, RGB, centered playhead and classic key notation. **Voll** requests a two-sided track overview. These are preferences for players loading music from the laptop. Local rendering, USB exports, track analysis and audio remain independent.

BrockDJ answers each authorized player request (UDP 50002, type 0x46) with a 72-byte 0x47 response. The [rbxport packet fixtures](https://github.com/chrisle/rbxport/blob/e69b807757a543d9ee61ea1779e6a9070057d23f/crates/rbl-prolink/tests/packets.rs#L444) provide a comparison for this format. Offset 49 selects half/full (1/2), 50 selects blue/RGB/three-band (1/3/4), 52 selects classic/alphanumeric (1/2) and 53 selects center/left (1/2). Byte 56 retains the observed value 2. Its purpose is unknown.

Changes persist locally and apply at the next player request. If the device caches preferences, reselect the BrockDJ source when safe. Do not disconnect an active playback session to refresh settings. Whether a device honors each option depends on its firmware.

## Player artwork and waveforms

Track rows link to artwork by track ID. For tracks with embedded artwork supported by the cover extractor, the server returns square 80 or 240 pixel JPEGs for `0x2003` and `0x2103`. Missing covers return an unavailable response. The server never searches arbitrary neighbouring files. Library metadata includes artist, album, key, genre, duration and tempo where available.

| Player request | Response |
| --- | --- |
| `0x2004` | 400 preview columns and 100 miniature columns |
| `0x2904` | 150 Hz monochrome detail with a little-endian header |
| `0x2c04` / `0x2d04` | RGB overview and detail (PWV4/5), three-band overview and detail (PWV6/7), or PWV3 from EXT |
| `0x2104` | Legacy cues A–C, memory points and saved loops, with millisecond sidecars |
| `0x2b04` | Extended cues A–H, names, hot cue RGB values, memory points and saved loops |
| `0x2204` | Saved beat markers with source times and local tempo where available |

The [DBServer response format](https://github.com/chrisle/rbxport/blob/e69b807/crates/rbl-link/src/blobs.rs) uses a little-endian padded length before each big-endian ANLZ section. The player chooses its own display mode. For an RGB comparison, select RGB on the player and reload the track. Verify the cover in TRACK and on deck, the full overview, scrolling detail after seeking, and beat alignment. Repeat with another track and then return to the first one.

Grid queries use a separate high-priority database job, independent of waveform decoding. Only nonnegative source timestamps fit the player format. Skipping negative lead-in beats preserves each remaining beat’s original bar position and local tempo. No saved analysis is edited. The monitor can show a grid alone, highlights downbeats and retries a missing grid independently when detail is available. Tracks without beat analysis need analysis before export.

The server starts preparing waveform data on a file-info request or the first waveform request. Two background workers share a 32 MiB session cache. Simultaneous requests for the same asset share one job. Cover extraction and waveform preparation run separately from audio file transfers. For an analysed song, the loader seeks directly to the spectral frames. Otherwise it decodes the track using the USB export waveform reader. This first request can take longer. The detail limit is 524,288 columns (about 58 minutes at 150 Hz). This does not limit audio file transfers. Each optional asset request waits at most 1.5 seconds for its worker. On timeout, the server replies with the corresponding unavailable response and continues serving the next request. The worker can still fill the cache. A player that never requests that asset again may need a reload to see it. Audio reads are independent. NFS reads at EOF return success with zero bytes. Genuine read errors surface in network status.

Some players send waveform, on-air or VBR notifications during loading. Sending a generic menu reply could leave an unexpected transaction ahead of the next answer. Those messages receive no response. A missing VBR seek table uses the [fixed 1604-byte compatibility payload](https://github.com/chrisle/rbxport/blob/e69b807757a543d9ee61ea1779e6a9070057d23f/crates/rbl-link/src/blobs.rs). No seek positions or proprietary phrase tags are generated. Audio is served as stored, so codec and sample-rate support still depend on the target player.

## Cues and loops

The library snapshot reads CuePoints, SavedLoops and local performance metadata. Single-track sharing takes the deck state at confirmation. Restart sharing when safe to include subsequent edits. Negative pre-roll points are omitted. Up to ten memory entries are shared, with saved loops taking priority. Hot cue numbers retain their slots. The [legacy record format](https://github.com/chrisle/rbxport/blob/e69b807757a543d9ee61ea1779e6a9070057d23f/crates/rbl-dbserver/src/legacy_cues.rs) uses 150 Hz frames and an inclusive last loop frame. Extended records carry milliseconds and UTF-16LE names. The player decides whether to auto-load hot cues. The share remains read-only. Player edits and separate hot cue banks are declined using the corresponding cue response.

## Verification

Run the CMake target `BrockDJ_dj_link_tests` and its executable with loopback networking enabled. The DJ Link tests cover playback clock handover, missing positions, grid jumps, pause, stale status, post-load requests, artwork size selection, RGB and three-band section lengths and byte order, beatgrid timestamps, cached Show Control reads, later joins, revocation, reconnection, 32 KiB sequential reads through EOF, seeks and the [64,512-byte transfer ceiling](https://github.com/chrisle/rbxport/blob/e69b807/crates/rbl-nfs/src/vfs.rs#L33-L42). Large UDP replies require IP fragmentation on Ethernet. The emulator test used CDJ3K Emulator 0.5.0 on Linux. It confirmed reception of status and metadata including a 900-byte preview. In the reverse direction, a test harness using the native network code served a generated silent WAV. The emulator browsed TRACK, read audio over NFS and reported the matching track ID from source 17. This does not verify audible playback or direct remote load completion. Test laptop loading separately by checking source, track ID, actual audio reads and playback before relying on it. Physical CDJ-3000, XDJ-AZ, Engine hardware and other operating systems require separate checks.

Networking uses UDP 50000–50002 and 51337, TCP 12523 and a negotiated database port, and for sharing UDP 50111 and negotiated mount and NFS ports. Don't expose these services to the public internet.

For a repeatable scratch check, use a single track with a known transient and a mounted library. Verify the position readout does not switch permanently to ≈ after 30 seconds. Hold the platter for two seconds during play, scratch backwards over the transient, then release. Repeat while paused. The overview cursor and centered detail must move together, return to the same transient at the same time and hold still when stopped. A player that only supplies beats cannot report exact sub-beat jog motion.

In the Linux emulator check, the load request received a 0x1A reply. The matching track appeared over five seconds later, but the operator also loaded it manually. The reply alone is not proof of automatic loading. The display test used synthetic position updates for a paused deck at 10.0, 9.5 and 10.0 seconds. A full live scratch comparison against a physical player is pending.

The collection menu and paging requests were cross-checked against [rbxport](https://github.com/chrisle/rbxport/tree/e69b807/crates/rbl-dbserver). The new multi-track mode and detailed waveform require a separate hardware check. Protocol references include [Deep Symmetry](https://djl-analysis.deepsymmetry.org/djl-analysis/track_metadata.html), [libdjlink](https://github.com/key2/libdjlink), [vynull](https://github.com/vynulldev/vynull) and [StageLinQ](https://github.com/chrisle/StageLinq). The native Qt implementation requires no additional DJ software at runtime.
