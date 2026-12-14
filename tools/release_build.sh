#!/usr/bin/env bash
# Builds, tests, packages and verifies the release archives for one target.
#
# Usage: tools/release_build.sh TARGET [all|enhanced|classic] [CMAKE_ARGS...]
#   TARGET  linux-x64, linux-arm64, windows-x64, macos-x64 or macos-arm64.
#           windows-x64 cross-compiles with MinGW-w64 on Linux (no tests; Wine checks the archives).
# BOF3_PACKAGE_VERSION overrides the CMake version.
# Archives land in out/.
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 TARGET [all|enhanced|classic] [CMAKE_ARGS...]" >&2
    exit 2
fi
cd "$(dirname "$0")/.."
target="$1"
flavor="${2:-all}"

args=(-DBOF3_GAME=ON -DBOF3_PK4=ON -DCMAKE_BUILD_TYPE=Release
      "-DBOF3_LTO_JOBS=${BOF3_LTO_JOBS:-2}" "-DBOF3_LINK_JOBS=${BOF3_LINK_JOBS:-1}"
      "-DBOF3_PACKAGE_VERSION=${BOF3_PACKAGE_VERSION:-}" "${@:3}")

cross=0
case "$target" in
    linux-x64)
        preset=linux-x64-release
        args+=("-DCMAKE_C_FLAGS=-march=x86-64 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
        export BOF3_CHECK_BASELINE_CPU=1
        ;;
    linux-arm64)
        preset=linux-arm64-release
        args+=("-DCMAKE_C_FLAGS=-march=armv8-a -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=armv8-a -mtune=generic")
        ;;
    macos-x64)
        preset=macos-x64
        args+=("-DCMAKE_C_FLAGS=-march=x86-64 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
        ;;
    macos-arm64) preset=macos-arm64 ;;
    windows-x64)
        preset=windows-x64-mingw
        args+=("-DCMAKE_C_FLAGS=-march=x86-64 -mtune=generic" "-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
        if [ "$(uname -s)" = Linux ]; then
            cross=1
        fi
        ;;
    *)
        echo "Unknown target '$target'" >&2
        exit 2
        ;;
esac

build="build/$preset"
if [ "$cross" = 1 ]; then
    build=build/mingw
    triple=x86_64-w64-mingw32
    cmake -S . -B "$build" -G Ninja \
        -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
        -DCMAKE_C_COMPILER="$triple-gcc" -DCMAKE_CXX_COMPILER="$triple-g++" \
        -DCMAKE_RC_COMPILER="$triple-windres" -DCMAKE_CROSSCOMPILING_EMULATOR=wine \
        -DCMAKE_FIND_ROOT_PATH="/usr/$triple" -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
        -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY "${args[@]}"
    cmake --build "$build" --target bof3-classic bof3_classic_game_module bof3-enhanced bof3_game_module
else
    cmake --preset "$preset" "${args[@]}"
    cmake --build --preset "$preset"
    cmake --build --preset "$preset" --target all_verify_interface_header_sets
    ctest --preset "$preset" --output-on-failure
fi

version="${BOF3_PACKAGE_VERSION:-$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")}"
extension=tar.gz
if [ "$target" = windows-x64 ]; then extension=zip; fi
archives=()
for edition in classic enhanced; do
    if [ "$flavor" = all ] || [ "$flavor" = "$edition" ]; then
        archives+=("$PWD/$build/dist/bof3-$edition-$version-$target.$extension")
    fi
done

mkdir -p out
printf '%s\n' "${archives[@]}" > "$build/expected.txt"
tools/package.sh "$build" "$flavor" > "$build/archives.txt"
diff -u "$build/expected.txt" "$build/archives.txt"
for archive in "${archives[@]}"; do
    test -s "$archive"
    tools/verify-release.sh "$archive"
    cp "$archive" out/
done

# A new install time must not change the bytes of either archive.
touch -t 200001010000 "$build/NOTICE" "$build/NOTICE-game"
tools/package.sh "$build" "$flavor" > "$build/archives.txt"
diff -u "$build/expected.txt" "$build/archives.txt"
for archive in "${archives[@]}"; do
    copy="out/$(basename "$archive")"
    cmake -E compare_files "$archive" "$copy"
    cmake -E sha256sum "$copy"
done
