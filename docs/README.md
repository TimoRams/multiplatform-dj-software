# BrockDJ documentation

[← Project overview](../README.md)

BrockDJ supports Windows (x64 and ARM64), macOS (Intel and Apple Silicon), and Linux (x64 and ARM64). Windows support is under active
development and is not yet as stable as Linux or macOS.

## Getting started

| Guide | Contents |
| --- | --- |
| [Installation](installation.md) | Linux, macOS and Windows dependencies, build commands, updates and tests |
| [Terminal UI](terminal-ui.md) | The lite BrockDJ in the terminal: layout, mouse and keys |
| [Features](features.md) | Decks, mixing, performance, library, sampler and hardware |
| [USB compatibility](usb.md) | Export-library reading, optional cue updates and safe grid shifts |
| [Stems](stems.md) | Model setup, stem toggles and FX pads, preanalysis and experimental GPU support |
| [Detailed build guide](building.md) | Advanced setup, FLX10 configuration and CI presets |

## Development and technical notes

| Topic | Documentation |
| --- | --- |
| Packaging | [Packages and CI artifacts](packaging.md) |
| Dependencies | [Dependency policy and pins](dependencies.md) |
| Testing | [Regression checklist](testing/regression-checklist.md) |
| Architecture | [Source structure](architecture/source-structure.md) · [All architecture notes](architecture/) |
| Stems implementation | [Architecture and processing](architecture/stems.md) |
| DDJ-FLX10 | [Beat FX display and hardware checklist](architecture/flx10-beat-fx.md) · [Jog display protocol](architecture/flx10-display-protocol.md) · [Jog metadata and FX Part Select](architecture/flx10-jog-and-stem-fx.md) |
| Performance tools | [CDJ-style features](architecture/cdj-performance-features.md) |
| Song analysis | [Song parts](architecture/song-parts.md) |
| Sampler | [Sampler and sequencer](architecture/sampler-milestone.md) |
| Live features | [Recording and live tools](architecture/live-features-milestone.md) |
| Library | [Search syntax and playlists](architecture/library-search-and-playlists.md) |
| UI design | [BrockDJ Design System 1.1](design/design-system.md) |
| AIO layout | [Interface design](design/aio-interface.md) |
