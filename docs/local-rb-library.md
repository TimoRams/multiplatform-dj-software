# Local RB Library

BrockDJ independently reads compatible local `master.db` libraries. Select
**Local RB Library** in **Sources**. A detected encrypted database appears as
a locked source; select it and enter its passphrase to start browsing. Collection and
ordinary playlists use the native external-source browser and deck controls.
When the database provides supported history sessions, the playlist tree also
shows a **History** folder. Each session preserves the order of plays.

Under **Settings → Library Sources**, leave the database location empty to
discover `~/Library/Pioneer/rekordbox/master.db`, or browse to another file.
Use **Rescan**, or right-click the source and choose **Refresh library**.
For an encrypted library, supply its SQLCipher passphrase using **Unlock**.
On Unix, **Remember on this computer** saves a successfully verified key
for this database path in BrockDJ's user config directory. The key file is
readable and writable only by its owner, but is not encrypted. **Forget
saved key** deletes the file without interrupting the current session.
If audio paths refer to a different machine,
provide a source path prefix and an absolute local replacement directory.

## Database and analysis support

The adapter understands the `djmdContent`, `djmdPlaylist` and `djmdSongPlaylist`
schema with their existing lookup tables. It supports plaintext SQLite and
the SQLCipher 4 profile when BrockDJ is built with SQLCipher. Discovery and
snapshot queries run on the existing external-library worker. Reads use
SQLite read-only mode with a bounded busy wait, not `immutable=1`; an active
WAL is included in the committed snapshot. BrockDJ does not change the
database, journal mode, or analysis files. SQLite may use its normal WAL
shared-memory coordination; a database that needs write recovery must be
recovered by its owning application.

The core track and playlist schema must be present. Missing optional columns
or metadata lookup tables do not prevent browsing. Track rows include title,
artist, album and album artist, genre, BPM, key,
duration, track number, rating, comment, label, release year, date added,
play count, original file location, filename format, bitrate, sample rate
and known palette colors when present. Recognized keys use Camelot notation.
Dates use Unix seconds; timestamps without an offset are interpreted as UTC.
Source IDs combine the resolved
database location with its original track IDs. The adapter does not copy audio.

Local analysis paths are relative to the database's `share` folder. On deck
load the existing ANLZ reader converts supported Hot Cues, Memory Cues, loops,
beat markers and supported phrase/waveform sections from DAT/EXT/2EX
sidecars. A missing DAT does not hide usable EXT or 2EX siblings. Missing or
unsupported analysis falls back to BrockDJ's existing pipeline. The same
renderer, audio loader, preview and STEM engine are used.

## Compatibility boundaries

The schema, SQLCipher profile and sidecar location were checked against
[upstream source at `243aa6bd`](https://github.com/chrisle/rbxport/tree/243aa6bd1b1ae8efc9666aeacc52662b6e2c5f13/crates/rbl-db).
No upstream code, credentials, binaries or branding are bundled. RBXport
declares GPL-2.0-or-later; no Rust ABI, Python runtime or external service is
introduced. BrockDJ reuses its existing SQLCipher integration (SQLCipher
Community Edition is BSD-licensed).

Initial discovery targets Linux. Smart playlists, database-only
cues, cloud-specific path resolution, additional cipher
profiles and multiple simultaneous local databases are not supported. The
passphrase must be supplied for each session unless remembered. The source refreshes a worker
snapshot after debounced database/WAL notifications, or after a polling check,
and does not rebuild the UI on identical results. A separate worker handles
database queries, filtering and sorting so those jobs cannot queue ahead of
deck analysis. Stale search results are discarded. Temporary
database locks preserve the previous snapshot and are retried while automatic
refresh is enabled. The Qt model keeps a compact row index, supplies metadata
only for requested rows, and emits row updates instead of a reset when the
visible IDs stay in the same order. Artwork thumbnails load asynchronously from
contained `share` paths, with bounded image sizes and no startup artwork
scan. Database snapshots index track metadata and query aggregate playlist
counts. Ordered membership is read only when a playlist or history session
is opened, and only the most recently used membership is cached between
refreshes. Collection search still uses the in-memory track index rather
than SQL paging.

The encrypted fixture benchmarks can be run with:

```sh
BROCKDJ_LOCAL_RB_BENCHMARK=1 ctest --test-dir build-tests -V -R '^rekordbox_read_only$'
```

The fixture reports adapter snapshot, browser sort/publication, search and
first playlist-open latency separately. It does not measure rendered frame timings. It verifies
a committed WAL snapshot, unchanged database/WAL bytes, reload after atomic
database replacement, identity, path mapping, native navigation and the deck
request's cue, loop and beatgrid payload.
