<div align="center">

# BrockDJ

**Open-source DJ software for Windows (x64 and ARM64), macOS (Intel and Apple Silicon), and Linux (x64 and ARM64), built with C++23, JUCE and Qt 6.**

Four decks, CDJ-style performance tools, stem separation, a sampler with a step
sequencer, guest song requests, a terminal UI and Pioneer DDJ-FLX10 support.

**Free by default. Fair by design.**

[![Build](https://github.com/TimoRams/multiplatform-dj-software/actions/workflows/cross-platform-build.yml/badge.svg?branch=main)](https://github.com/TimoRams/multiplatform-dj-software/actions/workflows/cross-platform-build.yml)
![License](https://img.shields.io/badge/license-AGPL--3.0-blue?style=flat-square)
![C++](https://img.shields.io/badge/C%2B%2B-23-informational?style=flat-square)
![Qt](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square)
![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20macOS%20%7C%20Windows-lightgrey?style=flat-square)

[Website](https://ramsbrock.net) · [Features](docs/features.md) · [Installation](docs/installation.md) · [Documentation](docs/README.md) · [Philosophy](#our-philosophy)

</div>

![BrockDJ interface with four decks, waveforms, mixer and music library](img/brockdj-ui.png)

## Highlights

- **Four-deck mixing** with EQ, filters, effects, key lock and sync.
- **Performance tools:** hot cues, loops, slip mode, quantize and vinyl-style scratching.
- **Waveforms and analysis:** GPU-rendered waveforms with BPM, key, beat grids and DJ-style song parts
  (Intro, Build, Drop, Breakdown, Outro) snapped to the phrase grid.
  [Track analysis settings and models](docs/architecture/beat-this.md)
- **Local stems:** separate vocals, melody, bass and drums, with cached preanalysis.
- **Sampler and sequencer:** four sample banks and patterns of up to 64 steps.
- **Library:** playlists, advanced search, a track editor, optional folder auto-import that re-finds
  moved files, [USB library compatibility](docs/usb.md) with exports from rekordbox™, automix and set recording.
- **Two windows, two players:** switch to a second window in the View menu. Both windows share the
  library and behave like two linked players; the select wheel follows the window you used last.
- **[Song requests](docs/song-requests.md):** guests wish for songs on a small web page served by
  BrockDJ itself. Wishes are matched against your library, even with typos or swapped artist and
  title, and show up in a wish list next to your decks. The server never takes priority over audio.
- **[Terminal UI](docs/terminal-ui.md):** `BrockDJ --tui` runs a lite version in the terminal with
  scrolling waveforms, turntables, mixer, Beat FX and library, controlled by mouse, keyboard or controller.
- **Controllers:** Pioneer DDJ-FLX10 integration and MIDI mapping.
- **[DJ Link](docs/dj-link.md) and BrockDJ Link:** network deck monitoring, experimental LINK Export
  and several computers playing as one set.

Explore the [full feature overview](docs/features.md).

## Our philosophy

**Free by default. Fair by design.**

The essential features of BrockDJ will always remain free. We believe great DJ software should be
accessible to everyone, without unnecessary paywalls or limitations.

Only features that genuinely come with additional costs may require payment, always transparently
and at fair prices.

**No artificial restrictions. No hidden costs. Just fair software for everyone.**

Learn more about the project at **[ramsbrock.net](https://ramsbrock.net)**.

## Get started

Build BrockDJ from source with the
[installation guide](docs/installation.md). It covers dependencies, building,
updating and running tests. To enable stem separation, follow the
[stems setup guide](docs/stems.md). CMake fetches the pinned Microsoft ONNX Runtime
package. Install the separation model inside **Settings → Stems**.

For advanced builds, controller setup and CI presets, see the
[detailed build guide](docs/building.md). All guides and technical notes are
listed in the [documentation index](docs/README.md).

## Project status

BrockDJ is under active development, primarily by a single developer with
assistance from AI tools. The focus is on functionality, performance and
stability; expect bugs, unfinished features and larger changes.

Linux is the primary development platform, and macOS is actively supported.
Windows x64 and ARM64 support is under active development.

**BrockDJ is a working name** — name ideas are welcome in an issue or discussion.

## Links

| | |
|---|---|
| Website | [ramsbrock.net](https://ramsbrock.net) |
| Documentation | [docs/README.md](docs/README.md) |
| Bugs and ideas | [GitHub Issues](https://github.com/TimoRams/multiplatform-dj-software/issues) |
| Source | [github.com/TimoRams/multiplatform-dj-software](https://github.com/TimoRams/multiplatform-dj-software) |

## License

BrockDJ is licensed under the [GNU Affero General Public License v3.0 or later](LICENSE).
Third-party components and the stem model are listed in [NOTICE](NOTICE).
