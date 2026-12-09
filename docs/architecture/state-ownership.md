# State Ownership

A snapshot or atomic used only for thread transfer is not a second product owner.

| State | Authoritative owner | Read-only/transfer views |
| --- | --- | --- |
| Track path, identity, cache handle | Deck playback / `DeckTrackLoader` | `DjEngine` metadata facade |
| Source, audible, slip position | `DeckTransport` | atomic audio playhead |
| Loop and reverse | `DeckTransport` | cache and render-mode commands |
| Scratch position | Scratch processor | platter/display snapshot |
| Direct/Keylock/Scratch mode | `RenderModeRouter` | `DjEngine` status |
| Tempo value | Deck playback | stretch/render-mode commands |
| Trim, EQ, filter, Color FX | `DeckChannelProcessor` | coherent audio snapshot |
| Deck FX and tail lifecycle | `DeckChannelProcessor` / persistent `FxProcessor` | `FxManager` commands |
| Channel fader | `DeckChannelProcessor` | `MixerControl` command facade |
| Crossfader value/curve/assignment | `MasterMixer` | `AudioParameterStore` snapshot |
| Master FX, gain, limiter | `MasterMixer` | `AudioParameterStore` snapshot |
| PFL selection and headphone mix/gain | `HeadphoneBus` | `AudioParameterStore` snapshot |
| Master meter | `MasterMixer` | atomic UI meter values |
| Physical output assignments | `AudioOutputRouter` | persisted settings |
| Audio device | `AudioDeviceService` | settings and deck query facade |
| Waveform and beatgrid | `TrackData` / `WaveformStore` | immutable rendering snapshots |
| Library records/playlists | `LibraryDatabase` | model values |
| UI display state | QML/UI facade | controller feedback snapshots |

`DjEngine`, `MixerControl`, MIDI, HID, and QML publish commands and display snapshots. They
do not own DSP state or create alternate audio paths.

`MixerControl` starts with a centered crossfader and restores its curve, sharpness
and all four assignments from `SettingsManager`. Startup restores the last
position when a MIDI input opens successfully.
Hardware and UI commands share this path; the development panel only mirrors
its notified state. Settings writes are coalesced to at most one batch per
250 ms, with a final flush during exit, independently of whether the panel is
open. `MasterMixer` remains the sole owner of the resulting audio gain.

At natural track end, play intent remains active while `DeckTransport` holds
the visual anchor and controller cursor at the track endpoint. Display clocks
must not extrapolate past that stationary cursor or apply moving-playback
latency compensation to it. Seeking back into the track releases the hold;
scratch continues to use its own authoritative cursor.

Imported dynamic beatgrids retain individual beat timestamps and bar markers.
Local BPM and sync use adjacent beat intervals, including the last interval at
the end of a grid; phase follows each marker's bar position. UI BPM changes do
not emit tempo-fader changes or restart controller waveform uploads. Beatgrid
edits invalidate immutable render snapshots and move tempo nodes with the grid.
Changing the downbeat on a dynamic grid preserves its variable spacing.
The built-in analyzer still produces constant-tempo grids only.

Normal playback position is counted in rendered output samples by
`DeckAudioPipeline`, not inferred from the decoder/read-ahead cursor.
`AudioEngine` supplies the same block-end timestamp to all four decks.
The coherent presentation snapshot carries source seconds, signed tempo/jog
rate, loop bounds, track and seek generations. `DeckTransport` extrapolates
that snapshot for display and applies rate-scaled output latency; it never
trims a deck's visual speed independently. Direct playback, Signalsmith and
Rubber Band therefore share one output-time reference, including when their
input buffers pull different amounts of source audio. Tempo, nudge and reverse
settings are consumed together with their presentation rate at the audio
block boundary. Scratch retains its audio-owned cursor and explicitly hands
that cursor back to normal playback.

Equal exact effective BPM gives equal beat spacing and scroll speed, not
automatic phase alignment: a manual offset is preserved until the user
nudges or enables phase sync. Rounded BPM labels and genuinely variable
imported beat intervals are not treated as proof of equal tempo.
