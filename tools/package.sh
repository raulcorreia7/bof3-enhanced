#!/usr/bin/env bash
# Packages a configured and built CMake tree into release archives with CPack, or packages a
# standalone game-module hotfix archive with --game-only.
#
# Usage: tools/package.sh [--game-only] BUILD_DIR [enhanced]
#   --game-only Package only the game shared library and NOTICE-game as
#               bof3-game-<version>-abi<N>-<target>.(tar.gz|zip).
#   enhanced    bof3-enhanced with the port's enhancements, README.md and NOTICE.
# Archives land in BUILD_DIR/dist; their paths are printed one per line on stdout.
set -euo pipefail

game_only=0
positional=()
for arg in "$@"; do
    case "$arg" in
        --game-only) game_only=1 ;;
        -h|--help)
            echo "Usage: $0 [--game-only] BUILD_DIR [enhanced]" >&2
            exit 0
            ;;
        -*)
            echo "Unknown option '$arg'" >&2
            echo "Usage: $0 [--game-only] BUILD_DIR [enhanced]" >&2
            exit 2
            ;;
        *) positional+=("$arg") ;;
    esac
done

if [ "${#positional[@]}" -lt 1 ] || [ "${#positional[@]}" -gt 2 ]; then
    echo "Usage: $0 [--game-only] BUILD_DIR [enhanced]" >&2
    exit 2
fi

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH="$(git -C "$repo_root" log -1 --format=%ct 2>/dev/null || true)"
fi
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH="$(date -u +%s)"
fi
export SOURCE_DATE_EPOCH

build_dir="$(cd "${positional[0]}" && pwd)"
edition="${positional[1]:-enhanced}"
enhanced_config="$build_dir/CPackConfig.cmake"
dist="$build_dir/dist"

case "$edition" in
    all | enhanced) ;;
    *)
        echo "Unknown edition '$edition' (want enhanced)" >&2
        exit 2
        ;;
esac
if [ ! -f "$enhanced_config" ]; then
    echo "No CPackConfig.cmake in $build_dir; configure and build it first" >&2
    exit 1
fi

# CPack can run against an older build without rebuilding the notice target.
decomp_args=()
decomp_dir="$(sed -n 's/^BOF3_DECOMP_DIR:[^=]*=//p' "$build_dir/CMakeCache.txt" 2>/dev/null || true)"
if [ -n "$decomp_dir" ]; then
    decomp_args+=(--decomp "$decomp_dir")
fi
extra_notice_args=()
psyz_dir="$(sed -n 's/^BOF3_PSYZ_DIR:[^=]*=//p' "$build_dir/CMakeCache.txt" 2>/dev/null || true)"
if [ -n "$psyz_dir" ]; then
    extra_notice_args+=(--psyz "$psyz_dir")
fi
sdl_dir="$(sed -n 's/^BOF3_SDL_DIR:[^=]*=//p' "$build_dir/CMakeCache.txt" 2>/dev/null || true)"
if [ -n "$sdl_dir" ] && [ -f "$sdl_dir/LICENSE.txt" ]; then
    extra_notice_args+=(--sdl "$sdl_dir")
fi

python3 "$(dirname "$0")/notices.py" --scope game ${decomp_args[@]+"${decomp_args[@]}"} --check "$build_dir/NOTICE-game" >&2

case "$(sed -n 's/^set(CPACK_GENERATOR "\(.*\)")$/\1/p' "$enhanced_config")" in
    ZIP) extension=zip ;;
    TGZ) extension=tar.gz ;;
    *) echo "Unsupported CPack archive generator in $enhanced_config" >&2; exit 1 ;;
esac

package_game_only() {
    local pkg_name version target abi_version module_name module_path base archive
    pkg_name="$(sed -n 's/^set(CPACK_PACKAGE_FILE_NAME "\(.*\)")$/\1/p' "$enhanced_config")"
    version="${BOF3_PACKAGE_VERSION:-$(sed -n 's/^set(CPACK_PACKAGE_VERSION "\(.*\)")$/\1/p' "$enhanced_config")}"
    if [ -z "$version" ]; then
        version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt" 2>/dev/null || true)"
    fi
    target="${BOF3_PACKAGE_TARGET:-}"
    if [ -z "$target" ] && [[ "$pkg_name" == "bof3-enhanced-${version}-"* ]]; then
        target="${pkg_name#bof3-enhanced-${version}-}"
    fi
    if [ -z "$version" ] || [ -z "$target" ]; then
        echo "Could not resolve version/target from $enhanced_config" >&2
        return 1
    fi
    abi_version="$(sed -n 's/.*kGameModuleABIVersion[[:space:]]*=[[:space:]]*\([0-9][0-9]*\)U.*/\1/p' "$repo_root/src/sdk/runtime/game_module.h" | head -n 1)"
    if [ -z "$abi_version" ]; then
        echo "Could not resolve kGameModuleABIVersion from src/sdk/runtime/game_module.h" >&2
        return 1
    fi
    case "$target" in
        windows-*) module_name="game.dll" ;;
        macos-*) module_name="game.dylib" ;;
        *) module_name="game.so" ;;
    esac
    module_path="$build_dir/bin/$module_name"
    if [ ! -f "$module_path" ]; then
        echo "Game module binary not found at $module_path; build bof3_game_module first" >&2
        return 1
    fi
    mkdir -p "$dist"
    base="bof3-game-${version}-abi${abi_version}-${target}"
    archive="$dist/${base}.${extension}"
    TZ=UTC python3 - "$archive" "$base" "$module_path" "$module_name" "$build_dir/NOTICE-game" "$SOURCE_DATE_EPOCH" <<'PY'
import gzip
import os
import sys
import tarfile
import time
import zipfile
from pathlib import Path

archive_path = Path(sys.argv[1])
root_dir = sys.argv[2]
module_path = Path(sys.argv[3])
module_name = sys.argv[4]
notice_path = Path(sys.argv[5])
epoch = int(sys.argv[6])

entries = sorted(
    [
        (f"{root_dir}/NOTICE-game", notice_path, 0o644),
        (f"{root_dir}/{module_name}", module_path, 0o755),
    ],
    key=lambda item: item[0],
)

if archive_path.suffix == ".zip":
    zip_epoch = max(epoch, 315532800)  # 1980-01-01T00:00:00Z minimum for ZIP
    dt = time.gmtime(zip_epoch)[:6]
    with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for arcname, src, mode in entries:
            info = zipfile.ZipInfo(arcname, date_time=dt)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3  # Unix external attributes
            info.external_attr = (0o100000 | mode) << 16
            zf.writestr(info, src.read_bytes())
else:
    with archive_path.open("wb") as raw_out:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_out, compresslevel=9, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tf:
                for arcname, src, mode in entries:
                    data = src.read_bytes()
                    info = tarfile.TarInfo(arcname)
                    info.size = len(data)
                    info.mtime = epoch
                    info.mode = mode
                    info.uid = 0
                    info.gid = 0
                    info.uname = ""
                    info.gname = ""
                    with src.open("rb") as fsrc:
                        tf.addfile(info, fsrc)
PY
    python3 "$repo_root/tools/check_release_assets.py" "$archive" >&2
    printf '%s\n' "$archive"
}

if [ "$game_only" = 1 ]; then
    package_game_only
    exit 0
fi

engine_notice_args=(--scope engine ${decomp_args[@]+"${decomp_args[@]}"} ${extra_notice_args[@]+"${extra_notice_args[@]}"})
if grep -q '^BOF3_SDL:BOOL=OFF$' "$build_dir/CMakeCache.txt" 2>/dev/null; then
    engine_notice_args+=(--no-sdl)
fi
python3 "$(dirname "$0")/notices.py" "${engine_notice_args[@]}" --check "$build_dir/NOTICE" >&2

package_edition() {
    local name="$1" config="$2" base archive
    if [ ! -f "$config" ]; then
        echo "$config is missing; reconfigure $build_dir" >&2
        return 1
    fi
    base="$(sed -n 's/^set(CPACK_PACKAGE_FILE_NAME "\(.*\)")$/\1/p' "$config")"
    if [[ "$base" != "bof3-$name-"* ]]; then
        echo "Expected a bof3-$name package name in $config" >&2
        return 1
    fi

    # ZIP records local time and cannot represent dates before 1980-01-01.
    TZ=UTC cpack --config "$config" -B "$dist" >&2
    archive="$dist/$base.$extension"
    if [ ! -f "$archive" ]; then
        echo "CPack did not create $archive" >&2
        return 1
    fi
    printf '%s\n' "$archive"
}

package_edition enhanced "$enhanced_config"
