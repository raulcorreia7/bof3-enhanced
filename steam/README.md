# Icons, Steam artwork and desktop assets

Game art, OS icons and launcher assets for **Breath of Fire III Enhanced** on desktop Linux, macOS,
Windows and Steam Deck, and for a Steam store/library listing. Every image is derived from the
official North-American *Breath of Fire III* title logo and the Japanese press key art; no unrelated
artwork is used. The directory is flat, filenames are stable for packaging and Steamworks uploads,
and release archives ship it as `steam/`.

| File                            | Size / format          | Use                                                                |
| ------------------------------- | ---------------------- | ------------------------------------------------------------------ |
| `icon-16.png` … `icon-1024.png` | PNG, 16–1024 square    | Linux hicolor theme, Steam client/library and launcher icons.      |
| `bof3.ico`                      | ICO, 16–256 multi-size | Windows executable icon, embedded by CMake `WIN32` resource build. |
| `bof3.icns`                     | ICNS, 16–1024          | macOS bundle/application icon.                                     |
| `app-icon-184x184.jpg`          | JPEG, 184×184          | Steamworks App Icon.                                               |
| `bof3-enhanced.desktop`         | Desktop Entry          | Linux/SteamOS menu launcher (icon `bof3-enhanced`).                |
| `capsule-920x430.png`           | PNG, 920×430           | Header Capsule and Library Header Capsule.                         |
| `capsule-460x215.png`           | PNG, 460×215           | Legacy/high-DPI header capsule and non-Steam launchers.            |
| `capsule-small-462x174.png`     | PNG, 462×174           | Small Capsule.                                                     |
| `capsule-main-1232x706.png`     | PNG, 1232×706          | Main Capsule.                                                      |
| `capsule-vertical-748x896.png`  | PNG, 748×896           | Vertical Capsule.                                                  |
| `library-capsule-600x900.png`   | PNG, 600×900           | Library Capsule (grid/library portrait art).                       |
| `library-hero-3840x1240.png`    | PNG, 3840×1240         | Library Hero (text-free key art).                                  |
| `library-logo-1280x720.png`     | PNG, 1280×720          | Library Logo (transparent white title logo).                       |
| `capsule-keyart-460x215.png`    | PNG, 460×215           | Alternative key-art capsule.                                       |
| `capsule-keyart-920x430.png`    | PNG, 920×430           | High-DPI alternative key-art header capsule.                       |

Steamworks slots follow the current Store Graphical Assets, Library Assets, and Community and Client
Icons requirements; `icon-256.png` or `bof3.ico` is the Steam Shortcut Icon. Linux icons cover
16–1024 pixels (16, 24, 32, 48, 64, 128, 256, 512, 1024), the Windows `.ico` covers 16–256
(including 24), and the macOS `.icns` covers 16–1024. The library capsule and vertical capsule
combine the key art with the title logo; the library hero contains no text so Steam can overlay the
separate transparent library logo.

## One-line install and update

Re-run the same line to update: the installers pick the newest published release, verify the archive
against `SHA256SUMS.txt` (and run `gh attestation verify` when the GitHub CLI is signed in),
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
   `~/.local/share/bof3-enhanced/bof3-launcher`, or launch it from the desktop entry.
1. Pass your US disc: `bof3-launcher "/path/Breath of Fire III (USA).cue"`, or set `BOF3_DISC`.
