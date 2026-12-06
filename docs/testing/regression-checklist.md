# Regression Checklist

Use this checklist after changes to realtime audio, threading, cache, device
routing, deck transport, analysis, QML shell, controller integration, or
lifecycle code. Record date, platform, audio backend/device, sample rate,
buffer size, build type, and pass/fail notes.

For the AIO design contract, display profiles and reproducible component captures,
see [AIO interface](../design/aio-interface.md).

## Automated baseline

Run the repository entry points:

```bash
cmake -S . -B build-tests -DBUILD_TESTING=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

The complete CTest suite covers the following relevant focused groups:

| Area | Tests |
| --- | --- |
| UI/QML | `ui_scale`, `waveform_zoom`, `ui_layout`, `qml_component`, `waveform_render_stability` |
| Mixer/audio graph | `smoke`, `mixer_dsp`, `deck_audio_graph`, `master_bus` (mixed zero crossings remain unmodified; real silence still fades), `audio_routing_contract` |
| Transport/sync | `deck_transport`, `sync_coordinator`, `control_clock`, `render_pressure_policy`, `cue_loop_controller` |
| Cache/stretch | `audio_page_cache` (deferred/synchronous reader retirement), `scratch_cache` (including 192/48 kHz aliasing), `scratch_motion` (trajectory/spectrum/release), `cached_playback`, `time_stretch` (paused bypass, both backends, toggle continuity, delayed-worker catch-up, rapid backend/track changes, no callback seeds) |
| Analysis/waveform | `analysis_lifetime`, `analysis_snapshot`, `library_analysis_manager`, `progressive_waveform_publication`, `waveform_motion`, `waveform_line_*` |
| Devices/controllers | `audio_device_service`, `alsa_midi_line_parser`, `midi_14bit_accumulator`, `flx10_jog_routing`, `flx10_display_protocol`, `parameter_store` |
| Workers/lifecycle | `startup_close_smoke`, `startup_early_close_smoke` (full application builds), `posix_signal_handler`, `audio_thread_scheduling`, `database_worker`, `media_io_scheduler`, `track_loader`, `dj_engine_api_contract` |

The startup smokes use isolated temporary settings/database directories and a
real Qt Quick Software-rendered root. They do not open audio/MIDI devices or
automatically discover storage. Normal startup closes through the QML close
policy after readiness; early close verifies partial-runtime cleanup. The
package's `--ci-smoke-test` runs both paths in subprocesses, as well as its
resource/FX/SQLite checks. The FX preflight dispatches controller commands through
a hardware-disabled MIDI manager: cold-start ON without prior UI activation,
OFF/re-engage with a changed knob depth, zero UI depth, Master routing and UI OFF.
It also exercises every Reverb BEAT percentage step in both directions,
endpoint clamping and independence from LEVEL/DEPTH and ON/OFF.
Tests-only builds omit these application-dependent
CTest entries.

`deck_transport` checks matched output-BPM phase at slower, unity and faster
rates using Direct, Signalsmith and Rubber Band, unequal control-tick delivery,
varying audio-block sizes, seeks, pause and reverse. It also overlaps audio
rendering with control-side tempo/direction changes and coherent display reads.
`waveform_motion` checks the production presentation snapshot and timeline
scale over a minute of unequal source-BPM playback: matched effective BPM must
retain phase and equal beat spacing; a manual offset must remain unchanged.
For a visual hardware check, align two correct grids, match their exact BPM,
then observe with Keylock off/on and different original track BPM. Do not
accept periodic relative rocking or a display-only pull into alignment.

`qml_component` combines source contracts with runtime checks of the shared
slider (mouse/touch travel, inverted vertical range, disable/cancel and
context-unbinding teardown) and the production Library deck-selection and
Settings audio-role action bodies with observable test sinks. It also creates
the production audio-role delegates and their Repeater with real ComboBoxes.
Role coverage includes None, independent channel pairs, pending selections,
stale combo indexes and incomplete/complete device enumeration. These do not
replace physical touchscreen or full-window visual/focus checks. On Linux,
`alsa_midi_line_parser` also checks native input/output port parsing without
opening hardware ports.

Inline-panel coverage creates the production performance, enlarged-waveform and
FX bar hosts with observable deck/FX sinks and a rendering stub. It checks
separate quick/FX instances, eject gating, beat-jump/grid actions, editor width,
and real selector mouse/keyboard/Escape behavior. Reverb coverage checks
percentage selection/readout without changing beat
division, and recreates the performance host to verify both open and closed
FX panel restoration. Animation checks wait for
observed state rather than assuming one event-loop pass completes a transition.
It does not replace the real scene-graph or hardware rendering tests.

Crossfader inline coverage restores non-default assignments, curve and position,
then mirrors hardware-side state changes without sending stale UI values back.
For hardware acceptance, check each FLX10 channel in A, THRU and B at both
crossfader endpoints; THRU must remain audible at either end. Close the
development controls, change assignments/position on hardware, restart, and
check the restored audio routing before opening the controls. Also check
curve/sharpness retention and quitting immediately after a change.

FLX10 rim nudging preserves isolated/fractional ticks and uses event-time tick
density to build a stronger temporary bend during faster rotation, capped at
6%. An isolated tick starts at 0.2%, holds for 20 ms and decays with a 40 ms
time constant (roughly 0.12 ms of source displacement per tick); closely
spaced same-direction ticks add acceleration. Reversal starts at the fine
scale, without inheriting the previous direction's acceleration.
Check slow turns, fast turns, immediate reversal and return to base speed
after release with and without keylock. `deck_transport` covers this response
and decay numerically. Display acceptance must include uncached tracks before
analysis completes, reanalysis, rapid replacement/eject and reconnect; queued
and HID-delivered messages alone do not verify the physical LCD.

For live track changes, keep Deck A audible while repeatedly loading uncached
tracks on Deck B, including from USB. Start a replacement while Deck B is
still analysing, then immediately replace it again or eject it. Deck A must
not drop audio or freeze its jog display. Only the installed track may receive
new analysis results. A failed or load-locked replacement must leave the
previous waveform in place. `analysis_lifetime` holds an old analysis worker
open to verify that queuing its replacement does not wait for it.

Beat FX acceptance starts from a fresh application without touching the FX UI:
select a channel/effect, move LEVEL/DEPTH, then engage once. Repeat after
disengaging, at zero depth, and after moving the UI mix back to zero.
At zero, ON must keep the amount at zero; a fine nonzero knob setting must also
survive OFF/ON unchanged, with no automatic jump to 50%.
Check channel-to-Master switching, UI/hardware disengage and current BPM
timing on dynamic imports. The separate hardware Beat FX LCD is not currently
host-updated: its effect/tempo readout is not proof of the software FX state.

FLX10 transport/Color acceptance: check the TEMPO RESET/RANGE lamp near zero
(+/-0.05%), and verify it extinguishes outside that band. SHIFT + SLIP REVERSE
must toggle reverse until pressed again without a slip return; unshifted
SLIP REVERSE must still restore the previous direction and Slip state on release.
Sound Color starts unselected with all mode LEDs off. Turn the Color knobs:
no effect is applied until a mode is selected. Select Filter, switch to Noise,
then deselect Noise; no previous filter may remain. Repeat for all four decks
and check UI/hardware mode selection agrees.
Each hardware ON (`96 nn 7F`) must select on the first report and OFF
(`96 nn 00`) must deselect immediately, not require a second press.
Repeated ON must not toggle off; an old mode's OFF following a new mode's ON
must not clear the new selection.

With deck Reverb/Echo active and a track still playing, close the channel fader:
both dry and wet outputs must reach silence after the 20 ms smoothing ramp.
Reopening must restore the effect without resetting its state. PFL remains
pre-fader; Master-target FX can still decay on the master bus independently.
`mixer_dsp` checks this for all five deck tail-effect types.
Crossfader A/B endpoints must also silence the assigned deck's wet return;
THRU must preserve it at either endpoint. `master_bus` checks dry and wet-only
signals on all four channels with every crossfader curve, including returns
without a dry program buffer.
`time_stretch` checks repeated short/long pauses with both keylock backends,
requiring re-engagement without replaying paused silence (512-sample tone RMS
windows >= 0.04 after the initial transition).

The performance sidebar regression resizes already-created panels through
180/240/320/420 px and large heights at 800/1280/1920 px widths, down and up again.
It checks actual row/text bounds and overlaps, A/B waveform alignment, vertical
action reachability, and native clicks on the bottom quantize/grid-lock/FX actions.
Short panes scroll independently; no small-font or minimum-window-height workaround
is needed. The waveform minimum never exceeds the available preferred height.

Frosted sidebar captures contain only the waveform backing layer, never their
own text, controls or blur output. Captures are pane-cropped, quarter-resolution
and capped at 128x256 pixels each. One capture plus one intermediate plus one
final render pass uses two five-tap GPU blur passes; the two offscreen textures
are bounded (256 KiB RGBA per pane, excluding backend alignment/overheads).
Updates follow dirty scene-graph frames without a separate clock. Closed/hidden
panels, background operation and non-normal render-pressure tiers unload all
capture/effect objects. Software rendering uses a readable flat tint instead.
Check macOS/Metal and Linux GPU rendering manually for frosted translucency,
sharp controls and square edges; this is not refractive/liquid-glass styling.
Where a GPU backend is available, run the same harness with
`QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=rhi QSG_RHI_BACKEND=opengl
build-tests/BrockDJ_qml_component_tests`. Its RHI-only framebuffer probe checks
that the backdrop blurs a stripe pattern while the captured backing stays sharp.

The exit prompt uses the shared backdrop capture on `mainLayout` alone (never
the app root or overlay controls). Its blur intermediate is capped at 512x512;
the source uses up to 4x supersampling (at most native resolution or 1024x1024), requests 4x MSAA where
supported, and uses mipmapped filtering to suppress moving fine-line aliasing.
The modal filter uses two normalized 25-tap Gaussian passes over neighboring
capture texels, with a 28-logical-pixel radius converted per axis. It must not
enlarge the spacing of the sidebar's five-tap filter: that produces displaced
copies of thin lines/text rather than a continuous blur. The sidebar's existing
five-tap filter and texture limits are unchanged.
Textures are updated live while the prompt stays open, resized/recreated as needed and
detached before shutdown teardown. Software rendering, background operation and
render pressure retain the readable flat fallback. The RHI harness verifies real
stripe blur, monotonically fading horizontal/vertical thin-line responses
(no ghost contours), spatial/temporal stability of moving one-pixel stripes,
live content updates, resize/reopen refresh and capture destruction.

`control_clock` and the production-header QML harness exercise sustained 60 Hz
GUI delivery against the 250 Hz clock: every base tick is severely late, but
coalesced 30 Hz meter and 20 Hz beat/Link publications must still run. A long
pause publishes current values once, not a catch-up backlog. Expensive visual
groups still skip late ticks and background mode still suppresses meters.
Also check master VU silence recovery and bar/beat changes after seek, play/pause,
track load/eject and returning from the background during audio playback.

The compact AIO bottom bar uses the shared buttons and native deck transport.
`qml_component` covers per-deck play/pause, current beat-jump ranges, held CUE
release when hidden, unloaded-deck disabling and persisted menu visibility.
On a touchscreen, also check CUE hold/release and cancellation, both deck halves
at the smallest supported window size, and hamburger toggle restoration.

After exclusive QML components move into their hosts, also check startup,
welcome/recovery notification and exit/manual-backup overlays, global shortcuts
while editing text, the platter's scratch release/cancellation, and development
crossfader assignments in two/four-deck mode. Local components must retain
independent state, stacking and engine bindings. Momentary CUE in both transport
surfaces must release the original deck on hide, cancellation and teardown.

The centralized `src/CMakeLists.txt` must configure both the full application
and tests-only mode. Its controller resource keeps the existing QRC alias.
`sync_coordinator` and `deck_transport` cover the shared neutral `DeckSync.*`
module; `rekordbox_read_only` covers the combined source/identity readers.

After domain-module merges, rebuild the affected tests before running them.
`parameter_store` must still distinguish duplicate UI values from repeated MIDI
events. Master and cue buses retain separate limiter/gain state despite sharing
`AudioBusMixer.*`; scratch simulation and coherent input snapshots retain their
separate contracts in `ScratchInput.h`. The package smoke also checks the stable
built-in controller mapping resource alias and the real FX manager's QObject
properties, signal de-duplication, independent units and explicit enable semantics.
`media_io_scheduler` also exercises deck/library publication through the engine-
owned cover provider, revision URLs, image scaling and cache invalidation.

Callback-related changes must also confirm that `AudioEngineRealtimeStats`,
`DeckAudioPipeline::RealtimeStats`, `PlaybackCacheStats`, `ScratchCacheStats`,
`TimeStretchRealtimeStats`, and `DeckChannelProcessor::RealtimeStats` retain
zero violation counters.

`deck_audio_graph` includes a concurrent callback versus 200-generation
install/clear stress. For lifetime-boundary changes, also run that target under
ThreadSanitizer where the platform toolchain supports it.

## Manual core scenarios

### Raspberry Pi 4/5 ARM64 acceptance

A native ARM64 CI build proves compilation and automated behavior on its runner,
not realtime performance on a Raspberry Pi or compatibility with every Pi OS.
Run this matrix separately on Pi 4 and Pi 5 with a supported 64-bit OS and
compiler/Qt combination. Record OS version, Qt version, graphics API, display
resolution/refresh/DPR, cooling, power supply, storage, audio device/backend,
sample rate, buffer size, and build revision.

- Establish an idle baseline, then play two decks while loading and analyzing
  another track. Include compressed files on the intended storage device.
- Exercise forward/reverse scratch, release momentum, CUE holds, beat jumps,
  loops, keylock and FX while waveform rendering is visible.
- Repeat at 128, 256 and 512 samples at 48 kHz; report unsupported or unstable
  profiles explicitly instead of treating a larger working buffer as proof
  that every profile works.
- Record XRuns, callback duration against `bufferSize / sampleRate`, realtime
  violation counters, cache starvation, RSS, render/control-clock pressure,
  temperature and CPU throttling throughout sustained playback.
- Compare the same workload and settings before/after an optimization. Keep
  analysis and raster work limits enabled; do not trade callback safety for a
  higher benchmark score.
- Test the default ARM graphics selection and explicit OpenGL/Vulkan where
  supported. Repeat startup/close during track loading and analysis, and check
  audio-device disconnection/reconnection and physical MIDI/touch input.
- Launch the extracted shipping package without developer Qt/library paths.
  Check the oldest OS intended for that artifact: Ubuntu-built ARM binaries
  do not establish Raspberry Pi OS Bookworm ABI compatibility.

Keep hardware acceptance marked **unverified** until these measurements exist.
No file-count reduction or offscreen smoke replaces this matrix.

### Consolidated UI interactions

- Open both performance quick panels, grid editing and Beat FX, plus the
  development FX bar. Check independent A/B targets and both FX units,
  grid lock/nudge/close, occupied editor width and parameter-popup focus.
  Loading `main.qml` alone does not exercise these inline components.
- Drag deck tempo and mixer sliders with a mouse and a touchscreen. Direction,
  relative travel and double-click reset must match the previous controls.
  Touch must not hide or reposition the mouse cursor.
- Disable or close a surface during a mouse drag. The cursor must return;
  cancellation must not teleport it.
- In desktop and AIO settings, change Master, Headphones and Booth devices and
  channel pairs; cancel and reopen, then apply and reopen. Pending selections
  must not silently become active; None and backend/device changes remain coherent.
- Toggle header view options and open/close lazy settings/mapping windows.
  Check appearance, popup parents, focus and Escape.
- Load local and USB/Rekordbox selections onto all four decks by keyboard,
  MIDI and AIO actions. Confirm modifier priority and USB navigation outside
  the track list; USB rows must not expose local favorite/crate/queue mutations.

### Multi-deck loading and replacement

- Load four local tracks with different lengths, sample rates, and analysis
  states, first sequentially and then rapidly across A/B/C/D.
- Replace A with B/C/D while loading and while analysis is active.
- Repeat with a long compressed file on slow/removable storage. Replacing the
  track must remain responsive while an in-flight decoder finishes; explicit
  eject must wait until the backing file handle is actually closed.
- Verify that only the newest generation publishes metadata, cover, waveform,
  cues, beatgrid, and audio; UI remains responsive and shutdown joins workers.

### Rekordbox ANLZ previews and repeated loads

`rekordbox_read_only` includes synthetic PWAV bit decoding, skipped large unknown
sections, malformed optional previews, corrupt companion fallback, sidecar
containment, cache reuse and invalidation (including same-size rewrites with
restored mtime), remount identity and cache budget checks. `track_loader` checks
that a supplied overview is published without claiming a full-resolution cache.

The ANLZ reader seeks over unsupported sections instead of loading entire
DAT/EXT/2EX files. Documented **PWAV** columns supply a neutral monochrome
full-track overview; the low five bits are amplitude, the upper three are
display intensity. Scrolling PWV7, PWV5 and PWV3 are tested in preference
order across companion files. `track_loader` checks that the exported
150 Hz geometry enters the renderer without being stored as PCM analysis.
Tiny PWV2, RGB PWV4 and three-band PWV6 previews are currently skipped.
Rapid USB requests on one deck must publish only the newest result.
Format references: [ANLZ sections](https://djl-analysis.deepsymmetry.org/rekordbox-export-analysis/anlz.html)
and [preview bit layout](https://github.com/Deep-Symmetry/beat-link/blob/master/src/main/java/org/deepsymmetry/beatlink/data/WaveformPreview.java).

Parsed analysis uses a worker-owned **16 MiB LRU RAM cache**, not files on the
stick. Entries include every companion's presence, canonical path, size,
modification/change timestamps and, on macOS/Linux, device/inode and nanosecond
timestamps. New source-index identities cannot reuse an ejected source's entries;
expired sources are purged on the next cache request and all RAM is released at
worker shutdown. There is no cross-launch parsed-analysis cache.

- Load a real exported USB track without an existing BrockDJ waveform cache.
  Confirm a complete overview appears while full-resolution own analysis fills
  scrolling detail. Compare its shape and beginning/end against rekordbox.
- Repeat on the same/another deck; verify consistent cues/grid/overview and
  measure cold versus repeated load time on the intended USB medium.
- Check missing PWAV, corrupt EXT/2EX and unsupported waveform formats: audio
  still loads and the own waveform replaces the missing preview safely.
- Re-export changed analysis, add/remove companions, then eject/remount a stick
  at the same path. No old preview/grid may survive a new source identity.
- Confirm no database, ANLZ, journal, waveform cache or other files are written
  to the stick. Keep native-like timing and real-export compatibility marked
  **hardware-unverified** until measurements on that export/device exist.

### Four-deck playback

- Play all four decks with open faders and the crossfader centered.
- Exercise mono/stereo tracks and 44.1/48/96 kHz device rates.
- Verify finite output, plausible pre-/post-fader meters, no dropouts, and
  stable transport/waveform motion.

### Buffer-size matrix

- Test device buffers 64, 128, 256, 512, 1024, 2048, and any larger size the
  backend exposes.
- At each size, play at least two decks, switch keylock, scratch, seek, loop,
  reverse, and change FX.
- Verify that blocks above 2048 are chunked without silence or buffer growth.

### Keylock and tempo

- `time_stretch` measures Signalsmith at 0.8x, 0.9x, 1.0x, 1.1x and 1.2x,
  then returns to 0.8x on the same running pipeline. At 44.1/48/96 kHz it checks
  55/220/1000/10000 Hz tones, level error below 0.5 dB, tone-fit residual energy
  below -40 dB, pitch error below 25 cents for deep bass and 10 cents otherwise,
  and stereo polarity/balance. These are regression bounds, not audibility
  thresholds. `BROCKDJ_TIME_STRETCH_BENCHMARK=1` prints the measurements and
  callback/seed timings. Key Shift toggles also exercise unchanged pitch factors.
- Compare real drum-heavy, vocal, bass and sustained/polyphonic tracks at -20%,
  -10%, unity, +10% and +20% against a trusted offline stretch, with matched
  loudness. Listen for bass detuning, kick/hi-hat smearing, vocal warble, stereo
  image movement and clicks during slow/fast tempo sweeps. Repeat with manual
  Key Shift and in a two-/four-deck session at 64/128/512-sample buffers.
  The 120 ms/eight-hop configuration intentionally trades latency (about 135 ms
  at 44.1/48/96 kHz) for quality; check cueing and scratch-release behaviour too.
- Enable keylock on two to four decks and make large positive/negative tempo
  changes, including rapid backend or keylock toggles.
- Verify finite audio, plausible reported latency, bounded transition time,
  and no hard click or long dropout when a prepared pipeline activates.
- Keylock is a per-block routing decision, not part of the pipeline identity:
  toggling it, entering or leaving scratch, and loading a track must never
  rebuild a stretch pipeline, so none of them may stall or shift pitch.
- Toggle keylock, release a scratch, and load-then-play a track at every buffer
  size. With `BROCKDJ_AUDIO_DIAGNOSTICS=1`, `keylockSeedsInCallback` should stay
  at zero on small buffers; if it rises, the seed is landing in the callback and
  transitions will crackle.
- Pause loaded keylocked decks while other decks play/scratch. Paused decks must
  report zero active keylock latency/processing and resume through a bounded
  seed transition without a dropout.
- Spam play/pause/play on a keylocked deck as fast as possible. Verify no
  digital crackle/artifact on resume — `TimeStretchProcessor::setInputPlaybackActive`
  and `RenderModeRouter::setNormalPlaybackEnabled` must flip on the same audio
  callback (both are set from `DeckAudioPipeline::Impl::consumeCommands()`); if
  either is ever called from the control thread ahead of the other, the
  stretcher seeds itself from a block `RenderModeRouter` is still rendering as
  silence.

### Scratch and cache recovery

- On the FLX10, audition slow forward/reverse drags, baby scratches, scribbles,
  chirps, rapid zero crossings, full-force 8x forward/reverse throws, fast
  backspin release, immediate re-grab, pre-roll, track start, loop wrap, paused
  scratch, and release into both playing and paused transport.
- Repeat at 128, 256, and 512 samples with 44.1/48/96 kHz devices and
  44.1/48/96/192 kHz tracks. Use bright transients and sustained high-frequency
  material so turn clicks, pitch stairs, and fold-back are not masked.
- Repeat while analysis runs, two/four decks play, keylock is active, and a
  track loads on another deck.
- Verify immediate visual response, plausible playhead, faded cache starvation
  rather than a callback stall, and zero callback disk/decoder counters.
- Record level-matched output for comparison with the chosen Serato/Rekordbox
  setup. Judge attack, turn point, fast-rate bandwidth, release tail, position
  feel, and latency separately; a generic "sounds better" result is not enough
  to tune estimator or DSP constants.
- With `BROCKDJ_AUDIO_DIAGNOSTICS=1`, confirm whether a click coincides with
  `scratchStarvation`, `scratchDropped`, or `hardwareXruns` growth before
  changing DSP or handoff behavior.
- Use `docs/architecture/scratch-engine-quality.md` as the implementation and
  measurement reference; update it whenever a scratch constant or owner moves.
- On-screen mouse-drag scratch (the waveform's `scrubArea`, no jog hardware
  required): drag slowly, drag fast, drag and hold still before releasing, and
  release mid-motion at both slow and fast speed, on a playing and a paused
  deck. The platter must never audibly reverse for an instant at the moment of
  release, and must not visibly/audibly jitter back-and-forth mid-drag. This
  exercises `ScratchController::submitHandDelta`'s delta/dt estimator, which
  has no measured rate to fall back on for mouse input — see the dt-floor
  note in `scratch-engine-quality.md`'s "Release and handoff" section.

### FX and mixer controls

- Rapidly change effect types, wet/dry, primary parameters, Sound Color FX,
  EQ, trim, channel faders, crossfader position/curve/assignment, master gain,
  and limiter state.
- Verify no crash, lasting silence, non-finite samples, discontinuous stale
  state, or callback violation counter.

### Cue, loop, slip, reverse, and sync

- Combine main cue hold/release, hot cues, saved loops, loop resize,
  beat-jumps, quantize, slip, reverse, sync enable/disable, master handoff,
  re-sync, scratch, and track replacement.
- Verify generation-correct state, audible/visual return from slip, stable
  beat/bar alignment, and no old-track cue/loop persistence.
- With Slip enabled, grab/scratch the playing deck and activate/deactivate a
  short loop. The scrolling waveform must split into an audible top half and a
  dimmed, continuously advancing target bottom half, then reunite at that target
  without a stale frame when scratch or loop diversion ends.
- Drag across the deck's whole-track overview while playback continues. Audio
  must not seek until release; the lower half of the scrolling waveform and the
  orange overview marker must preview the target. With Quantize enabled, both
  preview and committed jump must land on the same nearest beat, and releasing
  between beats must keep the source playing until the next beat boundary with
  decoded destination audio ready before switching phase-aligned to the target.
  On a slow USB, release immediately after a long drag and listen for a gap:
  playback should continue from the old position until the target is ready. If
  the cache cannot prepare the destination, the pending seek should time out
  rather than switch to silence. Repeat with a cancelled drag and a track swap.
- With two phase-aligned decks at the same effective BPM (including Sync), apply
  repeated 4-beat jumps forward and backward from the development controls. The
  decks must retain their original beat phase without accumulating offset. With
  Quantize enabled during playback, a mid-beat press must wait for the next beat
  boundary and then land exactly on the destination grid line.
- Open Development Controls at its minimum size and verify every mixer knob,
  including SC/filter and polarity, remains above the separate crossfader.
- Spam play/pause/play rapidly on a deck with keylock on and, separately, with
  keylock off. Verify no click or "off" attack at the start of playback on
  either path (`RenderModeRouter::applyNormalStartFade` fades in the first
  128 samples after resume, mirroring the pre-existing pause fade-out
  `applyNormalStopTail`).
- Trigger hot cues and quantized cue/loop jumps repeatedly while a deck keeps
  playing (not just while paused). Verify no click at the jump instant
  (`DeckAudioPipeline` arms `RenderModeRouter::armNormalSeekDeclick` on every
  seek applied to a running transport; the router blends from the last
  rendered sample into the post-jump content over `kCrossfadeSamples` instead
  of splicing the position jump in raw).

## Device and controller scenarios

### Audio device changes

- Test ALSA and JACK on Linux, CoreAudio on macOS, and ASIO/WASAPI as available
  on Windows.
- Change sample rate, buffer, and stereo-pair routing during stopped and active
  playback. Hot-unplug/reconnect an external device.
- Verify controlled fallback/error reporting, no stale routing, no callback
  after endpoint destruction, and clean shutdown.
- On Linux, verify **RT SCHEDULER** reports `sched-fifo-active` or
  `already-realtime`; if it reports `permission-denied`, correct the installed
  PAM `rtprio` policy before using the system for a live set.

### FLX10, MIDI, and Link

- Run the detailed scratch matrix above, then verify FLX10 displays, waveform
  upload, keepalive, VU/LED feedback, deck assignment, and shutdown.
- With the built-in DDJ-FLX10 mapping, press and hold SLIP on each deck layer
  (A/C and B/D). Only the addressed deck should toggle once; releasing must
  leave it unchanged. The lamp must follow the deck, including changes in the
  UI (`9n 40 7F` on, `9n 40 00` off). Exit a beat loop and release a scratch
  with Slip off and then on: only Slip on should return to the uninterrupted
  timeline. Hold and release
  SLIP REVERSE with Slip both off and on; releasing must restore the prior mode.
- During a full rehearsal set, change tempo while a jog waveform is still
  uploading and again during steady playback. Watch for a frozen jog position,
  audible dropouts with Keylock, and stalls when browsing or loading from a
  real OneLibrary USB stick while another deck is playing.
- Verify generic MIDI 7-/14-bit controls, duplicate suppression, and mixer
  state round trips.
- Test Link with zero, one, and multiple peers; leader/follower changes must
  not silently alter the internal sync-master policy.

### FLX10 Key Shift

- Hold SHIFT and press SAMPLER to enter Key Shift; the shared SAMPLER
  pad-mode button blinks through the dedicated shifted `0x6F` feedback
  command (plain Sampler's `0x22` remains off), and the pad reading 0
  semitones in the active range is highlighted.
- In each of the three ranges (Down, Middle, Up), press every pad and verify
  the reported semitone offset matches the fixed table exactly
  (`kFlx10KeyShiftTable` in `Flx10MidiBridge.cpp`) and audibly shifts pitch
  while tempo stays fixed, whether keylock is on or off. After every press,
  that selected value—not always the 0 pad—must become the single bright pad
  in both the UI and on the FLX10.
- Verify a pad press always sets an absolute offset, never adds to the
  current one: press pad A, then pad B, then pad A again, and confirm the
  offset lands on each pad's table value rather than accumulating.
- Press PAGE Left/Right and, separately, hold SHIFT and press PAD7/PAD8 to
  page ranges Down/Middle/Up. Confirm
  paging clamps at both ends (repeated SHIFT+PAD7 at Down stays at Down;
  repeated SHIFT+PAD8 at Up stays at Up) and never wraps. If the current
  absolute offset exists on the new range, its matching pad stays bright;
  otherwise no pad on that range is falsely shown as selected.
- Confirm the current absolute offset persists unchanged across a range
  change, and across leaving Key Shift for another pad mode and returning
  (the range page itself must also be preserved across that mode round
  trip).
- Hold SHIFT and press PAD1 (Key Sync) with two decks each holding a
  different offset; verify the target deck's offset snaps to match the
  other deck's exactly.
- Hold SHIFT and press PAD2 (Key Reset); verify the offset returns to 0
  (root key) without changing the active range.
- Load a new track on a deck sitting in a non-Middle range with a non-zero
  offset; verify both the offset and the range reset (offset to 0, range to
  Middle) on the new track, and that the root-pad LED updates accordingly.

### FLX10 Beat Jump and jog-assisted search

- Tap 4 BEAT JUMP forward/backward (short press, no jog motion); verify the
  deck jumps by exactly the current `beatJumpBeats` value and the click never
  starts a fast search (`endFastSearch()` must not fire on a plain tap).
- Hold SHIFT and tap 4 BEAT JUMP backward/forward; verify `beatJumpBeats`
  halves/doubles, clamped to the `0.5..64` table, and the on-screen value in
  `PerformanceDeckQuickPanel` stays in sync with the controller.
- Hold either 4 BEAT JUMP arrow and turn the top platter (CC `0x29`, or the
  hardware's dedicated long-press notes `0x70`/`0x71`): audio must mute
  click-free, the waveform/position must track only the accumulated search
  cursor, and it must never snap back toward the position where the hold
  started while still turning the wheel (this was the reported "flackernd,
  springt zurück" regression — `DjEngine::onTransportControlTick` must skip
  `updateControlState()` entirely while `fastSearchActive()`).
- Release the arrow *while still turning/touching the platter*: the search
  must **not** end yet — audio stays muted and the cursor keeps tracking the
  wheel exactly as if the arrow were still held (`BeatJumpHoldState::held`
  goes false but `searchUsed`/`jogTouched` keep the session alive in
  `dispatchFlx10JogAction`). Lifting the finger off the platter
  (`_jog_touch` note-off) ends the search and resumes playback immediately.
- Release the arrow, keep turning the platter for a while, then simply stop
  turning it **without ever sending a `_jog_touch` note-off** (some FLX10
  units do not reliably emit touch-up in this combo mode): verify the
  session still ends on its own — within ~200 ms of the last processed
  search delta, `armBeatJumpGraceTimeout`/`endBeatJumpGraceSearch` must force
  the grace period closed, un-mute, and resume playback at the last search
  position even though no touch-up ever arrived. Confirm the deck does
  **not** stay stuck reporting `fastSearchActive()` forever, and that a
  fresh platter nudge afterward starts a brand-new normal jog/scratch, not a
  continuation of the old search.
- Release the platter (touch-up) after having already released the arrow:
  verify audio un-mutes click-free at the new cursor (not the pre-search
  position) and normal playback/pause state resumes immediately.
- Release the arrow and the platter at the same time (or arrow after
  platter): both orderings must end the search exactly once, with no
  residual mute and no second phantom search starting from a stale/late MIDI
  packet (guarded by `m_beatJumpSearchEndedAtSeconds` in
  `MidiControllerManager`, which drops a `_jog_fast_search` tick arriving
  shortly after a session already ended instead of reopening it).
- With the arrow released and the platter still down, continue turning the
  platter and re-press the *same* arrow again before letting go: verify the
  in-flight search session is reused (no jump, no re-mute/unmute click)
  rather than being torn down and restarted, and that the pending grace
  timeout is cancelled (`armBeatJumpGraceTimeout` must not fire and end the
  session out from under the re-grabbed hold). Pressing a *different* arrow
  mid-search must cleanly end the old session first (stopping its grace
  timer too).
- Disconnect the controller (or switch mappings) while a search is held or
  coasting through its post-release grace period; verify
  `cancelBeatJumpSearch()` releases the mute and hands position back to the
  transport instead of leaving the deck silently stuck.
- Repeat the full hold-arrow/turn-platter/release/let-spin-out gesture several
  times in a row on the same deck (this was the reported "works once, then
  from the second attempt it wedges and never resumes" regression). A stray
  `_jog_fast_search` (CC `0x29`) tick that arrives more than 250 ms after a
  session already ended used to be misread by the recovery branch in
  `dispatchFlx10JogAction` as the start of a brand-new session with
  `held = true` and no owning `paramId` — since every termination path
  (TouchUp catch-all, grace timeout, button release, even a fresh button
  press) requires either `!held` or a `paramId` match, that phantom session
  could never close and permanently stuck the deck in fast-search. Verify:
  the recovery branch now arms as `held = false` (coasting, no button
  actually down) so the existing grace-timeout/TouchUp machinery closes it
  normally; and as a second line of defense, pressing the arrow again while
  a stale `searchUsed` session with an empty `paramId` still lingers must
  force-close it (`endFastSearch()`) before starting the new session, rather
  than leaving the deck stuck reporting `fastSearchActive()` with the jog
  wheel no longer responding to normal scratch/jog input.

## Analysis, library, and rendering scenarios

### Analysis replacement and shutdown

- Load a new track during analysis, eject/reload rapidly, and close the app
  during envelope, rhythm, key, and artifact phases.
- Verify no stale completion, wrong waveform/metadata, detached worker, crash,
  or teardown hang.

### Long-track progressive rendering

- Load long compressed files with no cache and observe first playable audio,
  progressive scrolling waveform, overview, beatgrid, and final cache publish.
- Verify immutable chunks become visible without flicker, excessive UI stalls,
  or a final old-generation replacement.

### Scrolling waveform pixel stability

- Test 59.94/60/90/120/144 Hz where available and DPR
  1.0/1.25/1.5/2.0/3.0. Include odd/fractional logical widths and moving the
  window between displays with different DPR.
- At minimum/default/maximum zoom, play forward and reverse, scratch slowly
  through zero, perform fast throws, sweep tempo across raster-scale steps and
  cross several guarded tile windows. Peaks, cue lines and loop edges must move
  monotonically without alternating thick/thin columns, brightness pulses,
  seams, fallback flashes or a one-pixel stop/start cadence.
- Beat and downbeat ticks share the waveform's continuous timeline transform.
  Feathered edges provide subpixel coverage without rounding motion to whole
  pixels. Check slow playback for repeated marker positions, relative jitter
  against audio peaks, and changes in beat spacing across fractional DPR.
- In the deck and library overviews, check that the upward cue triangles stay
  centred on their lines before and after analysis, including cues near each
  track edge. In the scrolling waveform, verify that hot-cue strokes are wider
  than the main cue and that its inward-pointing caps clear the `CUE` badge
  and remain on the same line while zooming and scrolling.
- Repeat with two and four visible decks while analysis and track loading run.
  Force `UI RENDER` through `reduced`, `audio-first` and `suspended`: detail
  raster requests may be discarded; `reduced` must retain presentation-clock
  motion, while `audio-first` and `suspended` may reduce visual cadence. Meanwhile
  existing textures remain coherent and callback/device XRun counters do not
  increase.
- Inspect `renderStats()`: `waveformColumnsPerPhysicalPixel == 1`,
  `tileFilterGutterPhysicalPixels == 1`, the guarded window stays within
  `tilePoolCapacity`, `pendingTileRequests` drains after pressure clears, and
  steady scrolling is dominated by `transformUpdates`, not geometry rebuilds
  or texture replacements.
- Check `rasterScalePixelExact` is `true` and `rasterScaleStretch` is `1.0`
  during steady playback at every zoom step and DPR. It may leave `1.0` only
  while a tempo fader or zoom gesture is actually in motion, and must return
  within a few frames of release — including on a **paused** deck, which stops
  requesting frames on its own. A value that stays away from `1.0` reintroduces
  the standing thick/thin ripple.
- Sweep the tempo fader slowly across a full range and release it repeatedly.
  Expect at most one brief re-cut transition per release, and no repeated
  blanking while the fader is held still. With sync enabled and a coordinator
  actively correcting tempo, the view must not re-cut continuously.

### Library/database/media I/O

- Exercise large folder scans, cover extraction, playlist/history/tag updates,
  analysis persistence, backup, quick/full checks, cancellation, and shutdown.
- Repeat with missing files, invalid images/audio, permission failures,
  disk-full simulation, and a slow/network filesystem where practical.
- Verify SQLite connections remain on their worker/owner thread and temporary
  artifacts are published or removed deterministically.

## UI and lifecycle scenarios

- Run desktop and AIO layouts at 1280x800 and 1024x600, plus scale 80–140%
  and minimum/maximum waveform zoom.
- Play and scratch while continuously resizing, minimizing, and restoring the
  window. Verify **UI RENDER** steps through `reduced`/`audio-first` under
  pressure, resize work settles after 120 ms, and callback/device XRun counts
  do not increase.
- Open/close settings, mapping editor, library, development controls, startup,
  status, and exit overlays. Check keyboard and touch input.
- Exercise the first and repeated transitions into four-deck mode, AIO settings,
  Source, desktop settings, and the mapping editor. These surfaces are loaded
  on demand; verify correct sizing/focus, no blank persistent state, and clean
  destruction when the owning surface closes.
- Close normally, during load/analysis/database work, and via SIGINT/SIGTERM on
  POSIX. Verify one shutdown request, no late callback, no repeated recovery
  warning, and no QML use-after-destruction warning.

For AIO/desktop-sensitive UI changes, also check in DESK mode unless noted:

- Library side-by-side: the panel opens and the track list scrolls; P toggles
  preview and the scrub bar stops/scrubs; tracks load to decks A/B by keyboard
  and context menu.
- AIO -> DESK: mixer and FX bar visibility return to the pre-AIO state.
- AIO at 1280x800 and 1024x600: Performance / LIB / settings tabs, load a track,
  return to Performance; no clipped controls.
- Play deck A, SYNC two decks, and verify master handoff when sync is disabled.

FLX10 input ownership (hardware): with the USB port set, move each channel's
INPUT SELECT between PC-A, LINE and PC-B. Verify the deck pauses, dims and is
silent in master/cue when it is not ours, that Unknown leaves all decks alone,
and that the configured port matches the physically used one.


## USB library metadata updates

Automated coverage: `rekordbox_read_only`, `qml_component` and the native
`ci_runtime_smoke` path. Fixtures cover default read-only access, opt-in
persistence, cues/loops, uniform grid shifts, static BPM changes in legacy and
encrypted indexes, pending saves, shutdown draining, stale revisions and
interrupted-transaction recovery. All fixtures are generated in temporary
directories, without vendor/user libraries.

Before claiming a validated hardware workflow, record exporter version,
filesystem, OS and target player firmware for this round trip:

- Keep reading enabled and writing disabled: browse, load, edit local cues and
  eject; verify every original USB file and directory listing is unchanged.
- Enable updates and reload a track. Add/move/delete hot cues, memory cues and
  loops; check labels/colours and reload in BrockDJ, the exporting application
  and the intended player.
- Verify static grid shifts and static BPM half/double/manual edits. Confirm
  grid timing, bar phase and the library BPM agree after reload. Cue/loop
  positions must stay fixed and waveform section bytes must remain unchanged.
- Attempt every grid action on a dynamic grid via both UI and controller.
  It must explain the restriction without changing positions or analysed BPM.
- Edit a second copy/session externally; saving the older session must fail
  visibly without overwriting the newer metadata.
- Eject with a save pending; normal eject must wait. Test interrupted saves on
  expendable media, then restore explicitly in Settings. Verify both index and
  analysis consistency before opening that media on another player.
- Close normally with a save pending and verify it completed. Cover completed,
  partial and interrupted-backup journals, full/read-only devices and damaged
  or missing sidecars. File failures must never silently fall back to an
  in-place rewrite.
