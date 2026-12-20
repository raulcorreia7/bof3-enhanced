# Steam and desktop assets

Game art and launcher assets for running **Breath of Fire III Enhanced** on desktop Linux, macOS,
Windows and Steam Deck, and for a future Steam store listing. The logo is the official
North-American *Breath of Fire III* title art; the key-art capsule uses the Japanese press key art.

| File                           | Use                                                     |
| ------------------------------ | ------------------------------------------------------- |
| `icon-16.png` … `icon-512.png` | Square game icon (Steam library, `.desktop`, taskbar).  |
| `bof3.ico`                     | Multi-size Windows icon (16–256).                       |
| `capsule-460x215.png`          | Steam library capsule (logo on the night-sky gradient). |
| `capsule-920x430.png`          | The same capsule at 2× for high-DPI stores.             |
| `capsule-keyart-460x215.png`   | Alternative capsule built from the Japanese key art.    |
| `bof3-enhanced.desktop`        | Linux/SteamOS desktop entry (icon `bof3-enhanced`).     |
| `install.sh`                   | One-line installer for Linux and macOS.                 |
| `install.ps1`                  | One-line installer for Windows x64.                     |

## One-line install and update

Re-run the same line to update: the installers pick the newest published release, verify the
archive against `SHA256SUMS.txt` (and run `gh attestation verify` when the GitHub CLI is signed in),
overwrite the existing files (binaries included) and keep the install directory.

```sh
# Linux x64/arm64, macOS x64/arm64
curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
```

```powershell
# Windows x64
irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
```

Pin a tag by passing it through: `... | bash -s -- v0.6.0` or `.\install.ps1 v0.6.0`. From a
checkout you can also run `bash steam/install.sh`. Set `INSTALL_DIR` to change the location; the
defaults are `~/.local/share/bof3-enhanced` on Linux/macOS and `%LOCALAPPDATA%\bof3-enhanced` on
Windows.

The installer saves the previous install to `bof3-enhanced.previous` before updating; restore it
with `bash install.sh --rollback` (or `powershell -File install.ps1 -Rollback`). On Linux the
installer also writes the icon and a `bof3-enhanced.desktop` launcher when it can reach the
repository assets.

## Steam Deck

1. Switch to **Desktop mode**, run the installer (or copy an extracted release over).
1. Add the game in **Steam → Add a Non-Steam Game** and point it at
   `~/.local/share/bof3-enhanced/bof3-enhanced`, or launch it from the desktop entry.
1. Pass your US disc: `bof3-enhanced "/path/Breath of Fire III (USA).cue"`, or set `BOF3_DISC`.

## Steam store images

Upload `capsule-460x215.png` (or the 2×/key-art variants) as the library capsule and `icon-512.png`
/ `bof3.ico` as the game icon. None of these ship inside the release tarball; they are store and
launcher assets.
