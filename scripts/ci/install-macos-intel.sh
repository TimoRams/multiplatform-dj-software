#!/usr/bin/env bash
# Build just the libraries used by BrockDJ, using the Intel runner's toolchain.
set -euo pipefail
[[ "$(uname -sm)" == "Darwin x86_64" ]] || exit 2
prefix="${RUNNER_TEMP:?}/brockdj-intel"
work="$(mktemp -d "$RUNNER_TEMP/brockdj-sources.XXXXXX")"
trap 'rm -rf -- "$work"' EXIT
cd "$work"
mkdir -p "$prefix"/{bin,include,lib/pkgconfig}
export MACOSX_DEPLOYMENT_TARGET=13.4
export CMAKE_PREFIX_PATH="$prefix"
jobs=4

fetch_source() {
    local url="$1" digest="$2" archive
    archive="$work/${url##*/}"
    curl -fsSL --retry 4 --retry-all-errors --connect-timeout 20 --max-time 240 \
        -o "$archive" "$url"
    printf '%s  %s\n' "$digest" "$archive" | shasum -a 256 -c -
    tar xf "$archive"
}

build_library() {
    local source="$1"
    shift
    cmake -S "$source" -B "$source/build" -G Ninja \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_INSTALL_NAME_DIR="$prefix/lib" -DBUILD_SHARED_LIBS=ON "$@"
    cmake --build "$source/build" --parallel "$jobs"
    cmake --install "$source/build"
}

fetch_source https://fftw.org/fftw-3.3.10.tar.gz 56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467
build_library fftw-3.3.10 -DBUILD_TESTS=OFF -DENABLE_SSE2=ON

fetch_source https://codeload.github.com/mixxxdj/libkeyfinder/tar.gz/refs/tags/2.2.8 a54fc6c5ff435bb4b447f175bc97f9081fb5abf0edd5d125e6f5215c8fff4d11
build_library libkeyfinder-2.2.8 -DBUILD_TESTING=OFF

fetch_source https://codeload.github.com/nemtrif/utfcpp/tar.gz/refs/tags/v4.0.9 397a9a2a6ed5238f854f490b0177b840abc6b62571ec3e07baa0bb94d3f14d5a
fetch_source https://taglib.github.io/releases/taglib-2.2.1.tar.gz 7e76b5299dcef427c486bffe455098470c8da91cf3ccb9ea804893df57389b5e
build_library taglib-2.2.1 -DBUILD_TESTING=OFF -DCMAKE_DISABLE_FIND_PACKAGE_utf8cpp=ON \
    -Dutf8cpp_INCLUDE_DIR="$work/utfcpp-4.0.9/source"

# The upstream single-file build uses Accelerate and the built-in resampler.
fetch_source https://breakfastquay.com/files/releases/rubberband-4.0.0.tar.bz2 af050313ee63bc18b35b2e064e5dce05b276aaf6d1aa2b8a82ced1fe2f8028e9
clang++ -O3 -std=c++17 -dynamiclib rubberband-4.0.0/single/RubberBandSingle.cpp \
    -framework Accelerate -install_name "$prefix/lib/librubberband.dylib" -o "$prefix/lib/librubberband.dylib"
cp -R rubberband-4.0.0/rubberband "$prefix/include/"
sed "s|%PREFIX%|$prefix|g; s|%VERSION%|4.0.0|g" rubberband-4.0.0/rubberband.pc.in > "$prefix/lib/pkgconfig/rubberband.pc"

# SQLCipher's native CommonCrypto provider avoids a separate OpenSSL build.
fetch_source https://codeload.github.com/sqlcipher/sqlcipher/tar.gz/refs/tags/v4.18.0 1df02d1b346fa27feaf2da2cb2c0d8209e788248e461ec288718aa5d3e9643e5
(
    cd sqlcipher-4.18.0
    ./configure --disable-tcl --prefix="$prefix" --includedir="$prefix/include/sqlcipher"
    make -j"$jobs" sqlite3.c
    clang -O2 -dynamiclib sqlite3.c -DSQLITE_HAS_CODEC -DSQLITE_TEMP_STORE=2 -DSQLCIPHER_CRYPTO_CC \
        -DSQLITE_EXTRA_INIT=sqlcipher_extra_init -DSQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown \
        -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_COLUMN_METADATA -framework Security -framework CoreFoundation \
        -install_name "$prefix/lib/libsqlcipher.dylib" -o "$prefix/lib/libsqlcipher.dylib"
    mkdir -p "$prefix/include/sqlcipher"
    cp sqlite3.h sqlite3ext.h "$prefix/include/sqlcipher/"
    sed 's/-lsqlite3/-lsqlcipher/g' sqlite3.pc > "$prefix/lib/pkgconfig/sqlcipher.pc"
)

fetch_source https://codeload.github.com/auriamg/macdylibbundler/tar.gz/refs/tags/1.0.5 13384ebe7ca841ec392ac49dc5e50b1470190466623fa0e5cd30f1c634858530
make -C macdylibbundler-1.0.5 -j"$jobs" install PREFIX="$prefix"
