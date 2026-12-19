# USB library compatibility

[← Overview](../README.md) · [Installation](installation.md)

Playback loads use the existing export index and read the selected track's cue
and grid sidecars. Full cross-export validation runs before a metadata write,
not every time a track is opened. The overview waveform preloads decoded audio
at the drag target without moving the audible playhead before release.

BrockDJ can browse USB libraries exported by rekordbox™ using legacy DeviceSQL
and OneLibrary / Device Library Plus exports. This is an independent
compatibility feature, not a manufacturer certification or endorsement.

## Prepare → Drives

The **Drives** button stays at the bottom of the source rail. Expand a drive
and choose **Alle Tracks** or a playlist to browse it in the main table.
Drag the right edge to resize the column. Its width is saved. Hold the
eject control to disconnect.
On mixed drives the browser prefers rekordbox and indicates that Engine DJ
is also present. The USB reading setting applies to both formats.

Engine DJ support is experimental. The browser reads local audio, track
metadata and saved playlists in Engine Library/Database2/m.db. It follows
playlist links and excludes inherited entries and references to other
databases. An Engine playlist with children and its own tracks gets a
same-name child for the direct tracks. Engine metadata browsing is read-only. Performance blobs, artwork, prepared waveforms and older Database1
libraries are outside this reader's scope.

On a blank drive, choose **Library erstellen** to initialize a library
without a playlist. Alternatively, select a local playlist and choose **Playlist exportieren**
or use the playlist or track context menu. Choose **rekordbox** for both
OneLibrary and legacy exports or **Engine DJ** for schema 2.21.2. The Engine
writer copies audio, metadata, explicit beat positions, hot cues and slotted
loops. It does not prepare Engine waveform data. Check the drive on the
target player before performing. Neither export formats the drive.

On a compatible flat BrockDJ export, a new name adds a playlist. Exporting
the same name again replaces its ordered track membership. Files with matching
size and SHA-256 reuse the existing track and its device metadata. Removing
a song from a playlist leaves its audio available in **Alle Tracks**.
This is not a general merge tool for third-party or reorganized collections.

Both writers stage new media and indexes on the target, read back the lists
and check the original indexes for changes before publishing. Ejection is
blocked during export. If publication fails, BrockDJ attempts to restore the
original files. A power loss can interrupt a multi-file update. Keep a backup
and inspect any remaining `.brockdj-rb-export-*` directory before retrying.

## Settings

Open **Settings → USB**.

- **Read rekordbox™ and Engine DJ USB libraries** is enabled by default. Switch
  it off to stop export-library indexing and loading. Ordinary file browsing
  remains available, and an already loaded track can keep playing.
- **Allow writing to USB libraries** is disabled by default.
  Enable it explicitly, then reload USB tracks before editing them. Disabling
  reading also disables writing. Re-enabling reading does not enable writing.

In read-only mode, performance edits remain local to BrockDJ. Enabling USB
updates and reloading makes the device's cues authoritative; old local cue
overrides are not copied to the USB automatically.

## Preferred USB format

When both USB indexes are present, BrockDJ browses playlists and tracks from
OneLibrary first. Device Library is used when OneLibrary is missing or
unreadable. The device status identifies the index that was opened.
With rekordbox 7.3.0, both indexes appear as a single device in the browser.
The two formats remain on the stick and rekordbox synchronizes them.
[AlphaTheta's rekordbox 7.3.0 USB release note](https://rekordbox.com/en/2026/12/important-notice-rekordbox-ver-7-3-0-automatically-sync-the-libraries-on-your-usb-storage-devices/)

## Import from RB USB

Open the stick in **Library → Drives → Alle Tracks** and select **RB USB importieren**. Choose
a destination outside the source stick. BrockDJ creates a new import folder,
copies available audio into it and adds tracks and playlists to the local
collection. Imported playlists appear under **RB USB**. The report lists
skipped audio and unreadable analysis. Readable ANLZ cues, loops and beat
positions are copied into the collection. Exported waveform images and
phrase data remain part of the device playback workflow. Each import creates
a separate copy.

## Export a playlist directly to a player USB

Select a local playlist and choose **Sync → Playlist auf USB exportieren**.
For a single track, right-click it in the local library and choose **Track auf
USB exportieren**. BrockDJ creates a playlist containing that track on the stick.
Select rekordbox and choose a writable blank stick or compatible BrockDJ rekordbox export. BrockDJ copies the songs and
builds the legacy and OneLibrary indexes, beat grids, cues, loops, and waveforms.
Audio lives under `Contents/BrockDJ/`. Both indexes and the analysis sidecars
reference the same paths relative to the stick.
It reads both indexes back and checks the track paths and playlist order before
publishing the device library. Filesystem and audio format support also depends on the player model.

The direct exporter is built into BrockDJ on platforms with SQLCipher support.

## Export a local playlist through RB

Select a local playlist and choose **Sync → Playlist als RB XML exportieren**.
The XML references the current audio paths and carries the playlist order,
tempo nodes and supported cue and loop metadata. Import the XML on a machine
with access to those paths, then run USB Export in rekordbox to generate and
sync the native device indexes.
[XML import documentation](https://rekordbox.com/en/support/developer/)

## Exported analysis

Both Device Library and OneLibrary can reference tracks with phrase data in
their optional extended analysis files (`ANLZ*.EXT`). BrockDJ uses the exported
beatgrid to show the original section boundaries and labels below the overview
waveform. Select a section to seek to its start. USB tracks without usable
exported phrases have an empty phrase display. Phrase import only reads the
exported files.

The deck can also read scrolling waveforms from the exported analysis.
BrockDJ prefers three-band PWV7, then RGB PWV5, then monochrome PWV3,
using the export's 150 columns per second. It derives the overview from
that detail and sends it through the same waveform path as local tracks.
If the detail is missing, malformed or does not match the audio duration,
the deck uses the available PWAV overview and its standard waveform fallback.
[ANLZ waveform formats](https://djl-analysis.deepsymmetry.org/rekordbox-export-analysis/anlz.html)

## Restore a missing audio file

Right-click an affected track and choose **USB-Track reparieren**. The dialog
shows where Rekordbox expects the audio file on the stick. Enable USB writing
to run the repair.

**Automatisch reparieren** is selected by default. BrockDJ checks the audio
format, file size, title and artist. If tags are incomplete, it checks the
original basename and exported duration as well. If the automatic search
yields no unique match, switch to **Originaldatei manuell auswählen** and
choose the original. For manually selected files with missing tags, BrockDJ
validates the format, size and duration even if the basename changed.

Repair supports MP3, WAV, AIFF, FLAC, AAC or ALAC in M4A/MP4, and Ogg
Vorbis or Opus. Supported playback formats depend on the DJ player.

The repair copies the verified audio to the expected path so Rekordbox can
find it when it opens the USB export again. The original is kept and existing
destination files are protected. If an artist or album folder is missing,
repair recreates it under the existing `Contents` folder after verifying the
source audio. The USB volume must be mounted read-write.

## What can be saved

Supported exports can save hot cues, memory cues and saved loops, including
supported labels and colours. RGB colours are retained; a device's fixed colour
palette can display an approximation. Labels and colours require an existing
extended cue sidecar. Temporary transport cue positions and loop
arming remain local. A static beat grid can be shifted uniformly, preserving
its BPM, beat spacing and bar numbering. Its BPM can also be changed between
20 and 300, including half/double commands within that range. BPM edits retain
the first imported beat as the anchor and its bar phase, then regenerate a
constant grid through the track. Cue and loop audio positions stay fixed;
quantized loop-size hints are cleared so they cannot contradict those positions.

Dynamic grids cannot be shifted or have their analysed BPM edited. The grid
controls explain the restriction; the backend applies the same rules to
controller commands. Performance pitch/tempo controls remain available.

Cue edits change only cue-list sections. Grid shifts change only grid
timestamps. Static BPM edits also update matching BPM records in coexisting
legacy and OneLibrary indexes in the same transaction. Legacy edits patch the
existing BPM field; OneLibrary is updated in a private temporary copy and
integrity-checked before replacement. SQLite never opens the USB database for
writing and creates no database recovery sidecars on the medium.

Audio, artwork, waveform payloads, unrelated analysis sections, playlists and
other track metadata are preserved during in-place metadata editing. Direct
playlist export uses its own staging directory to build the device files.

Hold **Eject** in the Source or USB browser until the button fills. BrockDJ waits for queued saves and
fills the audio cache for tracks loaded from that device. A fully cached track
can keep playing after removal, and the deck shows a removal notice. Remove
the device when the operating system confirms safe removal. If the track
cannot fit in the cache, unload it and retry. A recording on the device must
be stopped before ejecting.

## Compatibility limits

Writing requires readable, supported analysis files and a track path contained
on the same device. Unsupported cue layouts, more than eight hot-cue slots,
more than 32 memory cues or eight saved loops, malformed sidecars and invalid
times are rejected rather than truncated. No missing waveform sidecar is
generated. BPM editing requires supported library indexes of at most 128 MB.
Unknown index structures, SQL triggers/generated columns and unsupported
extended-grid flags prevent BPM edits instead of being guessed at.

OneLibrary exports with authoritative cues in the database stay read-only,
because changing only analysis files would leave conflicting cue sources.
Coexisting legacy and OneLibrary indexes must agree about the analysis files.
An unreadable coexisting library also prevents editing.

Changes made by another program, another loaded deck's editing session or a
different mount invalidate the saved revision. Reload the affected track
instead of overwriting the newer metadata.

Automated coverage uses generated legacy/OneLibrary fixtures, file-byte
comparisons, worker/session tests, cancellation and recovery tests. It does
not establish compatibility with every exporter, filesystem or player firmware.
A round trip on actual exports and the intended hardware remains necessary
before treating this as a verified performance workflow.

## Interrupted saves

Before publishing replacements, BrockDJ stores original files and a manifest
under `PIONEER/.brockdj-usb-edit`. This includes the original library indexes
when BPM changes are requested. Updates use atomic file replacement without
an in-place-write fallback, verify the written bytes and synchronize directories
on Unix platforms. The journal remains available if a multi-file update is
interrupted; several files cannot be replaced as one filesystem operation.

BrockDJ blocks new library-track loads and metadata edits while an active
journal remains. Select the USB device in the library and use **Settings → USB →
Restore interrupted edit on selected USB** with writing enabled. Recovery
restores an incomplete update or finalizes an already committed one. It first
checks every file and backup, and refuses to overwrite newer external changes.
Reading a device never triggers recovery writes.

Successful completion retires the journal atomically before removing backups.
A `.done-*` backup directory can remain if cleanup was interrupted; it does not
represent an incomplete metadata update. Unplugging during a write, controller
firmware and storage hardware still require real-device validation.

## Names and references

rekordbox is a trademark or registered trademark of AlphaTheta Corporation.
BrockDJ is not affiliated with or endorsed by AlphaTheta Corporation or Pioneer
DJ. See [AlphaTheta's trademark notice](https://alphatheta.com/en/company/trademarks/).

Format references:
[ANLZ structure](https://djl-analysis.deepsymmetry.org/rekordbox-export-analysis/anlz.html),
[legacy BPM fields](https://djl-analysis.deepsymmetry.org/rekordbox-export-analysis/exports.html),
[extended grid layout](https://github.com/dylanljones/pyrekordbox/blob/master/pyrekordbox/anlz/structs.py)
and [OneLibrary observations](https://github.com/v1vendi/onelibrary/blob/master/spec/ONELIBRARY.md).
