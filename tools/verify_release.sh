#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 ARCHIVE_OR_DIR [DISC_PATH]" >&2
    exit 2
fi

PKG_PATH="$1"
DISC_PATH="${2:-${BOF3_DISC:-}}"

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/bof3-verify-XXXXXX")"
cleanup() {
    rm -rf "$STAGE_DIR"
}
trap cleanup EXIT

step() {
    printf '[verify_release] %s\n' "$*" >&2
}

step "extract: $PKG_PATH"
if [ -d "$PKG_PATH" ]; then
    ROOT_DIR="$(cd "$PKG_PATH" && pwd)"
elif [[ "$PKG_PATH" == *.tar.gz || "$PKG_PATH" == *.tgz ]]; then
    tar -xzf "$PKG_PATH" -C "$STAGE_DIR"
    ROOT_DIR="$(find "$STAGE_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
    [ -n "$ROOT_DIR" ] || ROOT_DIR="$STAGE_DIR"
elif [[ "$PKG_PATH" == *.zip ]]; then
    unzip -q "$PKG_PATH" -d "$STAGE_DIR"
    ROOT_DIR="$(find "$STAGE_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
    [ -n "$ROOT_DIR" ] || ROOT_DIR="$STAGE_DIR"
else
    echo "Unsupported package path: $PKG_PATH" >&2
    exit 2
fi

PKG_BASENAME="$(basename "$PKG_PATH")"
EDITION=enhanced
GUIDE=README.md
OTHER_EDITION=classic
ATTRIBUTION=stb

EXE=""
if [ -e "$ROOT_DIR/bof3-$EDITION.exe" ]; then
    EXE=".exe"
fi
BIN_NAME="bof3-$EDITION$EXE"
LAUNCHER_NAME="bof3-launcher$EXE"

if [ -n "$EXE" ]; then
    GAME_MOD_NAME="game.dll"
elif [[ "$PKG_BASENAME" == *-macos-*.tar.gz || "$(uname -s)" == Darwin ]]; then
    GAME_MOD_NAME="game.dylib"
else
    GAME_MOD_NAME="game.so"
fi

step "assets: required files, steam assets, disc & movie guards"
for req in "$BIN_NAME" "$LAUNCHER_NAME" "$GAME_MOD_NAME" "$GUIDE" NOTICE NOTICE-game; do
    if [ ! -f "$ROOT_DIR/$req" ]; then
        echo "Missing required file in package: $req" >&2
        exit 1
    fi
done

required_steam_assets=(
    bof3-enhanced.desktop
    bof3.ico
    bof3.icns
    app-icon-184x184.jpg
    icon-16.png
    icon-24.png
    icon-32.png
    icon-48.png
    icon-64.png
    icon-128.png
    icon-256.png
    icon-512.png
    icon-1024.png
    capsule-460x215.png
    capsule-920x430.png
    capsule-keyart-460x215.png
    capsule-keyart-920x430.png
    capsule-small-462x174.png
    capsule-main-1232x706.png
    capsule-vertical-748x896.png
    library-capsule-600x900.png
    library-hero-3840x1240.png
    library-logo-1280x720.png
)
for asset in "${required_steam_assets[@]}"; do
    if [ ! -s "$ROOT_DIR/steam/$asset" ]; then
        echo "Missing required Steam/desktop asset in package: steam/$asset" >&2
        exit 1
    fi
done
if [ -n "$(find "$ROOT_DIR/steam" -mindepth 1 -type d -print -quit)" ]; then
    echo "Unexpected nested directory inside package steam/" >&2
    exit 1
fi

for legacy in libgame.so libgame.dylib libgame.dll; do
    if [ -e "$ROOT_DIR/$legacy" ]; then
        echo "Unexpected legacy game module filename in package: $legacy" >&2
        exit 1
    fi
done

if [ -e "$ROOT_DIR/bof3-$OTHER_EDITION" ] || [ -e "$ROOT_DIR/bof3-$OTHER_EDITION.exe" ]; then
    echo "Unexpected executable in $EDITION package: bof3-$OTHER_EDITION" >&2
    exit 1
fi

if [[ "$PKG_BASENAME" == *-windows-x64.zip && -z "$EXE" ]]; then
    echo "Missing Windows executable in $PKG_BASENAME" >&2
    exit 1
fi

if [ ! -x "$ROOT_DIR/$BIN_NAME" ]; then
    echo "Packaged binary is not executable: $ROOT_DIR/$BIN_NAME" >&2
    exit 1
fi
if [ ! -x "$ROOT_DIR/$LAUNCHER_NAME" ]; then
    echo "Packaged launcher is not executable: $ROOT_DIR/$LAUNCHER_NAME" >&2
    exit 1
fi

DISC_HITS="$(find "$ROOT_DIR" \( -iname 'SLUS_004.22' -o -iname 'SYSTEM.CNF' -o -iname '*.cue' -o -iname '*.bin' -o -iname '*.iso' -o -path '*/BIN/*' \))"
if [ -n "$DISC_HITS" ]; then
    echo "Forbidden disc data found in package:" >&2
    echo "$DISC_HITS" >&2
    exit 1
fi

MOVIE_HITS="$(find "$ROOT_DIR" \( -iname 'opening-60fps*.zip' -o -iname 'bof3-opening-60fps*.zip' -o -iname 'opening-60fps*.pk4' -o -iname 'bof3-opening-60fps*.pk4' -o -iname 'opening-*.mpg' \))"
if [ -n "$MOVIE_HITS" ]; then
    echo "Forbidden optional opening movie asset found in package:" >&2
    echo "$MOVIE_HITS" >&2
    exit 1
fi
python3 "$(dirname "$0")/check_release_assets.py" "$PKG_PATH" >&2 || {
    echo "Release archive failed optional opening movie guard: $PKG_PATH" >&2
    exit 1
}

if ! grep -q "$ATTRIBUTION" "$ROOT_DIR/NOTICE"; then
    echo "NOTICE is missing third-party attributions (e.g. $ATTRIBUTION)" >&2
    exit 1
fi

if ! grep -q "Breath of Fire III Decompilation" "$ROOT_DIR/NOTICE-game"; then
    echo "NOTICE-game is missing Breath of Fire III Decompilation attribution" >&2
    exit 1
fi

# Release binaries ship stripped: no static symbol table or debug sections.
if [ -z "$EXE" ] && command -v readelf >/dev/null 2>&1; then
    step "elf: strip, x86-64 ISA floor, GLIBC ceiling"
    for binary in "$ROOT_DIR"/*; do
        [ -f "$binary" ] || continue
        readelf -h "$binary" >/dev/null 2>&1 || continue
        if readelf -S "$binary" | grep -qE '[[:space:]](\.symtab|\.debug_)'; then
            echo "release binary contains symbols or debug sections: $binary" >&2
            exit 1
        fi
    done
fi

# Static runtime objects can raise the ISA floor even with a generic -march.
if [[ -z "$EXE" && "$(uname -s)" == Linux && "$(uname -m)" == x86_64 &&
      "$PKG_BASENAME" != *-linux-arm64.tar.gz ]]; then
    # Ubuntu 24.04 readelf can return 1 for unrelated FDO notes even when the
    # GNU ISA property decoded successfully. Require that property on error.
    for target_bin in "$BIN_NAME" "$LAUNCHER_NAME" "$GAME_MOD_NAME"; do
        bin="$ROOT_DIR/$target_bin"
        [ -f "$bin" ] || continue
        if ! notes="$(LC_ALL=C readelf --notes "$bin")" &&
            ! grep -Fq 'ISA needed: x86-64' <<<"$notes"; then
            echo "Cannot inspect CPU requirements for $target_bin" >&2
            exit 1
        fi
        if grep -Eq 'ISA needed:.*x86-64-v[2-9]' <<<"$notes"; then
            echo "$target_bin requires more than baseline x86-64. Rebuild with a generic toolchain and runtime." >&2
            exit 1
        fi
    done
fi

if [[ -z "$EXE" && "$PKG_BASENAME" == *-linux-x64.tar.gz ]]; then
    for target_bin in "$BIN_NAME" "$LAUNCHER_NAME" "$GAME_MOD_NAME"; do
        bin="$ROOT_DIR/$target_bin"
        [ -f "$bin" ] || continue
        versions="$(LC_ALL=C readelf --version-info "$bin" 2>/dev/null |
            grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/^GLIBC_//' | sort -Vu || true)"
        newest="$(printf '%s\n' "$versions" | sed '/^$/d' | tail -n 1)"
        if [ -n "$newest" ] &&
            [ "$(printf '%s\n2.41\n' "$newest" | sort -V | tail -n 1)" != "2.41" ]; then
            echo "$target_bin requires GLIBC_$newest; SteamOS 3.8 provides GLIBC_2.41" >&2
            exit 1
        fi
    done
fi

if [[ -z "$EXE" && "$(uname -s)" == Darwin ]] && command -v lipo >/dev/null 2>&1; then
    case "$PKG_BASENAME" in
        *-macos-arm64.tar.gz) expected_arch=arm64 ;;
        *-macos-x64.tar.gz) expected_arch=x86_64 ;;
        *) expected_arch="" ;;
    esac
    for target_bin in "$BIN_NAME" "$LAUNCHER_NAME" "$GAME_MOD_NAME"; do
        bin="$ROOT_DIR/$target_bin"
        [ -f "$bin" ] || continue
        archs="$(lipo -archs "$bin")"
        if [ -n "$expected_arch" ] && [ "$archs" != "$expected_arch" ]; then
            echo "$target_bin has macOS architecture '$archs', expected '$expected_arch'" >&2
            exit 1
        fi
    done
fi

# A Windows build must have the expected PE architecture and not need unbundled MinGW DLLs.
if [ -n "$EXE" ]; then
    pe_targets=()
    for target_bin in "$BIN_NAME" "$LAUNCHER_NAME" "$GAME_MOD_NAME"; do
        bin="$ROOT_DIR/$target_bin"
        [ -f "$bin" ] && pe_targets+=("$bin")
    done
    step "pe: verifying PE32+ x86-64 headers and DLL imports ($BIN_NAME, $LAUNCHER_NAME, $GAME_MOD_NAME)"
    python3 "$(dirname "$0")/check_release_assets.py" --check-pe "${pe_targets[@]}" >&2 || exit 1
fi

# Native-only verification: cross-compiled archives are verified on a matching host.
if [ "${BOF3_VERIFY_SKIP_EXEC:-0}" = 1 ]; then
    echo "Static verification passed; runtime smoke test skipped (run on a native target host)."
    exit 0
fi

runner=()
if [ -n "${VERIFY_RUNNER:-}" ]; then
    read -r -a runner <<<"$VERIFY_RUNNER"
fi
binary=("$ROOT_DIR/$BIN_NAME")
is_wine=0
if [ -n "$EXE" ] && [ "$(uname -s)" = Linux ]; then
    if ! command -v "${VERIFY_WINE:-wine}" >/dev/null 2>&1; then
        echo "Static verification passed; runtime smoke test skipped (wine not installed)."
        exit 0
    fi
    if ! WINEPREFIX="$STAGE_DIR/wineprefix" WINEDEBUG=-all timeout 30 "${VERIFY_WINE:-wine}" cmd /c exit 0 >/dev/null 2>&1; then
        echo "Static verification passed; runtime smoke test skipped (wine unavailable or non-functional in this environment)."
        exit 0
    fi
    binary=("${VERIFY_WINE:-wine}" "$ROOT_DIR/$BIN_NAME")
    is_wine=1
    if [ -n "$DISC_PATH" ]; then
        DISC_PATH="$("${VERIFY_WINEPATH:-winepath}" -w "$DISC_PATH")"
    fi
fi
run_binary() {
    if [ "$is_wine" = 1 ]; then
        WINEPREFIX="$STAGE_DIR/wineprefix" WINEDEBUG=-all timeout 60 "${binary[@]}" "$@"
    elif [ "${#runner[@]}" -gt 0 ]; then
        "${runner[@]}" "${binary[@]}" "$@"
    else
        "${binary[@]}" "$@"
    fi
}

WORK_DIR="$STAGE_DIR/clean-run"
mkdir -p "$WORK_DIR"
step "exec: runtime smoke test (wine=$is_wine)"
(
    cd "$WORK_DIR"
    version="$(run_binary --version)"
    printf '%s\n' "$version"
    if [[ "$version" != "bof3-$EDITION "* ]]; then
        echo "Unexpected edition in $BIN_NAME version output" >&2
        exit 1
    fi
    run_binary --help >/dev/null
    rc=0
    run_binary --vanilla --headless --frames 1 --out no-disc || rc=$?
    if [ "$rc" -ne 2 ] || ! grep -Fq '"bof3-enhanced DISC", put bof3-enhanced beside' no-disc/log.txt; then
        echo "Expected exit 2 with the missing-disc hint for bof3-enhanced, got exit $rc" >&2
        if [ -f no-disc/log.txt ]; then wc -c no-disc/log.txt >&2; fi
        exit 1
    fi
    mv "$ROOT_DIR/$GAME_MOD_NAME" "$ROOT_DIR/$GAME_MOD_NAME.bak"
    rc=0
    missing_mod_out="$(run_binary --vanilla --headless --frames 1 --out no-mod 2>&1)" || rc=$?
    mv "$ROOT_DIR/$GAME_MOD_NAME.bak" "$ROOT_DIR/$GAME_MOD_NAME"
    if [ "$rc" -ne 2 ] || ! grep -Fq "failed to load game module" <<<"$missing_mod_out" || ! grep -Fq "$GAME_MOD_NAME" <<<"$missing_mod_out"; then
        echo "Expected exit 2 with missing-module diagnostic for bof3-enhanced, got exit $rc" >&2
        printf '%s\n' "$missing_mod_out" >&2
        exit 1
    fi
    if [ -n "$DISC_PATH" ]; then
        SDL_VIDEO_DRIVER=offscreen \
        SDL_AUDIO_DRIVER=dummy \
        run_binary "$DISC_PATH" --headless --mute-audio --until image:emi/etc/game/01 --out out
    fi
)
