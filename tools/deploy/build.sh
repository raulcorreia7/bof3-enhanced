# shellcheck shell=bash
# Build, CPack packaging and archive verification for every desktop platform.

generic_arch_flags() {
    case "$PLATFORM" in
        linux-x64 | windows-x64 | macos-x64) printf '%s\n' '-march=x86-64 -mtune=generic' ;;
        linux-arm64) printf '%s\n' '-march=armv8-a -mtune=generic' ;;
        macos-arm64 | windows-x64-msvc) printf '' ;;
    esac
}

append_variant_flags() {
    local variant=$1
    local -n target=$2
    if [[ $variant == release ]]; then
        target+=(
            -DCMAKE_BUILD_TYPE=Release
            "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG"
            "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG"
        )
    else
        target+=(
            -DCMAKE_BUILD_TYPE=Debug
            "-DCMAKE_C_FLAGS_DEBUG=-Og -g -fno-omit-frame-pointer"
            "-DCMAKE_CXX_FLAGS_DEBUG=-Og -g -fno-omit-frame-pointer"
        )
    fi
    local flags
    flags=$(generic_arch_flags)
    [[ -n $flags ]] && target+=("-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags")
}

build_variant() {
    local variant=$1
    if platform_uses_container; then
        build_in_container "$variant"
    else
        build_on_host "$variant"
    fi
}

build_in_container() {
    local variant=$1 rel commit script=""
    local -a configure build_cmd
    BUILD_DIR=$(build_dir "$variant")
    rel=${BUILD_DIR#"$REPO_ROOT"/}
    case "$PLATFORM" in
        linux-x64)
            local preset
            preset=$(preset_for "$variant")
            printf 'Building %s Linux x64 (%s) in %s...\n' "$variant" "$preset" "$CONTAINER"
            configure=(cmake --preset "$preset" -B "$rel" -DBOF3_DECOMP_DIR=/src/third_party/bof3-decomp)
            commit=$(git_commit) || true
            [[ -n $commit ]] && configure+=("-DBOF3_BUILD_COMMIT=$commit")
            local flags
            flags=$(generic_arch_flags)
            [[ $variant == release ]] && configure+=("-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags")
            if [[ ${DEPLOY_NO_LTO:-0} == 1 ]]; then
                configure+=(-DBOF3_LTO=OFF)
            fi
            if [[ ${DEPLOY_SYMBOLS:-0} == 1 ]]; then
                configure+=("-DCMAKE_C_FLAGS_RELEASE=-O2 -g -DNDEBUG" "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -g -DNDEBUG")
            fi
            ;;
        linux-arm64)
            printf 'Building %s Linux arm64 (aarch64 cross) in %s...\n' "$variant" "$CONTAINER"
            configure=(
                cmake -S . -B "$rel" -G Ninja
                -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64
                -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++
                -DCMAKE_LIBRARY_ARCHITECTURE=aarch64-linux-gnu
                -DCMAKE_FIND_ROOT_PATH=/
                -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER
                -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY
                -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY
                -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY
                -DBOF3_GAME=ON -DBOF3_PK4=ON
                -DBOF3_DECOMP_DIR=/src/third_party/bof3-decomp
            )
            append_variant_flags "$variant" configure
            commit=$(git_commit) || true
            [[ -n $commit ]] && configure+=("-DBOF3_BUILD_COMMIT=$commit")
            script=$'export PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig\nexport PKG_CONFIG_SYSROOT_DIR=/\n'
            ;;
        windows-x64-msvc)
            printf 'Building %s Windows x64 (MSVC via Wine) in %s...\n' "$variant" "$CONTAINER"
            configure=(
                cmake --preset windows-x64-msvc-wine -B "$rel"
                -DBOF3_DECOMP_DIR=/src/third_party/bof3-decomp
                -DZLIB_INCLUDE_DIR=/opt/zlib-msvc/include
                -DZLIB_LIBRARY=/opt/zlib-msvc/lib/zlib.lib
                -DCMAKE_CXX_FLAGS=/wd4459
                "-DCMAKE_BUILD_TYPE=$([[ $variant == release ]] && printf Release || printf Debug)"
            )
            commit=$(git_commit) || true
            [[ -n $commit ]] && configure+=("-DBOF3_BUILD_COMMIT=$commit")
            script=$'export PATH="/opt/msvc/bin/x64:$PATH"\nexport WINEPREFIX="$HOME/.wine"\nexport WINEDEBUG=-all\n'
            ;;
        windows-x64)
            printf 'Building %s Windows x64 (MinGW cross) in %s...\n' "$variant" "$CONTAINER"
            configure=(
                cmake -S . -B "$rel" -G Ninja
                -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64
                -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc
                -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++
                -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres
                -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32
                -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER
                -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY
                -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY
                -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY
                -DBOF3_GAME=ON -DBOF3_PK4=ON
                -DBOF3_DECOMP_DIR=/src/third_party/bof3-decomp
            )
            append_variant_flags "$variant" configure
            commit=$(git_commit) || true
            [[ -n $commit ]] && configure+=("-DBOF3_BUILD_COMMIT=$commit")
            ;;
        *)
            die "container builds are not supported for $PLATFORM"
            ;;
    esac
    build_cmd=(cmake --build "$rel" --target bof3-enhanced bof3_game_module bof3-launcher -j "$JOBS")
    script+='mkdir -p "${CCACHE_DIR:-/ccache}"'$'\n'
    local want_lto=ON
    [[ ${DEPLOY_NO_LTO:-0} == 1 ]] && want_lto=OFF
    local want_commit=${commit:-}
    script+="if [[ ! -f $(printf '%q' "$rel/build.ninja") ]] || ! grep -qxF 'BOF3_LTO:BOOL=${want_lto}' $(printf '%q' "$rel/CMakeCache.txt") 2>/dev/null || ! grep -qxF 'BOF3_BUILD_COMMIT:STRING=${want_commit}' $(printf '%q' "$rel/CMakeCache.txt") 2>/dev/null; then"$'\n'
    script+="  $(quote_command "${configure[@]}")"$'\n'
    script+="fi"$'\n'
    script+="$(quote_command "${build_cmd[@]}")"
    if [[ ${DEPLOY_SYMBOLS:-0} == 1 && $variant == release && $PLATFORM == linux-* ]]; then
        local rel_bin rel_dist
        rel_bin=$(printf '%q' "$rel/bin/")
        rel_dist=$(printf '%q' "$rel/dist/")
        script+=$'\n'
        script+="mkdir -p $rel_dist"$'\n'
        script+=$'for b in bof3-enhanced game.so; do\n'
        script+="  p=$rel_bin\$b"$'\n'
        script+=$'  if [[ -f "$p" ]] && readelf -S "$p" 2>/dev/null | grep -q "debug_info"; then\n'
        script+="    objcopy --only-keep-debug \"\$p\" $rel_dist\${b}.debug"$'\n'
        script+=$'    objcopy --strip-debug "$p"\n'
        script+="    objcopy --add-gnu-debuglink=$rel_dist\${b}.debug \"\$p\" 2>/dev/null || true"$'\n'
        script+=$'  fi\n'
        script+=$'done\n'
    fi
    run_docker "$script" || die "build failed in $CONTAINER"
}

build_on_host() {
    local variant=$1 preset rel decomp commit
    case "$PLATFORM" in
        macos-*)
            [[ $(uname -s) == Darwin ]] ||
                die "macOS targets require a macOS host (run this command on a Mac)"
            ;;
        windows-x64)
            [[ $(uname -s) == MINGW* || $(uname -s) == MSYS* || $(uname -s) == CYGWIN* ]] ||
                die "Windows native builds run on Windows/MSYS2; omit --native on Linux to cross-build in Docker"
            ;;
        windows-x64-msvc)
            [[ $(uname -s) != Linux ]] ||
                die "MSVC builds run in Docker on Linux; omit --native to use the msvc-wine image"
            ;;
        linux-arm64)
            [[ $(uname -m) == aarch64 || $(uname -m) == arm64 ]] ||
                die "Linux arm64 native builds need an arm64 host; omit --native on x64 to cross-build in Docker"
            ;;
    esac
    preset=$(platform_preset "$variant")
    BUILD_DIR=$(build_dir "$variant")
    rel=${BUILD_DIR#"$REPO_ROOT"/}
    decomp="$REPO_ROOT/third_party/bof3-decomp"
    printf 'Building %s %s (%s) on this host...\n' "$variant" "$PLATFORM" "$preset"
    local -a configure
    configure=(
        cmake --preset "$preset" -B "$rel"
        "-DBOF3_DECOMP_DIR=$decomp"
        "-DCMAKE_BUILD_TYPE=$([[ $variant == release ]] && printf Release || printf Debug)"
    )
    commit=$(git_commit) || true
    [[ -n $commit ]] && configure+=("-DBOF3_BUILD_COMMIT=$commit")
    local flags
    flags=$(generic_arch_flags)
    if [[ $variant == release ]]; then
        [[ -n $flags ]] && configure+=("-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags")
    fi
    (cd "$REPO_ROOT" && "${configure[@]}") || die "configure failed"
    (cd "$REPO_ROOT" && cmake --build "$rel" --target bof3-enhanced bof3_game_module bof3-launcher -j "$JOBS") ||
        die "build failed"
}

verify_archive() {
    local archive=$1 output last script
    if platform_uses_container; then
        script=""
        case "$PLATFORM" in
            linux-arm64)
                # Cross-compiled arm64 archives are verified statically; runtime smoke tests run on a native arm64 host.
                script=$'export BOF3_VERIFY_SKIP_EXEC=1\n'
                ;;
            windows-x64)
                script=$'export VERIFY_WINE=/usr/lib/wine/wine64\nexport WINEDEBUG=-all\n'
                ;;
            windows-x64-msvc)
                script=$'export VERIFY_WINE=/usr/bin/wine\nexport WINEDEBUG=-all\n'
                ;;
        esac
        script+="$(quote_command bash tools/verify_release.sh "$(repo_relative "$archive")")"
        output=$(run_docker_capture "$script") || die "archive verification failed: $(basename "$archive")"
    else
        output=$(cd "$REPO_ROOT" && bash "$SCRIPT_DIR/verify_release.sh" "$archive") ||
            die "archive verification failed: $(basename "$archive")"
    fi
    last=$(printf '%s\n' "$output" | awk 'NF { line = $0 } END { print line }')
    printf 'Verified %s: %s\n' "$(basename "$archive")" "${last:-ok}"
}

package_variant() {
    local variant=$1
    build_variant "$variant"
    if platform_uses_container; then
        printf 'Packaging %s %s with CPack in %s...\n' "$variant" "$PLATFORM" "$CONTAINER"
        run_docker "$(quote_command bash tools/package.sh "$(repo_relative "$BUILD_DIR")")" ||
            die "packaging failed in $CONTAINER"
    else
        printf 'Packaging %s %s with CPack on this host...\n' "$variant" "$PLATFORM"
        (cd "$REPO_ROOT" && bash "$SCRIPT_DIR/package.sh" "$BUILD_DIR") || die "packaging failed"
    fi
    PACKAGED_ARCHIVE=$(find_archive "$BUILD_DIR")
    verify_archive "$PACKAGED_ARCHIVE"
    printf 'Packaged %s\n' "$(display_path "$PACKAGED_ARCHIVE")"
}

repo_relative() {
    local path=$1
    [[ $path == "$REPO_ROOT"/* ]] || die "path is outside checkout: $path"
    printf '%s\n' "${path#"$REPO_ROOT"/}"
}
