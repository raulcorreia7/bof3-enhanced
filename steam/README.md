# Steam and desktop assets

Game art and launcher assets for running **Breath of Fire III Enhanced** on desktop Linux and
Steam Deck, and for a future Steam store listing. The logo is the official North-American
*Breath of Fire III* title art; the key-art capsule uses the Japanese press key art.

| File | Use |
| --- | --- |
| `icon-16.png` … `icon-512.png` | Square game icon (Steam library, `.desktop`, taskbar). |
| `bof3.ico` | Multi-size Windows icon (16–256). |
| `capsule-460x215.png` | Steam library capsule (logo on the night-sky gradient). |
| `capsule-920x430.png` | The same capsule at 2× for high-DPI stores. |
| `capsule-keyart-460x215.png` | Alternative capsule built from the Japanese key art. |
| `bof3-enhanced.desktop` | Linux/SteamOS desktop entry (icon `bof3-enhanced`). |
| `install.sh` | One-command installer for the newest published release. |

## Install on Steam Deck or desktop Linux

```sh
bash steam/install.sh            # newest published release
bash steam/install.sh v0.3.0     # a specific tag
```

It unpacks the release into `~/.local/share/bof3-enhanced`, installs the icon into the hicolor
theme, and writes a `bof3-enhanced.desktop` launcher. Set `INSTALL_DIR` to change the location.

## Steam Deck

1. Switch to **Desktop mode**, run the installer (or copy an extracted release over).
2. Add the game in **Steam → Add a Non-Steam Game** and point it at
   `~/.local/share/bof3-enhanced/bof3-enhanced`, or launch it from the desktop entry.
3. Pass your US disc: `bof3-enhanced "/path/Breath of Fire III (USA).cue"`, or set `BOF3_DISC`.

## Steam store images

Upload `capsule-460x215.png` (or the 2×/key-art variants) as the library capsule and
`icon-512.png` / `bof3.ico` as the game icon. None of these ship inside the release tarball;
they are store and launcher assets.