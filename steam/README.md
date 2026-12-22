# Icons, Steam artwork and desktop assets

Game art, OS icons and launcher assets for **Breath of Fire III Enhanced** on desktop Linux, macOS,
Windows and Steam Deck, and for a Steam store/library listing. Every image is derived from the
official *Breath of Fire III* box and key art and the North-American title logo; no unrelated
artwork is used. The directory is flat, filenames are stable for packaging and Steamworks uploads,
and release archives ship it as `steam/`.

| File                            | Size / format          | Use                                                                |
| ------------------------------- | ---------------------- | ------------------------------------------------------------------ |
| `icon-16.png` … `icon-1024.png` | PNG, 16-1024 square    | Linux hicolor theme, Steam client/library and launcher icons.      |
| `bof3.ico`                      | ICO, 16-256 multi-size | Windows executable icon, embedded by CMake `WIN32` resource build. |
| `bof3.icns`                     | ICNS, 16-1024          | macOS bundle/application icon.                                     |
| `app-icon-184x184.jpg`          | JPEG, 184×184          | Steamworks App Icon.                                               |
| `bof3-enhanced.desktop`         | Desktop Entry          | Linux/SteamOS menu launcher (icon `bof3-enhanced`).                |
| `capsule-920x430.png`           | PNG, 920×430           | Header Capsule and Library Header Capsule.                         |
| `capsule-460x215.png`           | PNG, 460×215           | Legacy/high-DPI header capsule and non-Steam launchers.            |
| `capsule-small-462x174.png`     | PNG, 462×174           | Small Capsule.                                                     |
| `capsule-main-1232x706.png`     | PNG, 1232×706          | Main Capsule.                                                      |
| `capsule-vertical-748x896.png`  | PNG, 748×896           | Vertical Capsule.                                                  |
| `library-capsule-600x900.png`   | PNG, 600×900           | Library Capsule (North American box art).                          |
| `library-hero-3840x1240.png`    | PNG, 3840×1240         | Library Hero (text-free key art).                                  |
| `library-logo-1280x720.png`     | PNG, 1280×720          | Library Logo (transparent white title logo).                       |
| `capsule-keyart-460x215.png`    | PNG, 460×215           | Alternative key-art capsule.                                       |
| `capsule-keyart-920x430.png`    | PNG, 920×430           | High-DPI alternative key-art header capsule.                       |

Steamworks slots follow the current Store Graphical Assets, Library Assets, and Community and Client
Icons requirements; `icon-256.png` or `bof3.ico` is the Steam Shortcut Icon. Linux icons cover
16-1024 pixels (16, 24, 32, 48, 64, 128, 256, 512, 1024), the Windows `.ico` covers 16-256
(including 24), and the macOS `.icns` covers 16-1024. The vertical capsule combines the key art with
the title logo; the library capsule uses the North American box art, and the library hero contains
no text so Steam can overlay the separate transparent library logo.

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

Pin a tag by passing it through: `... | bash -s -- v0.6.4` or `.\install.ps1 v0.6.4`. From a
checkout you can also run `bash steam/install.sh`. Set `INSTALL_DIR` to change the location; the
defaults are `~/.local/share/bof3-enhanced` on Linux/macOS and `%LOCALAPPDATA%\bof3-enhanced` on
Windows.

The installer saves the previous install to `bof3-enhanced.previous` before updating; restore it
with `bash install.sh --rollback` (or `powershell -File install.ps1 -Rollback`). On Linux the
installer installs the icon set and `bof3-enhanced.desktop` launcher from the archive's `steam/`
directory, so clean and offline installs do not need the repository assets; older archives without
`steam/` fall back to fetching them from the repository.

## Steam Deck

The Linux x64 Enhanced archive (`bof3-enhanced-<version>-linux-x64.tar.gz`) is the Steam Deck
release. Classic, Music Player, Tools and mod packs have separate Deck-compatible Linux x64 assets;
see [Releasing](../docs/releasing.md#steam-deck). Windows, macOS, Linux arm64 and Android builds do
not target Steam Deck.

SteamOS 3.8 provides glibc 2.41. Release Linux x64 builds therefore stay on the Ubuntu 24.04 glibc
2.39 baseline (CI installs GCC 14; checks also cover Clang 22/23 and GCC 16) and must pass
`tools/verify_release.sh`, which rejects x86-64-v2+ ISA notes. Do not build a Steam Deck release on
Ubuntu 26.04 (glibc 2.43) or with a rolling-distribution static runtime that raises the ISA floor.

1. Switch to **Desktop mode** and run the installer, or extract the release archive into
   `~/.local/share/bof3-enhanced`.
1. Add the game in **Steam → Add a Non-Steam Game** and point it at
   `~/.local/share/bof3-enhanced/bof3-launcher`, or launch it from the desktop entry.
1. Pass your US disc: `bof3-launcher "/path/Breath of Fire III (USA).cue"`, or set `BOF3_DISC`. The
   first-run setup window also accepts a dropped disc file or extracted folder.
1. Choose **Display → Look Preset → Steam Deck** (2× rendering, 16:10, nearest sampling). The
   controller works out of the box; install optional `.pk4` packs into `mods/` (languages into
   `languages/`) and enable them under **Gameplay → Mods** / **Language**.
1. Update by re-running the installer or letting `bof3-launcher` update in place; restore the
   previous install with `bash install.sh --rollback`.
