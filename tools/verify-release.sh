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
case "$PKG_BASENAME" in
    bof3-classic-*) EDITION=classic ;;
    bof3-enhanced-*) EDITION=enhanced ;;
    *)
        if [ -e "$ROOT_DIR/bof3-classic" ] || [ -e "$ROOT_DIR/bof3-classic.exe" ]; then
            EDITION=classic
        else
            EDITION=enhanced
        fi
        ;;
esac

if [ "$EDITION" = classic ]; then
    GUIDE=classic.md
    OTHER_EDITION=enhanced
    ATTRIBUTION=PsyZ
else
    GUIDE=README.md
    OTHER_EDITION=classic
    ATTRIBUTION=stb
fi

EXE=""
if [ -e "$ROOT_DIR/bof3-$EDITION.exe" ]; then
    EXE=".exe"
fi
BIN_NAME="bof3-$EDITION$EXE"

if [ -n "$EXE" ]; then
    GAME_MOD_NAME="game.dll"
elif [[ "$PKG_BASENAME" == *-macos-*.tar.gz || "$(uname -s)" == Darwin ]]; then
    GAME_MOD_NAME="game.dylib"
else
    GAME_MOD_NAME="game.so"
fi

for req in "$BIN_NAME" "$GAME_MOD_NAME" "$GUIDE" NOTICE NOTICE-game; do
    if [ ! -f "$ROOT_DIR/$req" ]; then
        echo "Missing required file in package: $req" >&2
        exit 1
    fi
done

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

DISC_HITS="$(find "$ROOT_DIR" \( -iname 'SLUS_004.22' -o -iname 'SYSTEM.CNF' -o -iname '*.cue' -o -iname '*.bin' -o -iname '*.iso' -o -path '*/BIN/*' \))"
if [ -n "$DISC_HITS" ]; then
    echo "Forbidden disc data found in package:" >&2
    echo "$DISC_HITS" >&2
    exit 1
fi

if ! grep -q "$ATTRIBUTION" "$ROOT_DIR/NOTICE"; then
    echo "NOTICE is missing third-party attributions (e.g. $ATTRIBUTION)" >&2
    exit 1
fi

if ! grep -q "Breath of Fire III Decompilation" "$ROOT_DIR/NOTICE-game"; then
    echo "NOTICE-game is missing Breath of Fire III Decompilation attribution" >&2
    exit 1
fi

# Static runtime objects can raise the ISA floor even with a generic -march.
if [[ -z "$EXE" && "$(uname -s)" == Linux && "$(uname -m)" == x86_64 ]]; then
    # Ubuntu 24.04 readelf can return 1 for unrelated FDO notes even when the
    # GNU ISA property decoded successfully. Require that property on error.
    for target_bin in "$BIN_NAME" "$GAME_MOD_NAME"; do
        if ! notes="$(LC_ALL=C readelf --notes "$ROOT_DIR/$target_bin")" &&
            ! grep -Fq 'ISA needed: x86-64' <<<"$notes"; then
            echo "Cannot inspect CPU requirements for $target_bin" >&2
            exit 1
        fi
        if grep -Eq 'ISA needed:.*x86-64-v[2-9]' <<<"$notes"; then
            echo "$target_bin requires more than baseline x86-64. Rebuild with a generic toolchain and runtime." >&2
            exit 1
        fi
    done
    if [[ "${BOF3_CHECK_BASELINE_CPU:-0}" == 1 ]]; then
        timeout 60 qemu-x86_64 -cpu qemu64 "$ROOT_DIR/$BIN_NAME" --version
    fi
fi

if [[ -z "$EXE" && "$(uname -s)" == Darwin ]] && command -v lipo >/dev/null 2>&1; then
    case "$PKG_BASENAME" in
        *-macos-arm64.tar.gz) expected_arch=arm64 ;;
        *-macos-x64.tar.gz) expected_arch=x86_64 ;;
        *) expected_arch="" ;;
    esac
    for target_bin in "$BIN_NAME" "$GAME_MOD_NAME"; do
        archs="$(lipo -archs "$ROOT_DIR/$target_bin")"
        if [ -n "$expected_arch" ] && [ "$archs" != "$expected_arch" ]; then
            echo "$target_bin has macOS architecture '$archs', expected '$expected_arch'" >&2
            exit 1
        fi
    done
fi

# A Windows build must not need MinGW runtime DLLs that a player's machine does not have.
if [ -n "$EXE" ] && command -v objdump >/dev/null 2>&1; then
    for target_bin in "$BIN_NAME" "$GAME_MOD_NAME"; do
        FOREIGN_DLLS="$(objdump -p "$ROOT_DIR/$target_bin" | sed -n 's/^[[:space:]]*DLL Name: //p' |
            grep -iE '^(lib(stdc\+\+|gcc_s|winpthread)|libssp|SDL3)[^ ]*\.dll$' || true)"
        if [ -n "$FOREIGN_DLLS" ]; then
            echo "$target_bin depends on DLLs that are not shipped:" >&2
            echo "$FOREIGN_DLLS" >&2
            exit 1
        fi
    done
fi

binary=("$ROOT_DIR/$BIN_NAME")
if [ -n "$EXE" ] && [ "$(uname -s)" = Linux ]; then
    binary=(wine "$ROOT_DIR/$BIN_NAME")
    if [ -n "$DISC_PATH" ]; then
        DISC_PATH="$(winepath -w "$DISC_PATH")"
    fi
fi
run_binary() {
    if [ "${binary[0]}" = wine ]; then
        timeout 60 "${binary[@]}" "$@"
    else
        "${binary[@]}" "$@"
    fi
}

WORK_DIR="$STAGE_DIR/clean-run"
mkdir -p "$WORK_DIR"
(
    cd "$WORK_DIR"
    version="$(run_binary --version)"
    printf '%s\n' "$version"
    if [[ "$version" != "bof3-$EDITION "* ]]; then
        echo "Unexpected edition in $BIN_NAME version output" >&2
        exit 1
    fi
    run_binary --help >/dev/null
    if [ "$EDITION" = enhanced ]; then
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
    else
        rc=0
        with_mod_out="$(run_binary /tmp/no-such-disc.cue 2>&1)" || rc=$?
        if [ "$rc" -ne 2 ] || ! grep -Fq "no valid Breath of Fire III" <<<"$with_mod_out" || grep -Fq "failed to load game module" <<<"$with_mod_out"; then
            echo "Expected exit 2 with missing-disc diagnostic for bof3-classic, got exit $rc" >&2
            printf '%s\n' "$with_mod_out" >&2
            exit 1
        fi
        mv "$ROOT_DIR/$GAME_MOD_NAME" "$ROOT_DIR/$GAME_MOD_NAME.bak"
        rc=0
        missing_mod_out="$(run_binary /tmp/no-such-disc.cue 2>&1)" || rc=$?
        mv "$ROOT_DIR/$GAME_MOD_NAME.bak" "$ROOT_DIR/$GAME_MOD_NAME"
        if [ "$rc" -ne 2 ] || ! grep -Fq "failed to load game module" <<<"$missing_mod_out" || ! grep -Fq "$GAME_MOD_NAME" <<<"$missing_mod_out"; then
            echo "Expected exit 2 with missing-module diagnostic for bof3-classic, got exit $rc" >&2
            printf '%s\n' "$missing_mod_out" >&2
            exit 1
        fi
    fi
    if [ -n "$DISC_PATH" ]; then
        if [ "$EDITION" = classic ]; then
            rc=0
            SDL_VIDEO_DRIVER=offscreen \
            SDL_AUDIO_DRIVER=dummy \
            timeout 2s "${binary[@]}" "$DISC_PATH" >/dev/null 2>&1 || rc=$?
            if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then
                echo "$BIN_NAME exited unexpectedly with status $rc" >&2
                exit "$rc"
            fi
        else
            SDL_VIDEO_DRIVER=offscreen \
            SDL_AUDIO_DRIVER=dummy \
            run_binary "$DISC_PATH" --headless --mute-audio --until image:emi/etc/game/01 --out out
        fi
    fi
)
