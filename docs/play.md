# Playing Breath of Fire III Enhanced

<!-- The Enhanced archive installs this file as README.md at its root. -->

Targets the USA release of *Breath of Fire III* (`SLUS-00422`). Release builds disable save states,
rewind, suspend, and crash backup; use memory cards to keep progress between sessions.

[Quick start](#quick-start) · [CLI flags](#command-line-flags) · [Controls](#open-settings) ·
[Packs](#install-and-enable-packs) · [Files and saves](#files-and-saves) ·
[Troubleshooting](#troubleshooting)

## Quick start

1. Extract the Enhanced archive and double-click `bof3-launcher` (`bof3-launcher.exe` on Windows).
   The launcher checks for updates before starting `bof3-enhanced`, which opens the first-run setup
   window.
1. Drop your USA `.cue`, `.bin`, `.iso`, or extracted disc folder onto **First-run setup**, or click
   **Choose Disc Image...** / **Choose Folder...** / **Enter Path**. Use the **Accessibility**
   button to pick Vision, Hearing, or Motor comfort presets before starting.
1. Valid USA discs (`SLUS-00422`) are remembered in `bof3.toml` so future launches go straight into
   the game.

You can also place a disc image beside the executable or launch directly with CLI flags:

```sh
./bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" --preset modern_hd --widescreen auto --fullscreen
```

## Command-line flags

Use friendly CLI flags to override settings for a single run without touching `bof3.toml` or setting
environment variables:

| Flag                                | Use it to                                                                                                                                            |
| ----------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| `--disc PATH`                       | Open a `.cue`, `.bin`, `.iso`, or extracted USA disc folder                                                                                          |
| `--save-dir DIR`                    | Store memory cards (`card1.mcr`, `card2.mcr`) and screenshots in `DIR`                                                                               |
| `--preset NAME`                     | Pick a visual preset (`vanilla`, `enhanced`, `smooth`, `steam_deck`, `modern_hd`)                                                                    |
| `--difficulty NAME`                 | Pick a gameplay preset (`off`, `balanced`, `dynamic`, `challenge`, `overdrive`)                                                                      |
| `--dragon-tier N`                   | Set Dragon Trial tier (`-5` to `16`, `0` = Standard)                                                                                                 |
| `--widescreen MODE`                 | Set widescreen viewport (`auto`, `16_10`, `16_9`, `21_9`, `32_9`, `off`)                                                                             |
| `--fps MODE`                        | Set frame limit (`vsync`, `adaptive`, `30`-`240`, `unlimited`)                                                                                       |
| `--vsync MODE`                      | Set VSync (`auto`, `on`, `off`)                                                                                                                      |
| `--scale N`                         | Set internal 3D render scale (`0`/auto or `1`-`8`)                                                                                                   |
| `--mute`                            | Silence audio output for this run                                                                                                                    |
| `--renderer MODE`                   | Select backend (`auto`, `vulkan`, `software`; plus `opengles` on Android)                                                                            |
| `--fullscreen` / `--windowed`       | Start in borderless fullscreen or windowed mode                                                                                                      |
| `--vanilla`                         | Play with faithful PS1 console defaults and all mods/assists disabled                                                                                |
| `--doctor` / `--version` / `--help` | Check host diagnostics, print build version, or list player flags                                                                                    |
| `--help-all`                        | Show all options including developer flags (`--shader-dir`, `--update-dir`, `--replay-config-dir`, `--trace-file`, `--frametime-log`, `--gpu-debug`) |

## Update the game

Start `bof3-launcher` to check for updates before the startup movie. Offline or up-to-date checks go
straight to the game. When an update is available, **Update now** downloads, SHA-256 verifies, and
installs it while preserving saves, mods, `bof3.toml`, guides, and languages, keeping the prior
install at `INSTALL_DIR.previous` for rollback. Configure update behavior under **System ->
Updates** or `[system.updates]` in `bof3.toml`. For scriptable updates, run
`bof3-launcher --check-update` or `bof3-launcher --download-update --out DIR`. See
[Updates, verification, and rollback](updates.md).

## Open settings

Select **Settings** on the title screen, or press **Escape** / **L3 + R3** during play. Tap **G** or
**R3** for the quick-action radial wheel.

| Action              | Keyboard            | Controller          | Mouse          |
| ------------------- | ------------------- | ------------------- | -------------- |
| Move or focus a row | Arrow keys          | D-pad or left stick | Point at a row |
| Open or select      | Enter or Space      | Bottom face button  | Click          |
| Go back             | Escape or Backspace | Right face button   | Click **Back** |

- **Display:** choose a **Look Preset** (`Vanilla`, `Enhanced`, `Smooth`, `Steam Deck`,
  `Modern HD`), **Widescreen -> Auto**, **VSync**, **Frame Limit**, and **Motion Smoothing**.
- **Gameplay:** choose **Mode Preset**, **Dragon Trial**, **Message Speed**, and QoL toggles.
- **Controls:** rebind keyboard/gamepad inputs, vibration, and touch controls.
- **Language:** open **System -> Language & Packs** (`languages.pk4` is bundled on desktop and
  Android; place a newer `languages.pk4` in `languages/` beside the executable to override).

See [Settings and controls](settings.md) for the full reference.

## Install and enable packs

Copy a trusted `.pk4` theme, profile, script, or texture pack into `mods/` beside the executable,
restart, and enable it under **System -> Mods**. Combine script packs freely with one theme and one
display profile. See
[PK4 packs](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/packs.md).

## Files and saves

| File or folder                                        | Where to find it                                                                                            |
| ----------------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| `bof3.toml`                                           | In your user settings folder. Put `portable.txt` or `bof3.toml` beside the executable for portable storage. |
| `card1.mcr`, `card2.mcr`                              | In `saves/` under the settings folder. Pass `--save-dir DIR` to choose another folder.                      |
| `slot_1.b3s` through `slot_10.b3s` (developer builds) | In `states/` under the saves folder (`-DBOF3_SAVE_STATES=ON` builds only).                                  |
| `bof3.log`, `bof3.previous.log`                       | Beside the executable, falling back to the settings folder.                                                 |

Use **Play -> Save to Card** (or a radial wedge) at any time: in the field it opens the card and
slot picker; during battles, cutscenes, shops, or on the world map it queues the picker for the next
safe field frame. Use **Continue** to load memory cards across builds.

## Pocket Guide

Press `F6` to open the in-overlay **BOF3 Codex** (controls, story route, party roles, Dragon Genes,
masters, skills, items, shops, fishing, Fairy Village, Desert of Death, and secrets). Press
`Tab`/`Shift+Tab` to switch to **Local Guides** (drop `.txt` or `.md` files into `guides/` beside
the executable or data folder).

## Troubleshooting

| What you see                    | What to check                                                                                             |
| ------------------------------- | --------------------------------------------------------------------------------------------------------- |
| The disc setup window reappears | Use the USA release (`SLUS-00422`) and ensure all `.bin` tracks referenced by your `.cue` are present.    |
| Update check says offline       | Play normally and run `bof3-launcher --check-update` later.                                               |
| Update fails with permissions   | Move the game to a writable folder; administrator access is not required.                                 |
| The game window fails to start  | Run `bof3-enhanced --doctor` to check disc, graphics, and audio, or pass `--safe-mode`. Check `bof3.log`. |
| A "Software rendering" warning  | Vulkan is unavailable or `--renderer software` was passed. Pass `--renderer auto` or `--renderer vulkan`. |

[Memory card import and export](settings.md#command-line) ·
[Localization](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/localization.md) ·
[Third-party notices](../NOTICE)
