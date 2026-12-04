# DDJ-FLX10 Beat FX display

BrockDJ writes the Beat FX display through the selected FLX10 MIDI output. The
effect unit, deck transport and mixer remain the sources of truth. Display
updates use the existing Qt control clock and MIDI port. A change replaces the
pending snapshot, and redundant writes are suppressed. The default minimum
spacing is 8 ms. Developer Controls can adjust it from 4 to 100 ms.

The FLX10 identifies as USB VID `0x2b73`, PID `0x0041`. The supplied capture
identifies MIDI interface 4 (OUT `03`, IN `82`) and HID interface 5
(OUT `05`, IN `84`, 128-byte reports). The application uses native MIDI port
discovery. Physical USB addresses and port numbers are selected by the OS.
When the jog integration owns the session, its existing keepalive continues
to run. With a MIDI-only connection, the control clock sends the gate and
keepalive through that MIDI port. A reconnect retransmits the current state
and discards commands queued by the diagnostics panel. The existing HID
transport and jog report formats are described in [Jog display protocol](flx10-display-protocol.md).

## Protocol evidence

The prefix for FLX10 SysEx is `F0 00 40 05 00 00 04 01 00`. Messages end
with `F7`.

| After prefix | Evidence and implementation |
| --- | --- |
| `03 01` | Session gate observed in the supplied capture excerpt and already used by the jog integration. |
| `50 31` | Observed keepalive. BrockDJ sends it at approximately 250 ms intervals. |
| `00 0B [6 bytes]` | Captured parameter text. Five zero-padded ASCII bytes are packed LSB first into seven-bit MIDI bytes. |
| `00 0C 00 00 A B C D X Y` | Captured mixer BPM. `A B C D` encode BPM × 100 in most-significant-nibble order. Normal output uses flags `00 00`. The `00 01` variant can be tested explicitly. |
| `11…14 00 00 A B C D` | Captured numeric payloads. The channel assignment is inferred. Transmission is manual and experimental. |
| `00 0A 00 28 00 26 [38 bytes]` | Candidate based on the related DDJ-1000 protocol. One zero byte followed by 32 zero-padded ASCII bytes, packed in the same format. Transmission is manual and experimental. |

The supplied Serato excerpt shows `94 23 00`, `94 24 7F` and a `50%`
parameter during a Spiral-to-Reverb change. BrockDJ sends outgoing selections
using these same two-value states for all 14 slots (`94 20`–`2D`) and seven
targets (`94 10`–`16`). It clears the previous selector before selecting the
current one and sends the current parameter and BPM afterward.

BrockDJ retains the existing latched `94 46` engage path and filters matching
feedback on return. The manufacturer's list shows `94 47`. That note is
available in diagnostics and has no separate engage binding. BEAT buttons
use `94 4A` and `94 4B`, with AUTO/TAP on their shifted `94 66` and `94 6B`
notes. Those controls update the existing engine tempo mode. The physical
AUTO/TAP indicator semantics and beat indicator remain unverified.

## Tempo and FX routing

- CH 1–4 use the loaded deck's effective playback BPM, including tempo and
  beatgrid changes. An empty deck or invalid rate sends zero. The hardware
  rendering of zero needs verification.
- Master uses the sync master, then the first playing deck with a valid tempo,
  then the first loaded deck with a valid tempo. Mic and Sampler use this same
  reference for the display. Manual tap overrides the automatic source.
- Reverb shows room size as a percentage. Beat-synced effects show the engine's
  division. For an untimed effect, an unsynced timing parameter or a software
  effect without a hardware slot, the parameter field is cleared.
- Decks and Master use BrockDJ's existing single FX unit. If the software unit
  has multiple deck assignments, the first is shown on the single hardware
  channel field. Mic and Sampler can be selected on the display and currently
  have no Beat FX DSP route. Selecting them does not create a second DSP
  instance or route them through Master.

The BEAT buttons and software selectors use the same timing steps. Echo,
Low Cut Echo, MT Delay, Spiral and Trans reach 16 beats. Flanger and Phaser
reach 64 beats. Mobius Saw, Mobius Tri and Enigma Jet support rising and
falling motion from 1/16 to 64 beats. The signed list wraps at its endpoints
and steps directly across zero. The same signed value sets the DSP direction
and provides up to five ASCII characters for the display. Echo storage is
allocated at preparation time and remains bounded at slow tempos and high
sample rates. Roll, Slip Roll and Stretch retain their existing DSP limits.
[AlphaTheta FLX10 manual, pp. 142–147](https://www.eprodance.cz/user/documents/related_files/Pioneer/FLX10/DDJ-FLX10_manual_EN.pdf#page=142)

LOW, MID and HIGH toggle each unit's input bands. With no band selected,
the effect contributes no audio, including any tone or tail it would
otherwise produce.

## Active Part buttons

The three deck buttons are assigned on deck MIDI channels 1–4. `0D` toggles
Drums, `0E` toggles Vocals and `0F` toggles Melody and Bass as a group. When
only one instrumental part is audible, the next INST press mutes both. When
both are muted, the next press restores both. The LEDs follow the actual deck
gains, including changes made from the Stem pads. These bindings work in
every pad mode.

## Diagnostics and hardware acceptance

Open **Development Controls → FLX10 Beat FX**. You can encode/decode offline,
send test messages through the connected FLX10, restore live display feedback,
and export the latest 250 timestamped Beat FX MIDI events. Input note releases
are normalized by the MIDI dispatcher. Automatic transmission of experimental
commands is disabled. To send a test, enable experimental sends explicitly.

- [ ] Connect one FLX10 and select its MIDI mapping. Check the detected MIDI
  ports, HID status and keepalive ownership. Repeat with jog support disabled.
- [ ] Rotate through all 14 effects and all seven routing positions. Compare
  the LCD, diagnostics, software assignment and audible output.
- [ ] Load tracks of different BPM on two decks, select each target, move its
  tempo fader, change Sync Master and unload a track. Check the transmitted BPM,
  the LCD at 0.00 and the Mic/Sampler reference tempo.
- [ ] Check Echo fractions and Reverb percentage steps. Test other text forms
  through the diagnostics and record which the firmware displays.
- [ ] Toggle ON and OFF from both hardware and software. Use the log to confirm
  there is no reflected press. Try AUTO and TAP, then compare the two flag
  variants through the manual test.
- [ ] Test standalone channel BPM and name messages only with experimental
  sends enabled. Record any LCD or internal effect changes.
- [ ] Mute and restore DRUMS, VOCAL and INST on each deck across pad modes.
  From the UI, mute only Melody and check the mixed-to-muted INST transition.
- [ ] Reconnect during playback. Check the restored FX display, jog waveforms,
  Hot Cue markers, PAGE overview and audio routing.

The automated tests use the bytes and event slice quoted in the implementation
request. The complete JSON and USB capture were unavailable in the workspace.
The Beat FX tests use a mock MIDI transport, and the application smoke test
replays MIDI input into the real mapping and FX engine. Physical display output,
multi-controller identity, Windows and macOS hardware behavior still need
verification.

[AlphaTheta FLX10 MIDI chart](https://www.pioneerdj.com/-/media/pioneerdj/software-info/controller/ddj-flx10/ddj-flx10_midi_message_list_e1.pdf#page=2) ·
[Veezuhz FLX10 mapping](https://github.com/Veezuhz/Mixxx_FLX10_Controller_Mapping) ·
[Loui1979 FLX10 mapping](https://github.com/Loui1979/MIXXX-FLX10) ·
[DDJ-1000 protocol reference](https://github.com/SergioAlexo/ddj1000-mixxx/blob/master/JOG_DISPLAY_PROTOCOL.md)
