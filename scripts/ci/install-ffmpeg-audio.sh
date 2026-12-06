#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <installation-prefix>" >&2
    exit 2
fi

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
read -r checksum archive_name < "$script_dir/ffmpeg-source.sha256"
prefix="$(realpath -m "$1")"
work_dir="$(mktemp -d)"
trap 'rm -rf -- "$work_dir"' EXIT
cd "$work_dir"

if [[ -n "${BROCKDJ_FFMPEG_SOURCE:-}" ]]; then
    cp "$BROCKDJ_FFMPEG_SOURCE" "$archive_name"
else
    curl --fail --location --retry 5 --output "$archive_name" "https://ffmpeg.org/releases/$archive_name"
fi
printf '%s  %s\n' "$checksum" "$archive_name" | sha256sum --check
tar -xf "$archive_name"
cd "${archive_name%.tar.xz}"

# shellcheck disable=SC2054 # commas are FFmpeg's own list syntax
options=(
    --disable-all --disable-autodetect --disable-network --disable-x86asm
    --enable-shared --disable-static --enable-avutil --enable-avcodec --enable-avformat
    --enable-demuxer=mov --enable-decoder=aac,alac
)
if ! ./configure --prefix="$prefix" "${options[@]}"; then
    tail -80 ffbuild/config.log >&2
    exit 1
fi
make -j "${BROCKDJ_FFMPEG_BUILD_JOBS:-2}"
make install

distribution="$prefix/share/brockdj-ffmpeg"
mkdir -p "$distribution"
cp LICENSE.md COPYING.LGPLv2.1 "../$archive_name" "$distribution/"
cp "$script_dir/install-ffmpeg-audio.sh" "$script_dir/ffmpeg-source.sha256" "$distribution/"
printf './configure --prefix=<install-prefix> %s\n' "${options[*]}" > "$distribution/configure.txt"
