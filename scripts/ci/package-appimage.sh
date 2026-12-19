#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "usage: $0 <BrockDJ-binary> <output.AppImage>" >&2
    exit 2
fi

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
binary="$(realpath "$1")"
ort_prefix="$(dirname "$(dirname "$binary")")/onnxruntime"
output="$(realpath -m "$2")"
runner_temp="${RUNNER_TEMP:-/tmp}"

case "$(uname -m)" in
    x86_64) tool_arch="x86_64" ;;
    aarch64|arm64) tool_arch="aarch64" ;;
    *) echo "unsupported AppImage architecture: $(uname -m)" >&2; exit 1 ;;
esac

[[ -x "$binary" ]] || { echo "BrockDJ binary is missing or not executable: $binary" >&2; exit 1; }
if ! binary_dependencies="$(ldd "$binary" 2>&1)"; then
    printf '%s\n' "$binary_dependencies" >&2
    echo "Could not inspect BrockDJ shared-library dependencies" >&2
    exit 1
fi
if grep -q 'not found' <<< "$binary_dependencies"; then
    printf '%s\n' "$binary_dependencies" >&2
    echo "BrockDJ has unresolved shared-library dependencies before packaging" >&2
    exit 1
fi
tools_dir="${runner_temp}/brockdj-appimage-tools-${tool_arch}"
appdir="${runner_temp}/BrockDJ-${tool_arch}.AppDir"
mkdir -p "$tools_dir" "$(dirname "$output")"
rm -rf "$appdir"

linuxdeploy="$tools_dir/linuxdeploy.AppImage"
qt_plugin="$tools_dir/linuxdeploy-plugin-qt.AppImage"
appimage_plugin="$tools_dir/linuxdeploy-plugin-appimage.AppImage"
appimage_runtime="$tools_dir/runtime-${tool_arch}"

download() {
    local url="$1" destination="$2"
    if [[ ! -s "$destination" ]]; then
        curl --fail --location --retry 5 --retry-all-errors --output "$destination" "$url"
    fi
    chmod +x "$destination"
}

# Immutable release tags: do not use the mutable "continuous" downloads.
download "https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-${tool_arch}.AppImage" "$linuxdeploy"
download "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-${tool_arch}.AppImage" "$qt_plugin"
download "https://github.com/linuxdeploy/linuxdeploy-plugin-appimage/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-appimage-${tool_arch}.AppImage" "$appimage_plugin"
download "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-${tool_arch}" "$appimage_runtime"

export APPIMAGE_EXTRACT_AND_RUN=1
# linuxdeploy's bundled binutils can be older than the runner's ELF format
# (for example DT_RELR/.relr.dyn). Stripping is optional and must not corrupt or
# reject otherwise valid modern libraries.
export NO_STRIP=1
export LINUXDEPLOY_PLUGIN_QT="$qt_plugin"
export LINUXDEPLOY_PLUGIN_APPIMAGE="$appimage_plugin"
export QML_SOURCES_PATHS="$repo_root/src/qml"
# xcb is deployed by default; offscreen/minimal make the packaged smoke test
# independent of a display server and are also useful for safe diagnostics.
export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so;libqminimal.so"

# linuxdeploy-plugin-qt otherwise probes distribution alternatives and can
# accidentally select Qt 5 on hosts where BrockDJ was built with Qt 6.
if [[ -n "${QT_ROOT_DIR:-}" && -x "${QT_ROOT_DIR}/bin/qmake" ]]; then
    QMAKE="${QT_ROOT_DIR}/bin/qmake"
elif command -v qmake6 >/dev/null 2>&1; then
    QMAKE="$(command -v qmake6)"
elif command -v qmake-qt6 >/dev/null 2>&1; then
    QMAKE="$(command -v qmake-qt6)"
elif command -v qmake >/dev/null 2>&1 && [[ "$(qmake -query QT_VERSION)" == 6.* ]]; then
    QMAKE="$(command -v qmake)"
else
    echo "Qt 6 qmake is required for AppImage deployment" >&2
    exit 1
fi
export QMAKE

qt_version="$("$QMAKE" -query QT_VERSION)"
[[ "$qt_version" == 6.* ]] || { echo "Qt 6 qmake required, found Qt $qt_version at $QMAKE" >&2; exit 1; }
echo "Using Qt $qt_version from $QMAKE for AppImage deployment"

# Distribution Qt installations may contain unrelated third-party plugins with
# missing optional dependencies. The Qt deployment plugin scans every plugin in
# a relevant category, so expose an isolated, dependency-clean view instead of
# mutating the system Qt tree.
real_qmake="$QMAKE"
real_plugins="$($real_qmake -query QT_INSTALL_PLUGINS)"
plugin_stage="${runner_temp}/brockdj-qt6-plugins-${tool_arch}"
rm -rf "$plugin_stage"
mkdir -p "$plugin_stage"

while IFS= read -r -d '' plugin; do
    if ldd "$plugin" 2>&1 | grep -q 'not found'; then
        echo "Skipping Qt plugin with unresolved optional dependencies: $plugin"
        continue
    fi

    relative_plugin="${plugin#"$real_plugins"/}"
    mkdir -p "$plugin_stage/$(dirname "$relative_plugin")"
    cp -L "$plugin" "$plugin_stage/$relative_plugin"
done < <(find "$real_plugins" -type f -name '*.so' -print0)

[[ -f "$plugin_stage/platforms/libqxcb.so" ]] || { echo "Qt xcb platform plugin is missing or unresolved" >&2; exit 1; }
[[ -f "$plugin_stage/platforms/libqoffscreen.so" ]] || { echo "Qt offscreen platform plugin is missing or unresolved" >&2; exit 1; }
[[ -f "$plugin_stage/sqldrivers/libqsqlite.so" ]] || { echo "Qt SQLite plugin is missing or unresolved" >&2; exit 1; }
sqlcipher_metadata="$binary.sqlcipher-runtime"
[[ -f "$sqlcipher_metadata" ]] || {
    echo "SQLCipher deployment metadata is missing: $sqlcipher_metadata (reconfigure the build)" >&2
    exit 1
}
if ! {
    IFS= read -r sqlcipher_library
    IFS= read -r sqlcipher_soname
} < "$sqlcipher_metadata"; then
    echo "Incomplete SQLCipher deployment metadata: $sqlcipher_metadata" >&2
    exit 1
fi
[[ -f "$sqlcipher_library" && "$sqlcipher_soname" == libsqlcipher*.so.* && "$sqlcipher_soname" != */* ]] || {
    echo "Invalid SQLCipher deployment metadata: $sqlcipher_metadata" >&2
    exit 1
}
actual_sqlcipher_soname="$(objdump -p "$sqlcipher_library" | awk '$1 == "SONAME" { print $2 }')"
[[ "$actual_sqlcipher_soname" == "$sqlcipher_soname" ]] || {
    echo "SQLCipher runtime ABI differs from the configured build: expected $sqlcipher_soname, found $actual_sqlcipher_soname" >&2
    exit 1
}
if grep -q 'libsqlcipher[^[:space:]]*\.so' <<< "$binary_dependencies"; then
    echo "BrockDJ must load SQLCipher privately, not link it alongside Qt SQLite" >&2
    exit 1
fi

export QMAKE_REAL="$real_qmake"
export QT_PLUGIN_STAGE="$plugin_stage"
export QMAKE="$repo_root/scripts/ci/qmake6-appimage-wrapper.sh"

# linuxdeploy derives the installed icon name from the source filename. Keep it
# aligned with Icon=BrockDJ in the desktop entry.
packaging_icon="$tools_dir/BrockDJ.png"
cp "$repo_root/resources/icons/generated/256.png" "$packaging_icon"

runtime_libraries=(--library "$sqlcipher_library")
if grep -q 'libonnxruntime\.so' <<< "$binary_dependencies"; then
    # ONNX Runtime loads this library dynamically, so ldd cannot discover it.
    runtime_libraries+=(--library "$ort_prefix/runtime/libonnxruntime_providers_shared.so")
fi
"$linuxdeploy" --appdir "$appdir" \
    --executable "$binary" \
    "${runtime_libraries[@]}" \
    --desktop-file "$repo_root/resources/packaging/net.ramsbrock.BrockDJ.desktop" \
    --icon-file "$packaging_icon" \
    --plugin qt

# Prune only inside AppDir. QSQLITE remains because the application needs it.
find "$appdir" -type f \( \
    -name 'libqsqlmysql.so' -o \
    -name 'libqsqlodbc.so' -o \
    -name 'libqsqlpsql.so' \
\) -delete

[[ -n "$(find "$appdir" -type f -name 'libqsqlite.so' -print -quit)" ]] || {
    echo "QSQLITE plugin is missing from AppDir" >&2
    exit 1
}
# Explicit --library deployment keeps the input filename, not its SONAME.
if [[ ! -e "$appdir/usr/lib/$sqlcipher_soname" ]]; then
    deployed_sqlcipher="$appdir/usr/lib/$(basename "$sqlcipher_library")"
    [[ -f "$deployed_sqlcipher" ]] || {
        echo "SQLCipher runtime was not deployed: $deployed_sqlcipher" >&2
        exit 1
    }
    ln -s "$(basename "$sqlcipher_library")" "$appdir/usr/lib/$sqlcipher_soname"
fi
[[ -f "$appdir/usr/lib/$sqlcipher_soname" ]] || {
    echo "Configured SQLCipher runtime is missing from AppDir: $sqlcipher_soname" >&2
    exit 1
}

appdir_real="$(realpath -e "$appdir")"
check_runtime_closure() {
    local elf="$1" report line soname resolved resolved_real
    if ! report="$(env -u LD_PRELOAD LD_LIBRARY_PATH="$appdir_real/usr/lib" ldd "$elf" 2>&1)"; then
        printf '%s\n' "$report" >&2
        echo "could not inspect ELF runtime dependencies: $elf" >&2
        return 1
    fi

    while IFS= read -r line; do
        if [[ "$line" =~ ^[[:space:]]*([^[:space:]]+)[[:space:]]+\=\>[[:space:]]+([^[:space:]]+) ]]; then
            soname="${BASH_REMATCH[1]}"
            resolved="${BASH_REMATCH[2]}"
            if [[ "$resolved" == "not" ]]; then
                echo "unresolved runtime dependency in AppDir: $soname required by $elf" >&2
                return 1
            fi
        elif [[ "$line" =~ ^[[:space:]]*(/[^[:space:]]+)[[:space:]]+\( ]]; then
            resolved="${BASH_REMATCH[1]}"
            soname="${resolved##*/}"
        elif [[ "$line" =~ ^[[:space:]]*([^[:space:]]+)[[:space:]]+\( ]]; then
            soname="${BASH_REMATCH[1]}"
            resolved=""
        else
            continue
        fi

        if [[ -n "$resolved" ]]; then
            resolved_real="$(realpath -e "$resolved")" || {
                echo "runtime dependency path does not exist: $resolved (required by $elf)" >&2
                return 1
            }
            if [[ "$resolved_real" == "$appdir_real/"* ]]; then
                continue
            fi
            case "$resolved_real" in
                /lib/*|/lib64/*|/usr/lib/*|/usr/lib64/*) ;;
                *)
                    echo "dependency resolved outside the AppDir and Ubuntu system library directories: $soname -> $resolved_real (required by $elf)" >&2
                    return 1
                    ;;
            esac
        fi

        case "${soname##*/}" in
            linux-vdso.so.*|libc.so.*|libm.so.*|libmvec.so.*|libpthread.so.*|libdl.so.*|\
            librt.so.*|libresolv.so.*|libgcc_s.so.*|libstdc++.so.*|\
            ld-linux*.so.*|libX11.so.*|libX11-xcb.so.*|libICE.so.*|libSM.so.*|libXau.so.*|libXdmcp.so.*|\
            libXext.so.*|libXrender.so.*|libXfixes.so.*|libXcursor.so.*|\
            libXi.so.*|libXinerama.so.*|libXrandr.so.*|libXcomposite.so.*|\
            libXdamage.so.*|libxcb*.so.*|libxkbcommon*.so.*|libGL*.so.*|\
            libEGL*.so.*|libOpenGL.so.*|libdrm.so.*|libgbm.so.*|\
            libasound.so.*|libjack.so.*|libusb-1.0.so.*|libudev.so.*|\
            libpulse.so.*|libpipewire*.so.*|libwayland*.so.*|libxshmfence.so.*|\
            libfontconfig.so.*|libfreetype.so.*|libexpat.so.*|libz.so.*|\
            libzstd.so.*|libbz2.so.*|libpng*.so.*|libharfbuzz*.so.*|\
            libbrotli*.so.*|libgraphite2.so.*|libglib-2.0.so.*|\
            libgobject-2.0.so.*|libpcre2-8.so.*|libffi.so.*|\
            libdbus-1.so.*|libsystemd.so.*|libcap.so.*|libgcrypt.so.*|\
            libgpg-error.so.*|liblzma.so.*|libmount.so.*|libblkid.so.*|\
            libselinux.so.*|libuuid.so.*|libcom_err.so.*|libkeyutils.so.*)
            ;;
            # linuxdeploy excludes this base-system ABI to avoid GnuTLS/GMP conflicts.
            libgmp.so.10)
            ;;
            *)
            echo "dependency is resolved only from the runner or is not allowlisted, not the AppDir: $soname -> ${resolved:-<unresolved>} (required by $elf)" >&2
            return 1
            ;;
        esac
    done <<< "$report"
}

while IFS= read -r -d '' elf; do
    check_runtime_closure "$elf"
done < <(find "$appdir" -type f \( -name '*.so*' -o -name BrockDJ \) -print0)

[[ -n "$(find "$appdir" -type f -name 'libkeyfinder.so*' -print -quit)" ]] || {
    echo "libkeyfinder runtime is missing from AppDir" >&2
    exit 1
}
[[ -n "$(find "$appdir" -type f -name 'libtag.so*' -print -quit)" ]] || {
    echo "TagLib runtime is missing from AppDir" >&2
    exit 1
}
[[ -n "$(find "$appdir" -type f -name 'librubberband.so*' -print -quit)" ]] || {
    echo "RubberBand runtime is missing from AppDir" >&2
    exit 1
}
if grep -q 'libonnxruntime\.so' <<< "$binary_dependencies"; then
    [[ -n "$(find "$appdir" -type f -name 'libonnxruntime.so*' -print -quit)" ]] || {
        echo "ONNX Runtime is missing from the AppDir" >&2
        exit 1
    }
    mkdir -p "$appdir/usr/share/doc/BrockDJ/onnxruntime"
    cp "$ort_prefix/notices/LICENSE" "$ort_prefix/notices/ThirdPartyNotices.txt" \
        "$appdir/usr/share/doc/BrockDJ/onnxruntime/"
fi

beat_model="$(dirname "$binary")/models/beat_this"
for artifact in beat_this_small0.onnx manifest.json LICENSE; do
    [[ -s "$beat_model/$artifact" ]] || { echo "Missing required Beat This resource: $artifact" >&2; exit 1; }
done
mkdir -p "$appdir/usr/share/brockdj/models/beat_this"
cp "$beat_model/beat_this_small0.onnx" "$beat_model/manifest.json" "$beat_model/LICENSE" \
    "$appdir/usr/share/brockdj/models/beat_this/"

mkdir -p "$appdir/usr/share/doc/BrockDJ"
cp "$repo_root/NOTICE" "$appdir/usr/share/doc/BrockDJ/NOTICE"
cp "$repo_root/assets/licenses/libdjinterop.txt" "$appdir/usr/share/doc/BrockDJ/libdjinterop.txt"
ffmpeg_distribution="${BROCKDJ_FFMPEG_DISTRIBUTION_DIR:?Set BROCKDJ_FFMPEG_DISTRIBUTION_DIR to the share/brockdj-ffmpeg directory from install-ffmpeg-audio.sh}"
ffmpeg_prefix="$(realpath -e "$ffmpeg_distribution/../..")"
for library in avformat avcodec avutil; do
    linked_path="$(awk -v prefix="lib$library.so." 'index($1, prefix) == 1 && $2 == "=>" { print $3; exit }' <<< "$binary_dependencies")"
    if [[ -z "$linked_path" || "$(realpath -e "$linked_path")" != "$ffmpeg_prefix"/lib/* ]]; then
        echo "BrockDJ must link the pinned FFmpeg runtime for AppImage packaging: lib$library" >&2
        exit 1
    fi
done
mkdir -p "$appdir/usr/share/doc/BrockDJ/ffmpeg"
cp "$ffmpeg_distribution/"{COPYING.LGPLv2.1,LICENSE.md,configure.txt,ffmpeg-source.sha256,install-ffmpeg-audio.sh,ffmpeg-*.tar.xz} \
    "$appdir/usr/share/doc/BrockDJ/ffmpeg/"

mkdir -p "$appdir/usr/share/metainfo"
cp "$repo_root/resources/packaging/net.ramsbrock.BrockDJ.metainfo.xml" \
    "$appdir/usr/share/metainfo/net.ramsbrock.BrockDJ.appdata.xml"

export LDAI_OUTPUT="$output"
export LDAI_RUNTIME_FILE="$appimage_runtime"
# The pinned appimagetool embeds an older appstreamcli that rejects metadata
# accepted by current validators. The XML is validated in workflow-lint and is
# still shipped; skip only the stale embedded validation pass.
export LDAI_NO_APPSTREAM=1
"$linuxdeploy" --appdir "$appdir" --output appimage

[[ -s "$output" ]] || { echo "AppImage was not created: $output" >&2; exit 1; }
file "$output"
extract_root="${runner_temp}/brockdj-appimage-package-smoke-${tool_arch}"
rm -rf "$extract_root"
mkdir -p "$extract_root"
(
    cd "$extract_root"
    "$output" --appimage-extract >/dev/null
)
env -u LD_LIBRARY_PATH -u LD_PRELOAD -u QTDIR -u QT_ROOT_DIR \
    -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u QML_IMPORT_PATH \
    -u QML2_IMPORT_PATH QT_QPA_PLATFORM=offscreen BROCKDJ_RHI_BACKEND=auto \
    BROCKDJ_CI_M4A_FIXTURES="$repo_root/tests/audio/fixtures/m4a" \
    "$extract_root/squashfs-root/AppRun" --ci-smoke-test
env -u LD_LIBRARY_PATH -u LD_PRELOAD -u QT_PLUGIN_PATH -u QML_IMPORT_PATH \
    -u BROCKDJ_BEAT_THIS_SMALL_PATH "$extract_root/squashfs-root/AppRun" --beat-this-smoke
env -u LD_LIBRARY_PATH -u LD_PRELOAD -u QT_PLUGIN_PATH -u QML_IMPORT_PATH \
    BROCKDJ_LINKSEG_FIXTURES="$repo_root/tests/analysis/fixtures/linkseg" \
    "$extract_root/squashfs-root/AppRun" --linkseg-smoke
