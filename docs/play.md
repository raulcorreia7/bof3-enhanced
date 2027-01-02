# Playing Breath of Fire III Enhanced

<!-- The Enhanced archive installs this file as README.md at its root. -->

Requires your own USA PlayStation copy of *Breath of Fire III* (`SLUS-00422`). Release builds use
standard PS1 memory cards to keep progress between sessions (save states and rewind are developer
build options).

[Quick start](#quick-start) · [Controls and settings](#controls-and-settings) ·
[Updates and packs](#updates-and-packs) · [Files and saves](#files-and-saves) ·
[Troubleshooting](#troubleshooting)

## Quick start

1. Extract the release archive and run `bof3-launcher` (`bof3-launcher.exe` on Windows). The
   launcher checks for updates and starts `bof3-enhanced`.
1. On first launch, drop your USA `.cue`, `.bin`, `.iso`, or extracted disc folder onto the setup
   window, or click **Choose Disc Image...** / **Choose Folder...** / **Enter Path**. Click
   **Accessibility** if you want Vision, Hearing, or Motor comfort presets before starting.
1. Once verified (`SLUS-00422`), the disc path is saved in `bof3.toml` and future launches go
   straight into the game.

You can also place a disc image beside the executable or launch from a terminal:

```sh
./bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" --preset modern_hd --widescreen auto --fullscreen
```

See [Settings and controls](settings.md) for all CLI flags (`--vanilla`, `--difficulty`,
`--dragon-tier`, `--fps`, `--scale`, `--renderer`, `--save-dir`, and `--set KEY=VALUE`) and the full
`bof3.toml` reference.

## Controls and settings

Select **Settings** on the title screen, or press **Escape** / **L3 + R3** during play. Tap **G** or
**R3** to open the quick-action radial wheel, or **F6** for the in-game **BOF3 Codex** and local
guides (`Tab` / `Shift+Tab` switches to `.txt` or `.md` files in `guides/`).

**Modern JRPG** pairs WASD with the arrow keys. Press Enter, Space or Z to confirm, Shift or X to
run, I or C for camp, and F, Backspace or V for action or cancel. Q changes leader. Hold E and steer
to orbit, or use the right stick. T starts and M selects. F5 saves the current slot and F9 loads it.
F11 or Alt+Enter toggles fullscreen. F12 saves a screenshot. Choose **Controls > Controls Preset**
for the classic emulator keys.

On mobile, tap the three lines for **Settings**, the eye to hide or show the pad, or the wheel for
quick actions. Hold the double arrow to fast-forward. You can move with one thumb while pressing an
action with the other. Using a controller hides the pad. Touch the screen to bring it back. Open
**Controls -> Touch Controls** to choose a D-pad or analog stick and adjust size, spacing, opacity,
idle dimming and vibration.

| Action        | Keyboard            | Controller          | Mouse          |
| ------------- | ------------------- | ------------------- | -------------- |
| Move focus    | WASD or arrow keys  | D-pad or left stick | Point at a row |
| Select / open | Enter or Space      | Bottom face button  | Click          |
| Go back       | Escape or Backspace | Right face button   | Click **Back** |

Controller positions above use Western prompts. **Controls > Confirm/Cancel Swap** can follow the
printed A button automatically or force either layout. **Display > HUD & Overlays > Neutral
Overlay** selects the monochrome layout used when no disc skin is available.

Inside the overlay, six top-level tabs organize every option:

- **Play:** resume, save to memory card, soft reset, and exit.
- **Gameplay:** Mode Preset, Dragon Trial, Enemy Action Tickets, Message Speed, and QoL toggles. See
  [Quality-of-life and balance](qol.md).
- **Display:** Look Preset (`Vanilla`, `Enhanced`, `Smooth`, `Steam Deck`, `Modern HD`), Widescreen,
  Frame Limit, Motion Smoothing, Modern Shadows, and Atmosphere & Lighting.
- **Audio:** volume, output latency, mixer quality, and fast-forward audio mode.
- **Controls:** keyboard/gamepad rebinding, vibration, screen shake, and touch controls.
- **System:** Accessibility presets, Mods, Language & Packs (`languages.zip` is bundled on desktop
  and Android), Updates, and Diagnostics.

See [Settings and controls](settings.md) for the complete default keymap and option list.

## Updates and packs

- **Automatic updates:** `bof3-launcher` checks for updates before the startup movie and skips
  silently when offline or up to date. Installing an update verifies SHA-256 checksums, preserves
  saves, mods, `bof3.toml`, guides, and languages, and keeps the previous install in
  `INSTALL_DIR.previous` for rollback. Configure under **System -> Updates** or see
  [Updates and mods](updates.md).
- **Mod packs (`.zip`):** Copy trusted `.zip` packs into `mods/` beside the executable, restart, and
  enable them under **System -> Mods**. You can combine script packs freely with one theme and one
  display profile. See
  [ZIP packs](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/packs.md).

## Files and saves

| File or folder           | Location                                                                                       |
| ------------------------ | ---------------------------------------------------------------------------------------------- |
| `bof3.toml`              | User settings folder, or beside the executable if `portable.txt` or `bof3.toml` is next to it. |
| `card1.mcr`, `card2.mcr` | `saves/` under the settings folder, or the folder passed to `--save-dir DIR`.                  |
| `bof3.log`               | Beside the executable, falling back to the settings folder (`bof3.previous.log` is prior run). |

Memory cards are standard 128 KB PS1 `.mcr` images and work across builds and emulators. Use **Play
-> Save to Card** at any time: on the field it opens the slot picker immediately; during battles,
cutscenes, shops, or on the world map it queues the picker for the next safe field frame.

## Troubleshooting

| Symptom                       | What to check                                                                                     |
| ----------------------------- | ------------------------------------------------------------------------------------------------- |
| Disc setup window reappears   | Confirm you have the USA release (`SLUS-00422`) and every `.bin` track referenced by your `.cue`. |
| Update check reports offline  | Play normally and run `bof3-launcher --check-update` later.                                       |
| Update fails with permissions | Move the game folder to a writable directory; administrator privileges are not needed.            |
| Game window fails to start    | Run `bof3-enhanced --doctor` to inspect disc/GPU/audio, try `--safe-mode`, and check `bof3.log`.  |
| Missing visual enhancements   | Settings works on all renderers. Select Vulkan for widescreen, upscaling and motion smoothing.    |

[Memory card import/export](settings.md#command-line) ·
[Localization](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/localization.md) ·
[Third-party notices](../NOTICE)
