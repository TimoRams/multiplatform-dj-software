# Installation and quick build

[← Overview](../README.md) · [Detailed build guide](building.md)


This guide covers building BrockDJ from source on Windows (x64 and ARM64), macOS (Intel and Apple Silicon), and Linux (x64 and ARM64).
Windows support is under active development and is not yet as stable as Linux
or macOS. You need:

- a C++23 compiler (GCC 13+ on Linux, Clang from a recent Xcode on macOS,
  or Visual Studio 2022 with MSVC on Windows)
- CMake 3.28+ and, optionally, Ninja
- Qt 6.4+ including Qt Shader Tools

Clone the repository with its submodules:

```bash
git clone --recurse-submodules https://github.com/TimoRams/multiplatform-dj-software.git
cd multiplatform-dj-software
```

On first configuration, CMake downloads and verifies the pinned Microsoft
ONNX Runtime package for the selected platform. For an offline configure,
provide the matching package with `-DBROCKDJ_ONNXRUNTIME_ARCHIVE=/path/to/package.nupkg`.
After starting BrockDJ, open **Settings → Stems → Install model** to install
the separate 166 MB model. See [Stems](stems.md).

### Linux

**1. Install the dependencies.**

Fedora:

```bash
sudo dnf install -y gcc-c++ python3 patch cmake ninja-build pkgconf-pkg-config curl \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtshadertools-devel \
  alsa-lib-devel jack-audio-connection-kit-devel libusb1-devel \
  taglib-devel rubberband-devel sqlcipher-devel fftw-devel \
  'pkgconfig(libavformat)' 'pkgconfig(libavcodec)' 'pkgconfig(libavutil)'
```

Ubuntu 24.04:

```bash
sudo apt install -y build-essential python3 patch cmake ninja-build pkg-config curl \
  qt6-base-dev qt6-declarative-dev qt6-shadertools-dev qt6-shader-baker libqt6sql6-sqlite \
  qml6-module-qtqml qml6-module-qtqml-models qml6-module-qtqml-workerscript \
  qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-dialogs qml6-module-qtquick-layouts \
  qml6-module-qtquick-shapes qml6-module-qtquick-templates qml6-module-qtquick-window \
  libasound2-dev libjack-jackd2-dev libusb-1.0-0-dev \
  libtag1-dev librubberband-dev libsqlcipher-dev libfftw3-dev \
  libavformat-dev libavcodec-dev libavutil-dev \
  libfontconfig1-dev libfreetype6-dev libgl1-mesa-dev libxkbcommon-x11-dev \
  libx11-dev libxcomposite-dev libxcursor-dev libxext-dev \
  libxinerama-dev libxrandr-dev libxrender-dev
```

**2. Install libKeyFinder.** Fedora and Ubuntu do not package it, so build the
pinned version once (installs to `/usr/local`, asks for `sudo`):

```bash
./scripts/ci/install-libkeyfinder.sh
```

**3. Build and run.**

```bash
cmake -S . -B build -G Ninja
cmake --build build
./build/bin/BrockDJ
```

### macOS

**1. Install the dependencies** with the Xcode command-line tools
(`xcode-select --install`) and [Homebrew](https://brew.sh):

```bash
brew install python cmake ninja pkg-config qt taglib rubberband libkeyfinder sqlcipher librsvg imagemagick
export CMAKE_PREFIX_PATH="$(brew --prefix qt)"
```

**2. Build and run.**

```bash
cmake -S . -B build -G Ninja
cmake --build build
open build/bin/BrockDJ.app
```

With stems, Beat This or LinkSeg enabled, Apple Silicon builds require macOS 14 or newer, and Intel
builds require macOS 13.4 or newer. Builds with
`-DBROCKDJ_ENABLE_STEMS=OFF -DBROCKDJ_ENABLE_BEAT_THIS=OFF -DBROCKDJ_ENABLE_LINKSEG=OFF` can target macOS 13.0.

### Windows

Follow the [Windows build setup](building.md#windows) for MSVC, Qt, vcpkg,
and CLion. Open the developer shell and use the Qt package matching your
target architecture.

For x64:

```powershell
cmake --preset ci-windows-x64
cmake --build --preset ci-windows-x64
.\build-ci-windows-x64\bin\BrockDJ.exe
```

For native Windows ARM64:

```powershell
cmake --preset ci-windows-arm64
cmake --build --preset ci-windows-arm64
.\build-ci-windows-arm64\bin\BrockDJ.exe --version
.\build-ci-windows-arm64\bin\BrockDJ.exe
```

The version line should end in `(ARM64)`. Run `ctest --preset ci-windows-arm64`
or `ctest --preset ci-windows-x64` to test the matching build. To run a CI
build, extract the matching [Windows ZIP](packaging.md#windows-zip) and open
`BrockDJ.exe`.

### Updating

```bash
git pull
git submodule sync --recursive
git submodule update --init --recursive
cmake -S . -B build
cmake --build build
```

On Windows, use the configure and build commands for your architecture after
updating Git and the submodules.

### Build options

| Option | Effect |
| --- | --- |
| *(default)* | `RelWithDebInfo`: optimized, with debug symbols |
| `-DCMAKE_BUILD_TYPE=Release` | Release build without debug symbols |
| `-DBUILD_TESTING=ON` | Also build the test suite |
| `-DBROCKDJ_REQUIRE_STEMS=ON` | Require stems support |
| `-DBROCKDJ_ENABLE_STEMS=OFF` | Build without stems |
| `-DBROCKDJ_ENABLE_BEAT_THIS=OFF` | Build without neural beat analysis |
| `-DBROCKDJ_REQUIRE_BEAT_THIS=ON` | Require the runtime and bundled Small model |

On Linux and macOS, run the tests in a separate build directory:

```bash
cmake -S . -B build-tests -G Ninja -DBUILD_TESTING=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

More details, including the FLX10 setup and the CI presets, are in the
[build guide](building.md).

## Beat detection

Release packages include the Small Beat This! model for offline CPU analysis.
Select **Hybrid AI – Small** in **Settings → Track Analysis** for new analyses.
Install **Full** from the same settings page if desired. See
[Beat This! analysis, model selection and fallback](architecture/beat-this.md).
