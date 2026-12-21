# Icons, Steam artwork and desktop assets

Game art, OS icons and launcher assets for **Breath of Fire III Enhanced** on desktop Linux, macOS,
Windows and Steam Deck, and for a Steam store/library listing. Every image is derived from the
official North-American *Breath of Fire III* title logo and the Japanese press key art; no unrelated
artwork is used. The directory is flat and every filename is stable for release packaging and
Steamworks uploads.

## Binary and OS icons

| File                            | Format / size          | Use                                                                |
| ------------------------------- | ---------------------- | ------------------------------------------------------------------ |
| `icon-16.png` … `icon-1024.png` | PNG, 16–1024 square    | Linux hicolor theme, Steam client/library and launcher icons.      |
| `bof3.ico`                      | ICO, 16–256 multi-size | Windows executable icon, embedded by CMake `WIN32` resource build. |
| `bof3.icns`                     | ICNS, 16–1024          | macOS bundle/application icon.                                     |
| `app-icon-184x184.jpg`          | JPEG, 184×184          | Steamworks App Icon.                                               |
| `bof3-enhanced.desktop`         | Desktop Entry          | Linux/SteamOS menu launcher (icon `bof3-enhanced`).                |

Linux icon sizes are 16, 24, 32, 48, 64, 128, 256, 512 and 1024 pixels. The Windows `.ico` carries
16, 24, 32, 48, 64, 128 and 256 pixel images. The macOS `.icns` carries the standard 16–1024 pixel
representations.

## Steam artwork

Dimensions follow the current Steamworks graphical asset requirements (Store Graphical Assets,
Library Assets, and Community and Client Icons). Header and library header both use 920×430.

| File                            | Size        | Steamworks slot                                         |
| ------------------------------- | ----------- | ------------------------------------------------------- |
| `capsule-920x430.png`           | 920×430     | Header Capsule and Library Header Capsule.              |
| `capsule-460x215.png`           | 460×215     | Legacy/high-DPI header capsule and non-Steam launchers. |
| `capsule-small-462x174.png`     | 462×174     | Small Capsule.                                          |
| `capsule-main-1232x706.png`     | 1232×706    | Main Capsule.                                           |
| `capsule-vertical-748x896.png`  | 748×896     | Vertical Capsule.                                       |
| `library-capsule-600x900.png`   | 600×900     | Library Capsule (grid/library portrait art).            |
| `library-hero-3840x1240.png`    | 3840×1240   | Library Hero (text-free key art).                       |
| `library-logo-1280x720.png`     | 1280×720    | Library Logo (transparent PNG, white title logo).       |
| `capsule-keyart-460x215.png`    | 460×215     | Alternative key-art capsule.                            |
| `capsule-keyart-920x430.png`    | 920×430     | High-DPI alternative key-art header capsule.            |

`icon-256.png` or `bof3.ico` is the Steam Shortcut Icon. `app-icon-184x184.jpg` is the Steam App
Icon. The library capsule and vertical capsule combine the key art with the title logo; the library
hero contains no text so Steam can overlay the separate transparent library logo.

## Installers

| File         | Use                                     |
| ------------ | --------------------------------------- |
| `install.sh` | One-line installer for Linux and macOS. |
| `install.ps1` | One-line installer for Windows x64.    |

### One-line install and update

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
installer installs the icon set and `bof3-enhanced.desktop` launcher from the archive's `steam/`
directory, so clean and offline installs do not need the repository assets; older archives without
`steam/` fall back to fetching them from the repository.

## Steam Deck

1. Switch to **Desktop mode**, run the installer (or copy an extracted release over).
1. Add the game in **Steam → Add a Non-Steam Game** and point it at
   `~/.local/share/bof3-enhanced/bof3-enhanced`, or launch it from the desktop entry.
1. Pass your US disc: `bof3-enhanced "/path/Breath of Fire III (USA).cue"`, or set `BOF3_DISC`.

## Release archives

The Enhanced release archives ship this directory's icons, desktop entry and Steam artwork under
`steam/` beside the executable. `tools/verify_release.sh` rejects a package that omits them or nests
directories inside `steam/`.
