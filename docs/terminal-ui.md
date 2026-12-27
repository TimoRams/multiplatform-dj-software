# Terminal UI

[← Documentation](README.md)

`BrockDJ --tui` (or `--terminal`) runs BrockDJ in the terminal. It is the normal program with
another face: audio, library and controllers work as usual, and the window stays hidden.
Logs go to `~/.cache/BrockDJ/tui.log`.

Needs an interactive terminal of at least 100 x 38 characters (Linux and macOS). Bigger terminals
get a bigger waveform, turntable, pads and mixer.

## Layout

- **Decks** (left and right): title, time, BPM, a scrolling waveform with beat lines, hot cues and
  loop, turntable (vinyl or CDJ look, turns with the song), transport, loops, performance pads
  (hot cue, loop, jump, sampler), beat jump, tempo, load and eject.
- **Mixer** (middle): trim, EQ, filter, fader, headphone cue, levels, crossfader, master, headphone
  mix and volume, Beat FX.
- **Library:** search by typing, click a column to sort, Enter or a second click loads.
- **Settings:** audio driver, output, sample rate, buffer, tempo range, quantize.

## Mouse

Click presses a button. Drag moves bars and seeks. The wheel changes a bar, zooms the waveform and
jogs a beat on a turntable. A right click resets a bar.

## Keys

| Key | Action |
| --- | --- |
| `F1` `F2` `F3` `F4` | Decks, library, settings, help |
| `Tab` | Select the other deck |
| `Space` | Play / pause |
| `c` `s` `k` `l` | Cue, sync, key lock, 4 beat loop |
| `1` - `8` | Performance pads (`m` changes the pad mode) |
| Left / Right, Up / Down | Jump 4 beats, tempo +/- 0.1 % |
| `<` `>`, `-` `+` | Crossfader, master level |
| `Ctrl-C` | Quit |

In the library: type to search, Up / Down / PageUp / PageDown to move, Left / Right to pick the deck,
Enter to load, Esc to go back.

## Controllers

A connected DJ controller works as with the window. Its select wheel moves the library cursor and
its load buttons load the selected track.
