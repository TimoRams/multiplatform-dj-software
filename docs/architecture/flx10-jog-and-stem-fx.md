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
| `0x27` | Fixed cue snapshot and cue state and code at bytes 18–19 | The current policy reproduces the five supplied frames. It chooses the nearest cue in a 100 ms vicinity or the last crossed cue within one second, accounting for reverse playback. Those thresholds and the state meanings are provisional. |
| `0x27` byte 3 | Existing `80` in normal use with optional `88` for diagnostics | Function of bit `08` is unconfirmed. |
| `0x2F` | Existing short report | The proposed beatgrid format requires full captures and paced hardware testing. |

The timed cue stream continues on the existing two native jog feeds. Cue and
pad metadata are addressed to decks 1–4. The full multi-layer jog behavior
still needs hardware verification. Cue changes use the same fixed-size
snapshot as playback state, with no QObject access from the display writer.

## Sound Color routing

FX PART SELECT uses `96 1B`, `96 1C` and `96 1D` for Vocals, Drums and
Instrumentals. Instrumentals combines Melody and Bass. A press changes the
shared Sound Color send mask and the matching LEDs show selection. The
shifted notes are reserved until their behavior is verified.
[FLX10 MIDI message list](https://www.pioneerdj.com/-/media/pioneerdj/software-info/controller/ddj-flx10/ddj-flx10_midi_message_list_e1.pdf#page=3)

With every part selected the deck uses its existing complete-mix Color FX path,
including the original mixer filter. When some parts are selected, the source
and positioned Keylock paths extract the selected, audible portions using the
same stem gains, sample positions and resampling taps as the mix. Each adds
only the difference between the processed and dry send. This preserves the
unselected audio and the separation residual. Contributions ramp over about
15 ms between partial selections. Selecting every part returns directly to
the existing full-mix path. Pending stems remain dry. The two
playback paths keep independent DSP histories. The selected send is processed
before the downstream time stretcher in Keylock, and before deck trim and
EQ in the normal path.

Selective routing currently runs during normal playback, including Keylock
and reverse. The scratch resampler has a separate cached-window path and
passes the selected mix dry while scratching. The existing all-parts Sound
Color path still operates while scratching. Delay and space returns can
continue while the reader is advancing across unfinished sections. Source
tails can stop with the transport or when returning to the full-mix path.
Stem pad FX tails remain on their existing mix path. Beat FX still operate at
their existing post-mixer points and retain their original routing. ACTIVE
PART continues to control the stem gains independently.

## Developer tools and acceptance

Open **Development Controls → FLX10 Beat FX** and expand **Jog display
diagnostics**. Inspect the active mode and its eight records, the cue slots and
testable `0x27` fields, successful `0x39` sends, the current FX mask and LED
feedback. To replay a fixture, paste one complete `0x30` report or all three
complete `0x39` fragments in wire order. Replay targets the selected deck.
**Restore live jog** sends the current application state again.

Run the isolated startup test with an idle FLX10 attached to exercise the HID
transport with a synthetic track, a Hot Cue and a pad-mode switch.

```sh
BROCKDJ_SMOKE_FLX10=1 BROCKDJ_FLX10_DIAGNOSTICS=1 build-tests/bin/BrockDJ --ci-startup-smoke-test
```

- [ ] Hold and release PAGE on both deck layers. Verify the mode, eight pad
  assignments, renamed cues, sampler bank and Key Shift page.
- [ ] Check cue positions and colors after adding, recoloring and deleting a
  cue. In the vendor utility enable the Hot Cue Indicator. Verify cue approaches,
  passes, loops, reverse, pause, scratch and seek.
- [ ] Compare the two observed `0x27` flag values using diagnostics and record
  whether the countdown or ring changes.
- [ ] Verify COLOR left, center and right, soloing and muting stems from ACTIVE
  PART, and the lack of processing on unselected parts. Repeat with Keylock,
  missing stems, a new track and while changing the effect mask.
- [ ] Reconnect and verify PAGE, cue and LED state, beat FX LCD, and smooth
  waveform and platter updates.

The full fixture JSON and USB capture were unavailable. Automated tests use
the posted byte vectors and synthetic audio. The connected `2b73:0041` unit
advertised MIDI interface 4 (`03` OUT, `82` IN) and HID interface 5
(`05` OUT, `84` IN). The Linux hardware smoke test transferred the cue data
and all three fragments for HOT CUE and PAD FX without a USB write error.
PAGE, the cue ring and physical control feedback still need a hands-on test.

The Linux software suite passed 69 of 71 tests. The GPU stem waveform test
skipped the software renderer and passed separately with Qt OpenGL. The
existing `analysis_lifetime` MP0 failure also reproduced separately outside
the sandbox.
