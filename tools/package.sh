#!/usr/bin/env bash
# Packages a configured and built CMake tree into release archives with CPack.
#
# Usage: tools/package.sh BUILD_DIR [enhanced]
#   enhanced    bof3-enhanced with the port's enhancements, README.md and NOTICE.
# Archives land in BUILD_DIR/dist; their paths are printed one per line on stdout.
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "Usage: $0 BUILD_DIR [enhanced]" >&2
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

build_dir="$(cd "$1" && pwd)"
edition="${2:-enhanced}"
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
engine_notice_args=(--scope engine ${decomp_args[@]+"${decomp_args[@]}"} ${extra_notice_args[@]+"${extra_notice_args[@]}"})
if grep -q '^BOF3_SDL:BOOL=OFF$' "$build_dir/CMakeCache.txt" 2>/dev/null; then
    engine_notice_args+=(--no-sdl)
fi
python3 "$(dirname "$0")/notices.py" "${engine_notice_args[@]}" --check "$build_dir/NOTICE" >&2
python3 "$(dirname "$0")/notices.py" --scope game ${decomp_args[@]+"${decomp_args[@]}"} --check "$build_dir/NOTICE-game" >&2

case "$(sed -n 's/^set(CPACK_GENERATOR "\(.*\)")$/\1/p' "$enhanced_config")" in
    ZIP) extension=zip ;;
    TGZ) extension=tar.gz ;;
    *) echo "Unsupported CPack archive generator in $enhanced_config" >&2; exit 1 ;;
esac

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
    if [ -s "$archive" ]; then
        python3 "$(dirname "$0")/recompress_archive.py" "$archive" >&2
        python3 "$(dirname "$0")/check_release_assets.py" "$archive" >&2
    fi
    printf '%s\n' "$archive"
}

package_edition enhanced "$enhanced_config"
