# Features

[← Overview](../README.md) · [Installation](installation.md)

BrockDJ runs on Windows (x64 and ARM64), macOS (Intel and Apple Silicon), and Linux (x64 and ARM64). Windows support is under active
development and is not yet as stable as Linux or macOS.

### Decks and mixing

- Up to four decks with FLAC, WAV, OGG and MP3 playback
- Three-band EQ, filter, crossfader curve and A / THRU / B assignment
- Two Beat FX units with deck or master routing, LOW/MID/HIGH selection, Tap BPM and Touch FX
- Key lock via Signalsmith Stretch or Rubber Band
- Sync, Ableton Link, MIDI clock in/out and a LUFS meter on the master

### CDJ-style performance

- Hot cues, memory cues, saved loops and four local cue banks per track
- Beat loops from 1/4 to 32 beats, slip loops (rolls) while a pad is held
- Slip mode, momentary Slip Hot Cue, optional Smart Cue, adjustable deck quantize and Key Sync
- Beat Jump with Loop Move and momentary Gate Cue pads
- Emergency Loop uses the preceding four cached beats when recovery is possible. Development Controls includes a manual trigger.
- Vinyl-style scratching on the jog wheel and directly on the waveform

### Waveforms and analysis

- GPU-rendered scrolling and overview waveforms (RGB, EQ colour or 3-band)
- BPM, key and beat grid analysis in the background
- Phrase detection with song parts (Intro, Verse, Build, Drop, Breakdown,
  Outro) shown below the overview and in a phrase counter

### Library

- Collection, playlists, folder view and a play queue
- Library Mode shares Deck 1 with Performance. Drop a track onto the player
  to load it. Use the Hot Cues, Loop & Jump and Beatgrid tabs to prepare it.
  The player supports Quantize, elapsed or remaining time, direct BPM editing
  and beatgrid locking.
  Scrub the detail waveform, seek in the one-sided RGB overview or click a
  song section when phrase data is available. Drag the grip below the overview
  to change its height. Deck 1 plays through the configured master output
  at the master level and bypasses the DJ mixer.
- Switch between Compact and Large layouts in the Library toolbar. The Local
  and USB tiles switch sources. The collection menu creates playlists and opens
  playlist import and export. In a local playlist, the Playlist menu provides
  actions for that playlist.
- In the Compact table for the collection, playlists and USB tracks, click a
  column to sort, drag its header to reorder it or drag its edge to resize it.
  Use the Columns menu to show, hide or reset columns. The layout is saved.
  The Waveform column displays a one-sided RGB preview when cached analysis
  is available. Press and hold a position in the cell to preview it in
  headphones.
- Drag the edge of the source tree or inspector to resize it. The inspector
  follows the selected row and can load or preview that track. The status bar
  shows the visible track count and active analysis and stems progress.
- Right-click a local collection track to relink it to a playable replacement
  while preserving its playlist entries and cue points.
- Search syntax such as `bpm:120-128`, `artist:x` or `~key:8A` for
  harmonically compatible tracks
- [USB library compatibility](usb.md) with exports from rekordbox™ (legacy and OneLibrary); optional cue updates, static-grid shifts and static BPM edits, off by default
- Four saved Playlist Bank shortcuts for local and USB playlists
- **Auto DJ** (the circular **A DJ** button in the top bar) continues the current library view in the order
  shown when enabled, including its filters and sort direction. It starts at the
  selected row (or the first row), or continues after the track already playing
  if it appears in the list. Decks A/B use short transitions: 4–8 beats with
  usable beatgrids, or a short timed fade without them. A long detected outro
  can start the fade earlier; the next track enters in its intro after any
  detected leading silence. Without a suitable outro, the fade stays near the end. The next
  track starts at the outgoing tempo when BPMs can be matched within 20%,
  then eases back to its own BPM after the bass handoff, before the fade ends.
  The manual crossfader unlocks when Auto Play stops or finishes.
- Queue Automix, a tracklist of what was actually played and headphone preview
- **Crossfader FX** in Development Controls: Auto EQ or High-pass with adjustable
  intensity. Effects follow manual or queue Automix fades on A/B-assigned
  channels and bypass the Scratch curve, THRU channels and headphone PFL.
  The live per-deck readout shows the automatic low-frequency cut separately
  from the manual EQ.
- **Beatmatch guide** above the deck track details: the bar shows the local
  beat-phase offset against the other deck in the same row (A/B or C/D).
  Left means behind; right means ahead. Both tracks need a beatgrid and must
  be playing. The offset clears when either deck pauses or reaches track end.
- The scrolling waveform connects its top and bottom beat ticks with thin
  white lines. Bold white bar numbers sit at the bottom left of each
  labeled downbeat from bar one onward. Pickup and pre-roll ticks carry no bar number. Wide zoom spaces
  numbers by their actual screen positions, even on irregular grids.
  Close zoom adds lighter half-, quarter-, and
  eighth-beat ticks without changing the track's beatgrid. Zooming out prioritizes
  visible audio tiles and can immediately reuse cached detail at recent
  zoom levels. White lines mark the loop boundaries; a bright top strip
  spans the active loop and shows its length when there is room.
- At close zoom the scrolling waveform interpolates between measured
  envelopes instead of repeating wide steps. Deeper zoom uses a smooth,
  peak-bounded curve for the two contours and fades the fill. Wider views
  keep peak-preserving aggregation; missing analysis is not interpolated over.
- **Touch Cue** is next to the loaded deck's title and previews a held point on
  its overview in headphones. **Grid** is beside the memory cue buttons in the
  song sidebar. Touch Preview from the track list is unchanged.
- Rewind and scratching can move up to 32 seconds before the track. This
  preroll is silent, supports loops before or across the start, and hands off
  to the audio reader when playback reaches the file.

### Sampler and sequencer

- Four banks with eight slots each: one-shots, synced loops and loops
  captured from a deck, with a sample editor
- Step sequencer inspired by grooveboxes such as the Korg Electribe: up to 64
  steps per pattern, per-step velocity, swing, track mute/solo and pattern
  changes that wait for the running pattern to finish

### Live and hardware

- Set recording to 24-bit WAV with track markers
- Optional microphone input with gain, mute, talkover and independent Booth and recording sends. Select the mono input under Audio & Monitoring and choose Apply Audio.
- MIDI learn and controller mappings
- Pioneer DDJ-FLX10 integration, including the jog wheel displays
- Desktop layout and a compact all-in-one (AIO) layout for small screens

## Stems

Local separation into vocals, melody, bass and drums, with stem toggles and echo/braker FX pads,
waveform feedback and cached preanalysis for prepared tracks.
See the [stems guide](stems.md) for setup and usage.
