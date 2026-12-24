#!/usr/bin/env bash
# Builds, tests, packages and verifies the release archives for one target.
#
# Usage: tools/release_build.sh [--split-symbols] TARGET [enhanced] [CMAKE_ARGS...]
#   TARGET           linux-x64, windows-x86, windows-x64 or macos-arm64.
#                    Windows targets cross-compile with MinGW-w64 on Linux (no tests; Wine checks the archives).
#   --split-symbols  Optional (Linux ELF only): extract .debug files into out/symbols/,
#                    strip debug info, attach .gnu_debuglink, and write SHA-256 sums.
# BOF3_PACKAGE_VERSION overrides the CMake version.
# Archives land in out/.
set -euo pipefail

split_symbols=0
positional=()
cmake_extra=()
for arg in "$@"; do
    if [ "$arg" = "--split-symbols" ]; then
        split_symbols=1
    elif [ "${#positional[@]}" -lt 2 ] && [[ "$arg" != -* ]]; then
        positional+=("$arg")
    else
        cmake_extra+=("$arg")
    fi
done

if [ "${#positional[@]}" -lt 1 ]; then
    echo "Usage: $0 [--split-symbols] TARGET [enhanced] [CMAKE_ARGS...]" >&2
    exit 2
fi
cd "$(dirname "$0")/.."
target="${positional[0]}"
if [ "${positional[1]:-enhanced}" != "enhanced" ]; then
    echo "Unknown flavor '${positional[1]}' (expected enhanced)" >&2
    exit 2
fi

args=(-DBOF3_GAME=ON -DBOF3_PK4=ON -DCMAKE_BUILD_TYPE=Release
      "-DBOF3_LTO_JOBS=${BOF3_LTO_JOBS:-auto}" "-DBOF3_LINK_JOBS=${BOF3_LINK_JOBS:-1}"
      "-DBOF3_PACKAGE_VERSION=${BOF3_PACKAGE_VERSION:-}")
if [ "${#cmake_extra[@]}" -gt 0 ]; then
    args+=("${cmake_extra[@]}")
fi

cross=0
triple=""
processor=""
cross_build=""
case "$target" in
    linux-x64)
        preset=linux-x64-release
        args+=("-DCMAKE_C_FLAGS=-march=x86-64 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
        ;;
    macos-arm64) preset=macos-arm64 ;;
    windows-x86)
        preset=windows-x86-mingw
        args+=("-DCMAKE_C_FLAGS=-march=i686 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=i686 -mtune=generic")
        if [ "$(uname -s)" = Linux ]; then
            cross=1
            triple=i686-w64-mingw32
            processor=x86
            cross_build=build/mingw-x86
        fi
        ;;
    windows-x64)
        preset=windows-x64-mingw
        args+=("-DCMAKE_C_FLAGS=-march=x86-64 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
        if [ "$(uname -s)" = Linux ]; then
            cross=1
            triple=x86_64-w64-mingw32
            processor=x86_64
            cross_build=build/mingw
        fi
        ;;
    *)
        echo "Unknown target '$target'" >&2
        exit 2
        ;;
esac

build="build/$preset"
if [ "$cross" = 1 ]; then
    build="$cross_build"
    cmake -S . -B "$build" -G Ninja \
        -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR="$processor" \
        -DCMAKE_C_COMPILER="$triple-gcc" -DCMAKE_CXX_COMPILER="$triple-g++" \
        -DCMAKE_RC_COMPILER="$triple-windres" -DCMAKE_CROSSCOMPILING_EMULATOR=wine \
        -DCMAKE_FIND_ROOT_PATH="/usr/$triple" -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
        -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY "${args[@]}"
    cmake --build "$build" --target bof3-enhanced bof3_game_module bof3-launcher
else
    cmake --preset "$preset" "${args[@]}"
    cmake --build --preset "$preset" --target bof3-enhanced bof3_game_module bof3-launcher bof3_test_bad_abi_game_module bof3_test_no_entry_game_module all_verify_interface_header_sets
    ctest --preset "$preset" --output-on-failure -R "^(game_module_runtime_test|missing_disc_test)$"
fi

version="${BOF3_PACKAGE_VERSION:-$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")}"
extension=tar.gz
case "$target" in windows-x86|windows-x64) extension=zip ;; esac
archives=("$PWD/$build/dist/bof3-enhanced-$version-$target.$extension")

split_elf_symbols() {
    local build_dir="$1"
    local out_dir="$2"
    local sym_dir="$out_dir/symbols"
    if ! command -v objcopy >/dev/null 2>&1; then
        echo "--split-symbols requires objcopy on Linux" >&2
        return 1
    fi
    if ! command -v readelf >/dev/null 2>&1; then
        echo "--split-symbols requires readelf on Linux" >&2
        return 1
    fi
    mkdir -p "$sym_dir"
    local sums_file="$sym_dir/SHA256SUMS"
    : > "$sums_file"
    local found=0
    local bin base dbg
    for bin in "$build_dir"/bin/*; do
        [ -f "$bin" ] || continue
        case "$bin" in *.debug | *.map) continue ;; esac
        readelf -h "$bin" >/dev/null 2>&1 || continue
        base="$(basename "$bin")"
        dbg="$sym_dir/$base.debug"
        if ! readelf -S "$bin" 2>/dev/null | grep -q '[[:space:]]\.gnu_debuglink'; then
            objcopy --only-keep-debug "$bin" "$dbg"
            objcopy --strip-debug "$bin"
            objcopy --add-gnu-debuglink="$dbg" "$bin"
        fi
        sha256sum "$bin" >> "$sums_file"
        if [ -f "$dbg" ]; then
            (cd "$sym_dir" && sha256sum "$base.debug") >> "$sums_file"
        fi
        found=$((found + 1))
    done
    if [ "$found" -eq 0 ]; then
        echo "--split-symbols found no ELF binaries in $build_dir/bin" >&2
        return 1
    fi
}

mkdir -p out
if [ "$split_symbols" = 1 ]; then
    if [ "$cross" = 0 ] && [ "$(uname -s)" = Linux ]; then
        split_elf_symbols "$build" out
    else
        echo "Note: --split-symbols is only supported for native Linux ELF builds; skipping." >&2
    fi
fi
printf '%s\n' "${archives[@]}" > "$build/expected.txt"
tools/package.sh "$build" enhanced > "$build/archives.txt"
diff -u "$build/expected.txt" "$build/archives.txt"
for archive in "${archives[@]}"; do
    test -s "$archive"
    tools/verify_release.sh "$archive"
    cp "$archive" out/
done

# A new install time must not change the bytes of either archive.
touch -t 200001010000 "$build/NOTICE" "$build/NOTICE-game"
tools/package.sh "$build" enhanced > "$build/archives.txt"
diff -u "$build/expected.txt" "$build/archives.txt"
for archive in "${archives[@]}"; do
    copy="out/$(basename "$archive")"
    cmake -E compare_files "$archive" "$copy"
    cmake -E sha256sum "$copy"
done
