# DDJ-FLX10 jog metadata and FX Part Select

PAGE uses the controller's existing hold action. BrockDJ supplies the current
overview for each deck through `0x39`. The HID writer reserves room for all
three ordered fragments in a single queue operation. The realtime platter
packets keep their existing priority.

The overview uses the MIDI pad router's current mode, Key Shift range, cue
slots and sampler bank. Mode and assignment changes are coalesced on the
controller thread with a 50 ms interval. Cue labels take precedence over a
formatted timestamp. The diagram describes the controller's PAGE hold action.
[FLX10 Serato hardware diagram](https://downloads.support.alphatheta.com/software_info/dj-controllers/DDJ-FLX10/DDJ-FLX10_HardwareDiagram_SeratoDJPro_E1.pdf#page=2)

## Evidence and open HID fields

| Report | Implemented behavior | Evidence status |
| --- | --- | --- |
| `0x39` | 128-byte reports, three 122-byte payload fragments, nine 32-byte records | Layout and Hot Cue style and flag examples are from the supplied excerpt. The mapping from BrockDJ's MIDI palette to jog styles is inferred. |
| `0x30` | Slot order 1–8, duration and cue times in minutes, seconds and LE16 milliseconds | All eight populated entry byte sequences match the excerpt. Empty loaded slots use zero and unloaded slots retain the pre-existing `FF` presence byte. The full capture is needed to verify the two empty states. |
| `0x27` | Levels 0–5 and cue code at bytes 18–19, cue-relative LE16 phase at 21–22 | Posted post-cue vectors support the five-step progression. Symmetric approach and the native arc rendering still need a physical comparison. |
| `0x27` static fields | Byte 3 baseline `80`, byte 15 baseline `01`, bytes 32–34 baseline `FF FF FF` | The loaded-deck variants `88`, `04` and `E9 25 00` can be tested independently. Their meanings remain open. |
| `0x2F` | LE16 count, followed by code and LE24 source milliseconds for each beat. Each 128-byte report carries 122 payload bytes. | The posted prefix and reported 523-entry, 18-fragment layout match the encoder. The role of code 01 and rendering on the FLX10 are open. |

Native grids come from the immutable TrackData marker snapshot, including
manual edits and variable tempo markers. Downbeats use code 00 and beats 2–4
use their bar positions. Unloaded decks send a one-fragment empty grid.
The owner thread detects marker replacements and retries after backpressure.
The HID writer sends complete, ordered transactions with realtime platter
reports still taking priority. PWV5 beat tint remains available while native
grid appearance is being verified.

The timed cue stream continues on the existing two native jog feeds. Cue,
pad and grid metadata are addressed to decks 1–4. The full multi-layer jog behavior
still needs hardware verification. Cue changes use the same fixed-size
snapshot as playback state, with no QObject access from the display writer.

## Virtual Deck Hot Cue proximity

The Setting Utility’s **Display HOT CUE INDICATOR** preference selects the native
Hot Cue display. Clearing it selects the Serato-style presentation. The
manual labels the Hot Cue indicator, digital marker and playback position as
separate elements. Serato describes the stripe changing by one fifth per
revolution on both sides of the cue.
[FLX10 manual, pp. 43–44 and 162](https://www.eprodance.cz/user/documents/related_files/Pioneer/FLX10/DDJ-FLX10_manual_EN.pdf#page=43)
[Serato Virtual Deck cue behaviour](https://support.serato.com/hc/en-us/articles/233435487-Visual-Aid-Cue-Point-Naming-Color-Status)

BrockDJ writes one shared data stream and leaves the preference to the
firmware. Each deck uses its nearest cue from the last successfully written
`0x30` table. There is a 40 ms selection margin for the previous cue and
slot-order tie-breaking. The HID writer clears pending `0x27` frames when
the cue table changes and rejects frames encoded against an older table.

Byte 18 uses `clamp(5 - floor((abs(delta) + 0.9) / 1.8), 0, 5)`. Byte 19
retains the cue code even at level zero. Bytes 21–22 use 2000 ticks per source
second with positive modulo 3600 relative to the selected cue. Decks without
cues use their track-relative phase. A cue table update preserves slot order.

The full PCAP and JSON fixtures were unavailable. The tests use the posted
transition vectors, exercise both sides of every boundary and compare phase
with circular tolerance. The reported capture-wide percentages have not been
reproduced locally.

## Sound Color routing

FX PART SELECT uses `96 1B`, `96 1C` and `96 1D` for Vocals, Drums and
Instrumentals. Instrumentals combines Melody and Bass. BrockDJ starts
with all three parts selected and uses the complete-mix Sound Color path.
FX PART reports set or clear just the named part. Repeated values are
idempotent. The matching LEDs follow the current mask through the normal
MIDI output, independently of the Beat FX LCD session. A physical FLX10
reported both values for each button. Holding DRUMS and releasing it
produced a single OFF report. The shifted notes remain reserved.
[FLX10 MIDI message list](https://www.pioneerdj.com/-/media/pioneerdj/software-info/controller/ddj-flx10/ddj-flx10_midi_message_list_e1.pdf#page=3)

With every part selected the deck uses its existing complete-mix Color FX path,
including the original mixer filter. When some parts are selected, the source
and positioned Keylock paths extract the selected, audible portions using the
same stem gains, sample positions and resampling taps as the mix. Each adds
only the difference between the processed and dry send. This preserves the
unselected audio and the separation residual. Contributions ramp over about
15 ms between partial selections. Selecting every part returns directly to
the existing full-mix path. Each audio callback uses one mask for all color
processing. Pending stems remain dry, and mask zero settles to dry after
the selection ramp. The two
playback paths keep independent DSP histories. The selected send is processed
before the downstream time stretcher in Keylock, and before deck trim and
EQ in the normal path.

Selective routing currently runs during normal playback, including Keylock
and reverse. The scratch resampler has a separate cached-window path and
passes the selected mix dry while scratching. The existing all-parts Sound
Color path still operates while scratching. Delay and space returns can
continue while the reader is advancing across unfinished sections. Source
tails can stop with the transport or when returning to the full-mix path.
Paused jog cueing also applies the deck's stem mutes. If a changed stem mix
cannot be rebuilt in the scratch cache yet, the old window is discarded and
the output fades rather than replaying previously audible parts.
Stem pad FX tails remain on their existing mix path. Beat FX still operate at
their existing post-mixer points and retain their original routing. ACTIVE
PART continues to control the stem gains independently.

## Jog tempo diagnostics

Jog diagnostics show the deck's configured tempo range beside the current
tempo offset and the offset read from the last transmitted `0x27` report.
The offset is encoded at bytes 16–17. The range shown by the FLX10 LCD is
a separate firmware value. Its encoding is still open. On the connected
FLX10 the displayed range stayed at ±8% when an isolated test changed byte 15
from `01` to the captured `04`. A capture from the same deck while the
original software visibly changes the displayed range can identify the
relevant field.
[AlphaTheta FLX10 manual, pp. 25–26 and 43–44](https://www.eprodance.cz/user/documents/related_files/Pioneer/FLX10/DDJ-FLX10_manual_EN.pdf#page=26)

## Vinyl, CDJ and Slip Reverse

The documented SHIFT + SLIP note `9n 17` changes the logical deck's Vinyl
state. It defaults to Vinyl on each deck and replies with the matching LED.
CDJ mode ignores the touch as a scratch trigger in both the MIDI producer and
owner dispatch. While playing, top and rim rotation bend pitch. Turning
either jog while paused enables a 75-frame-per-second cue monitor at the
stepped source position. The cache renderer applies new jog positions at the
next tapered frame boundary and keeps the audio in the regular mixer routing.
Playback, seeking, track changes and leaving CDJ mode clear the monitor.
The virtual performance platter uses the same deck mode.
[FLX10 MIDI message list, D3 and D22](https://www.pioneerdj.com/-/media/pioneerdj/software-info/controller/ddj-flx10/ddj-flx10_midi_message_list_e1.pdf#page=2)

Slip Reverse previously forced the deck into reverse, and the hidden cursor
always advanced forward. The transport now records direction, prior Slip
state and the hidden cursor for each deck. The audible transport changes to
the opposite direction while the hidden cursor follows the original
direction and applicable loop. Release restores the prior state and seeks
to that cursor. SHIFT + SLIP REVERSE keeps its separate permanent-reverse note.

Playing-to-scratch previously stopped the normal reader before arming the
scratch start. An audio callback could land between those operations.
BrockDJ now arms the scratch command first and joins the first direct
scratch block to the last normal sample. The Keylock pipeline leaves the
scratch rendering path alone. The motion estimator and platter calibration
are shared with the existing scratch tests. The change addresses the entry
handoff. A listening test is still needed for the reported scratch sound.

## Developer tools and acceptance

Open **Development Controls → FLX10 Beat FX** and expand **Jog display
diagnostics**. Inspect the active mode and its eight records, the cue slots and
testable `0x27` fields, queued and delivered grid counts, successful `0x39`
sends, the current FX mask and LED feedback. The trace logs FX PART input and
output. Manual mask presets allow testing with MIDI input out of the picture.
Pasting a complete `0x27` report applies its indicator bytes and display
flags to the live position stream. The **Hot Cue Indicator Test** can set a
fixed level, color and phase, sweep phase or simulate an approach and departure.
Change one static field per comparison. The preference selector labels the
exported snapshot and leaves the firmware preference untouched. The snapshot
includes the last successfully transmitted `0x27`, `0x30` and send time.
For metadata, paste one complete `0x30`
report or all three complete `0x39` fragments in wire order. Replay targets the
selected deck.
**Restore live jog** sends the current application state again.

Run the isolated startup test with an idle FLX10 attached. It checks a Hot Cue,
a pad-mode switch, all six levels with explicit phase values, an initial
two-fragment grid, a replacement 523-entry grid in 18 fragments, and the empty
grid on eject. The synthetic timing exercises the transfer and track lifecycle.

```sh
BROCKDJ_SMOKE_FLX10=1 BROCKDJ_FLX10_DIAGNOSTICS=1 build-tests/bin/BrockDJ --ci-startup-smoke-test
```

- [ ] Hold and release PAGE on both deck layers. Verify the mode, eight pad
  assignments, renamed cues, sampler bank and Key Shift page.
- [ ] Check cue positions and colors after adding, recoloring and deleting a
  cue. In the vendor utility enable the Hot Cue Indicator. Verify cue approaches,
  passes, loops, reverse, pause, scratch and seek.
- [ ] Load an analysed track and inspect the native grid before and after a
  downbeat edit. Check a device-imported variable grid, unload, and reconnect.
- [ ] Use a track with one Hot Cue at about 20 s and run from 5 to 35 s in
  Virtual Deck mode. With the utility preference off, check the stripe’s
  five stages and its 12 o’clock reference. With it on, separately check
  the outer cue arc while approaching, passing, seeking and scratching.
- [ ] If the native arc is missing, test byte 3, byte 15 and bytes 32–34
  separately from a live reset. Export a snapshot for each observation.
- [ ] Verify COLOR left, center and right, soloing and muting stems from ACTIVE
  PART, and the lack of processing on unselected parts. Repeat with Keylock,
  missing stems, a new track and while changing the effect mask.
- [ ] Compare the same slow, fast and reversing scratches during playback
  with and without Keylock, from pause, and inside a loop. Check the first grab
  and release on a real record-sounding source.
- [ ] Switch Vinyl/CDJ on all logical decks. Check top touch, both platter
  streams, rim pitch bend and paused frame monitoring. Verify Slip Reverse
  from both permanent directions.
- [ ] Reconnect and verify PAGE, cue and LED state, beat FX LCD, and smooth
  waveform and platter updates.

The full fixture JSON and USB capture were unavailable. Tests check the
posted beatgrid prefix, fragment headers and reassembly with synthetic
variable intervals. They also cover the broader cue scope, FX part edges,
CDJ frame output and Slip Reverse from both directions. The original Hot Cue
markers, PAGE overlay and Beat FX LCD were reported working on hardware.
The new grid and cue-ring rendering, physical FX PART feedback and scratch
sound need a FLX10 test.

To render WAV references from the synthetic pointer trajectories, set
`BROCKDJ_SCRATCH_REFERENCE_DIR` to an existing output directory and run
`BrockDJ_deck_audio_graph_tests` with `BROCKDJ_UI_SCRATCH_ONLY=1`.

The Linux build passed. The offscreen suite passed 69 of its 71 tests. The
GPU stem waveform test skipped the software renderer and passed separately
with Qt OpenGL. The MP0 failure in `analysis_lifetime` also occurred on the
previous FLX10 revision.

The Linux hardware smoke test passed on a USB-connected DDJ-FLX10. HID
delivered all six levels and their independent phase values, both grids,
the empty grid on eject, the Hot Cue report, and the HOT CUE and PAD FX
overviews. The session recorded zero HID write failures and timeouts. Visual
checks of the classic stripe, native arc and grid remain open.
