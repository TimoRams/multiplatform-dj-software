# Dependency policy

## Language and toolchain

- CMake 3.28 or newer (required by the bundled ONNX Runtime build).
- C++23 is the portable application and test baseline.
- Supported CI compilers are GCC on Ubuntu, AppleClang/Xcode on macOS and MSVC
  2022 on Windows.
- `BROCKDJ_ENABLE_NATIVE_ARCH` is off in all CI and release presets. Local
  `-march=native` remains an explicit opt-in.
- Native threads are linked explicitly through `Threads::Threads` for every
  BrockDJ executable and test target.

No C++26-only library or language feature is currently required. Raising the
baseline must be a deliberate cross-platform change with all five native CI
jobs green; it must not be introduced as a global experiment.

## Qt

The required Qt 6 components are:

- Core
- Gui
- Qml
- Quick
- QuickControls2
- Sql, including the QSQLITE driver
- Concurrent

Qt WebEngine, Qt PDF, Qt Quick3D, Qt Virtual Keyboard and other large optional
modules are not part of BrockDJ's dependency surface or deployment.

CI uses Qt 6.8.3 for Linux x86_64, both macOS architectures, and Windows x64 and ARM64.
Linux ARM64 uses the native Ubuntu 24.04 Qt packages because the Qt online
installer does not provide an equivalent Linux desktop ARM64 archive.
The CMake contract requires Qt 6.4 or newer. The Ubuntu 24.04 ARM64 CI build
and its Qt version do not establish Raspberry Pi OS Bookworm support.

The application requires C++23 library support including `std::expected`;
CMake checks the compiler/library combination at configure time. GCC 12 on
Bookworm is not assumed to satisfy this requirement; use GCC 13 or newer only
after the configure check succeeds.

## Audio and metadata libraries

| Dependency | Resolution | Purpose |
| --- | --- | --- |
| JUCE 8.0.13 | submodule commit `7c9d3783b127263d72bb65fe0a7e2dc8a02a7ac2` | audio devices, codecs and DSP |
| Ableton Link 4.0 | submodule commit `e9a2e414d63f55f1aad158370b007a6fbdc1eeb9` | network tempo/phase sync |
| Signalsmith DSP v1.7.1 | submodule commit `2d20161915e733f117545c6be8cd3275a739a1e3` | header-only delay/filter DSP; MIT |
| Signalsmith Linear 0.5.0 | submodule commit `0dd6b823783f1fe8768e2700e0937903f4270698` | Stretch's local FFT/linear dependency; MIT |
| Signalsmith Stretch | submodule commit `57b93f4e9206a089a45387eaa39bdc9f310d3308` | default key-lock time stretching; MIT |
| TagLib | distro/Homebrew/vcpkg | metadata and cover extraction |
| FFmpeg 5.1+ (libavformat, libavcodec, libavutil) | distro or pinned 8.1.1 on Linux, pinned vcpkg on Windows | read-only M4A (AAC and Apple Lossless); macOS uses JUCE/Core Audio |
| libkeyfinder 2.2.8 | pinned source build on Linux; Homebrew on macOS; vcpkg on Windows | musical-key analysis |
| RubberBand | distro/Homebrew/vcpkg | selectable compatibility key-lock backend |
| SQLCipher | distro/Homebrew | read-only Rekordbox USB nickname and colour access |
| ALSA | Linux only, required | native audio/MIDI backend |
| JACK | Linux only, optional when discovered | JACK audio backend |
| libusb | Linux only, optional when discovered | direct FLX10 HID support |
| ONNX Runtime | SHA-256-pinned Microsoft NuGet package: 1.31.1 for Linux x64/ARM64, Apple Silicon and Windows x64/ARM64; 1.23.2 for Intel macOS | Beat This! and background stem separation; MIT |
| OpenVINO execution-provider plugin 1.8.1 | optional per-user SHA-256-pinned wheel via `scripts/fetch-stems-openvino.py`; Linux/Windows x64, ORT 1.23+ | experimental Intel GPU stems; plugin MIT, OpenVINO/TBB Apache-2.0 and bundled third-party notices |

The repository records the JUCE, Link and Signalsmith commits in Git. CI always
checks out submodules recursively and never tracks their branches. A regular
`git pull` does not update submodule working trees; after a Gitlink changes,
run `git submodule sync --recursive` and `git submodule update --init --recursive`.
`git submodule update --remote` is never part of the normal build process.

libkeyfinder 2.2.8 corresponds to upstream commit
`b33b5a88e04a5182dd19c38c57762925631118fd`. Linux CI builds that exact commit
with FFTW3 using `scripts/ci/install-libkeyfinder.sh`; the downloaded source
archive is pinned by SHA-256
`39256d7486ee19fbaad153af99d087ce7c1c94484f197959c3103226d36d1f9c`.
Ubuntu 24.04 does not provide the `libkeyfinder-dev`/`libkeyfinder2` package
names previously used by CI. macOS uses Homebrew, and Windows resolves
libkeyfinder through the pinned vcpkg registry baseline; the vcpkg port also
depends on FFTW3.

## Windows manifest

Use native MSVC and Qt for the same Windows architecture. The ARM64 preset
uses `arm64-windows` for both vcpkg host tools and target libraries.
See the [Windows build setup](building.md#windows) for setup commands.

`vcpkg.json` is the only Windows third-party manifest. Its immutable registry
baseline is:

```text
d015e31e90838a4c9dfa3eed45979bc70d9357fc  (vcpkg 2026.05.25)
```

It resolves `libkeyfinder`, `rubberband`, `taglib` and `ffmpeg`; their transitive
runtime DLLs are handled by vcpkg. Qt is deliberately supplied by the matching
official MSVC Qt package, not by vcpkg, so one Qt ABI is used throughout.
ONNX Runtime comes from the Microsoft `Microsoft.ML.OnnxRuntime` package on
NuGet. CMake verifies the package against the hash in `cmake/OnnxRuntime.cmake`
and extracts the headers and native binaries for the target. Intel macOS uses
1.23.2 because the 1.31.1 package contains only the Apple Silicon macOS binary.
The model is installed separately by the user
in **Settings → Stems → Install model**.

Release CI requires stems with `BROCKDJ_REQUIRE_STEMS=ON`. Local builds can
set `BROCKDJ_ENABLE_STEMS=OFF` to omit stem separation. See [Stems](architecture/stems.md).

The OpenVINO plugin is installed separately and is not part of release
packaging or a required build dependency. The installer preserves its
OpenVINO/TBB libraries and `third-party-programs.txt`. Intel GPUs also need
a compatible system compute driver; merely having `/dev/dri/renderD128`
does not establish GPU inference support. macOS GPU selection uses CoreML
only when it is present in the linked runtime. CPU remains the reliable
default, with visible fallback diagnostics for experimental acceleration.

## Updating dependencies

When updating Qt, ONNX Runtime, a submodule or the vcpkg baseline:

1. Update the pin and this document together.
2. Configure, build and run CTest on every native CI platform.
3. Run the deployed package smoke test, not only the build-tree executable.
4. Inspect packaged runtime dependencies (`ldd`/AppDir, `otool -L`, or
   `dumpbin /dependents`) and reject host-specific absolute paths.

Beat This!, LinkSeg and HTDemucs share the pinned runtime. The bundled Small and
optional Full beat-tracking models are MIT-licensed. See
[Beat This! model provenance and CPU scheduling](architecture/beat-this.md).

## Engine DJ USB

CMake fetches [libdjinterop](https://github.com/xsco/libdjinterop/tree/d61727c5a3369f79d11b70afba6c925ddeb7f54c)
at a pinned revision. For offline builds or to relink a modified library, set
`-DFETCHCONTENT_SOURCE_DIR_DJINTEROP=/absolute/path/to/libdjinterop` and rebuild
BrockDJ. The static writer uses zlib and SQLite. Linux and macOS use the
system SQLite development files. Windows builds use the bundled amalgamation.
The reader uses Qt SQL in read-only mode on the device worker.

Run `ctest --test-dir build-tests -R 'engine_usb|rekordbox_read_only'` after
building both test executables. The rekordbox fixture generator links directly
to SQLCipher and runs separately from the Engine writer to isolate SQLite symbols.
