#!/usr/bin/env bash
# Install the latest Breath of Fire III Enhanced release for desktop Linux / Steam Deck.
#
#   bash install.sh            # install the newest published release
#   bash install.sh v0.3.0     # install a specific tag
#   INSTALL_DIR=~/games/bof3 bash install.sh
#
# Downloads the linux-x64 tarball from the bof3-enhanced releases, unpacks it, and wires up a
# .desktop launcher plus the game icon. No game data is downloaded; bring your own US disc.
set -euo pipefail

REPO="${BOF3_REPO:-raulcorreia7/bof3-enhanced}"
TAG="${1:-}"
INSTALL_DIR="${INSTALL_DIR:-$HOME/.local/share/bof3-enhanced}"
ARCH="$(uname -m)"

command -v gh >/dev/null 2>&1 || { echo "install.sh: need the GitHub CLI (gh)" >&2; exit 1; }

if [ -z "$TAG" ]; then
    TAG="$(gh release view --json tagName --jq .tagName -R "$REPO")"
fi
echo "Installing $REPO $TAG into $INSTALL_DIR"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
asset="bof3-enhanced-${TAG#v}-linux-x64.tar.gz"
gh release download "$TAG" -R "$REPO" -p "$asset" -D "$tmp" --clobber || {
    # Fall back to any linux-x64 asset if the name differs.
    gh release download "$TAG" -R "$REPO" -p "*linux-x64*.tar.gz" -D "$tmp" --clobber
    asset="$(ls "$tmp" | head -1)"
}

mkdir -p "$INSTALL_DIR"
tar -xzf "$tmp/$asset" -C "$tmp"
inner="$(find "$tmp" -mindepth 1 -maxdepth 1 -type d | head -1)"
[ -n "$inner" ] && inner="$inner/"
cp -a "$inner". "$INSTALL_DIR/"
chmod +x "$INSTALL_DIR/bof3-enhanced" 2>/dev/null || true

# Icon + desktop entry.
icon_dir="$HOME/.local/share/icons/hicolor"
for size in 16 32 48 64 128 256 512; do
    mkdir -p "$icon_dir/${size}x${size}/apps"
    cp "$(dirname "$0")/icon-${size}.png" "$icon_dir/${size}x${size}/apps/bof3-enhanced.png"
done
mkdir -p "$HOME/.local/share/applications"
sed "s|^Exec=.*|Exec=$INSTALL_DIR/bof3-enhanced|" \
    "$(dirname "$0")/bof3-enhanced.desktop" > "$HOME/.local/share/applications/bof3-enhanced.desktop"
update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true

echo "Installed. Launch with the 'Breath of Fire III Enhanced' menu entry or:"
echo "  $INSTALL_DIR/bof3-enhanced /path/to/Breath.of.Fire.III.(USA).cue"