#!/usr/bin/env bash
# Install or update Breath of Fire III Enhanced for desktop Linux / macOS / Steam Deck.
#
#   bash install.sh            # install or update to the newest published release
#   bash install.sh v0.6.4     # install a specific tag
#   bash install.sh --rollback # restore the install saved by the last update
#   INSTALL_DIR=~/games/bof3 bash install.sh
#   curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
#
# Picks the release archive for this OS and CPU, unpacks it into INSTALL_DIR and overwrites the
# existing files, so re-running always updates the binaries in place. On Linux it also installs the
# bundled icon set and .desktop launcher, falling back to repository assets only for older archives.
# No game data is downloaded; bring your own US disc.
set -euo pipefail

REPO="${ENHANCED_REPO:-raulcorreia7/bof3-enhanced}"
ROLLBACK=0
TAG="${1:-}"
if [ "$TAG" = "--rollback" ]; then
    ROLLBACK=1
    TAG="${2:-}"
fi
INSTALL_DIR="${INSTALL_DIR:-$HOME/.local/share/bof3-enhanced}"
INSTALL_DIR="${INSTALL_DIR%/}"
BACKUP_DIR="${INSTALL_DIR}.previous"
RAW_BASE="${ENHANCED_RAW_BASE:-https://raw.githubusercontent.com/$REPO/main/steam}"

case "$(uname -s)" in
    Linux) os=linux ;;
    Darwin) os=macos ;;
    *)
        echo "install.sh: unsupported OS '$(uname -s)'; on Windows use steam/install.ps1" >&2
        exit 1
        ;;
esac
case "$(uname -m)" in
    x86_64 | amd64) arch=x64 ;;
    arm64 | aarch64) arch=arm64 ;;
    *)
        echo "install.sh: unsupported CPU '$(uname -m)'" >&2
        exit 1
        ;;
esac
target="$os-$arch"

if [ "$ROLLBACK" = 1 ]; then
    if [ ! -d "$BACKUP_DIR" ]; then
        echo "install.sh: no previous install to restore at $BACKUP_DIR" >&2
        exit 1
    fi
    rm -rf "${INSTALL_DIR}.rollback-tmp"
    if [ -d "$INSTALL_DIR" ]; then
        mv "$INSTALL_DIR" "${INSTALL_DIR}.rollback-tmp"
    fi
    mv "$BACKUP_DIR" "$INSTALL_DIR"
    rm -rf "${INSTALL_DIR}.rollback-tmp"
    echo "Restored the previous install in $INSTALL_DIR"
    exit 0
fi

for tool in curl tar; do
    command -v "$tool" >/dev/null 2>&1 || { echo "install.sh: need $tool" >&2; exit 1; }
done

if [ -z "$TAG" ]; then
    api="https://api.github.com/repos/$REPO/releases/latest"
else
    api="https://api.github.com/repos/$REPO/releases/tags/$TAG"
fi
release="$(curl -fsSL -H 'Accept: application/vnd.github+json' "$api")"

if command -v jq >/dev/null 2>&1; then
    release_tag="$(printf '%s' "$release" | jq -r '.tag_name // ""')"
    url="$(printf '%s' "$release" | jq -r --arg t "-$target.tar.gz" \
        '.assets[] | select(.name | endswith($t)) | .browser_download_url' | head -1)"
    sums_url="$(printf '%s' "$release" | jq -r \
        '.assets[] | select(.name | test("^SHA256SUMS(\\.txt)?$")) | .browser_download_url' | head -1)"
else
    release_tag="$(printf '%s' "$release" |
        sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -1)"
    urls="$(printf '%s' "$release" \
        | grep -o '"browser_download_url": *"[^"]*"' \
        | sed 's/.*"\(https[^"]*\)"/\1/')"
    url="$(printf '%s\n' "$urls" | grep -- "-$target.tar.gz\$" | head -1 || true)"
    sums_url="$(printf '%s\n' "$urls" | grep -E '/SHA256SUMS(\.txt)?$' | head -1 || true)"
fi
if [[ ! "$release_tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.-]+)?$ ]]; then
    echo "install.sh: invalid release tag '$release_tag'" >&2
    exit 1
fi
if [ -z "$url" ]; then
    echo "install.sh: no $target archive in the $REPO release ${TAG:-latest}" >&2
    exit 1
fi
if [ -z "$sums_url" ]; then
    echo "install.sh: no SHA256SUMS asset in the $REPO release ${TAG:-latest}" >&2
    exit 1
fi
asset="${url##*/}"
echo "Installing $REPO $target into $INSTALL_DIR"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
archive="$tmp/$asset"
curl -fL "$url" -o "$archive"
curl -fsSL "$sums_url" -o "$tmp/SHA256SUMS.txt"
expected="$(awk -v f="$asset" '$2 == f || $2 == ("*" f) {print $1; exit}' "$tmp/SHA256SUMS.txt")"
if [ -z "$expected" ]; then
    echo "install.sh: SHA256SUMS has no entry for $asset" >&2
    exit 1
fi
if command -v sha256sum >/dev/null 2>&1; then
    actual="$(sha256sum "$archive" | awk '{print $1}')"
else
    actual="$(shasum -a 256 "$archive" | awk '{print $1}')"
fi
if [ "$actual" != "$expected" ]; then
    echo "install.sh: checksum mismatch for $asset" >&2
    exit 1
fi
echo "Checksum OK ($expected)"
if command -v gh >/dev/null 2>&1 && gh auth status >/dev/null 2>&1; then
    gh attestation verify "$archive" -R "$REPO" \
        --signer-workflow "$REPO/.github/workflows/release.yml" \
        --source-ref "refs/tags/$release_tag" >/dev/null || {
        echo "install.sh: release attestation verification failed" >&2
        exit 1
    }
    echo "Provenance OK (gh attestation verify)"
fi
tar -xzf "$archive" -C "$tmp"
inner="$(find "$tmp" -mindepth 1 -maxdepth 1 -type d | head -1)"
if [ -z "$inner" ]; then
    echo "install.sh: unexpected archive layout" >&2
    exit 1
fi
mkdir -p "$INSTALL_DIR"
if [ -f "$INSTALL_DIR/bof3-enhanced" ]; then
    # Keep the install that was working before this update so --rollback can restore it.
    rm -rf "$BACKUP_DIR"
    cp -a "$INSTALL_DIR" "$BACKUP_DIR"
fi
# Merge over the old install: every shipped file, binaries included, is replaced by the new one.
cp -a "$inner/." "$INSTALL_DIR/"
chmod +x "$INSTALL_DIR/bof3-enhanced" 2>/dev/null || true
chmod +x "$INSTALL_DIR/bof3-launcher" 2>/dev/null || true

if [ "$os" = macos ] && command -v xattr >/dev/null 2>&1; then
    # Checksum and optional provenance checks already passed; clear Gatekeeper quarantine
    # attributes so ad-hoc signed macOS archives launch cleanly.
    xattr -dr com.apple.quarantine "$INSTALL_DIR" 2>/dev/null || true
fi

if [ "$os" = linux ]; then
    icon_dir="$HOME/.local/share/icons/hicolor"
    bundled_steam="$INSTALL_DIR/steam"
    got_icon=0
    for size in 16 24 32 48 64 128 256 512 1024; do
        dest="$icon_dir/${size}x${size}/apps"
        src="$bundled_steam/icon-$size.png"
        if mkdir -p "$dest" && [ -f "$src" ] && cp "$src" "$dest/bof3-enhanced.png"; then
            got_icon=1
        elif mkdir -p "$dest" && curl -fsSL "$RAW_BASE/icon-$size.png" -o "$dest/bof3-enhanced.png"; then
            got_icon=1
        else
            rm -f "$dest/bof3-enhanced.png"
        fi
    done
    apps="$HOME/.local/share/applications"
    mkdir -p "$apps"
    desktop_src="$bundled_steam/bof3-enhanced.desktop"
    if [ -f "$desktop_src" ] && cp "$desktop_src" "$apps/bof3-enhanced.desktop"; then
        :
    elif curl -fsSL "$RAW_BASE/bof3-enhanced.desktop" -o "$apps/bof3-enhanced.desktop"; then
        :
    else
        printf '[Desktop Entry]\nType=Application\nName=Breath of Fire III Enhanced\nExec=%s/bof3-launcher\nIcon=bof3-enhanced\nTerminal=false\nCategories=Game;\n' \
            "$INSTALL_DIR" > "$apps/bof3-enhanced.desktop"
    fi
    sed -i.bak "s|^Exec=.*|Exec=$INSTALL_DIR/bof3-launcher|" "$apps/bof3-enhanced.desktop"
    rm -f "$apps/bof3-enhanced.desktop.bak"
    if [ "$got_icon" = 0 ]; then
        echo "install.sh: could not install icons; the menu entry uses the generic icon" >&2
    fi
    update-desktop-database "$apps" 2>/dev/null || true
fi

echo "Installed $target (previous install saved at $BACKUP_DIR). Launch with:"
if [ "$os" = linux ]; then
    echo "  the 'Breath of Fire III Enhanced' menu entry, or"
fi
echo "  $INSTALL_DIR/bof3-launcher /path/to/Breath.of.Fire.III.(USA).cue"
