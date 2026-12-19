# Playing Breath of Fire III Enhanced

<!-- The Enhanced archive installs this file as README.md at its root. -->

Use your own copy of the USA release of *Breath of Fire III* (`SLUS-00422`). The Enhanced archive
contains the native port and its documentation.

Save states, rewind, suspend and crash backup are disabled in this build; use memory cards to keep
progress between sessions.

[First launch](#quick-start) · [Controls](#open-settings) · [Packs](#install-and-enable-packs) ·
[Files and saves](#files-and-saves) · [Troubleshooting](#troubleshooting)

## Quick start

1. Extract the Enhanced archive and double-click `bof3-enhanced` (`bof3-enhanced.exe` on Windows).
   No terminal or command line is needed: the game opens its own themed first-run setup window.
1. In **First-run setup**, drop your USA `.cue`, `.bin`, `.iso` or extracted disc folder onto the
   window, or choose **Choose Disc Image…** / **Choose Folder…**. **Enter Path** lets you paste a
   path manually (for example a `.cue` whose referenced `.bin` tracks stay together). The large drop
   zone highlights while you drag over it. The compact **Accessibility** button opens Vision,
   Hearing and Motor comfort presets before you start, and saves the choice to `bof3.toml`.
1. The disc is validated immediately. A missing or wrong disc shows a plain explanation and recovery
   actions; a valid USA release shows the detected title/serial and advances to the game. The
   accepted path is remembered in `bof3.toml`; next launch skips setup when it still exists. If a
   remembered disc is missing, the same setup window opens with **Last disc could not be found** and
   your recent/detected locations.

You can also put a disc image or folder next to the executable, or supply a path on the command line
(advanced). This example runs from the extracted folder on Linux or macOS.

```sh
./bof3-enhanced "/path/to/Breath of Fire III (USA).cue"
```

## Update the game in-game

Open **System → Updates** (or wait for the update card at the title/menu) to check GitHub for a
newer release. **Check for Updates Automatically** is on by default; manual **Check for Updates**
works even if a version was skipped. Choose **Update now** to download, verify and stage the new
build with progress shown in the overlay. The current install is backed up and your saves, mods,
`bof3.toml`, guides and language files are preserved. Then choose **Restart to update** or
**Later**. **Skip this version** remembers the skipped release, and **Later** hides the prompt or
progress card for this session while a background download finishes. If anything fails, the current
install keeps working and the card offers **Try Again** or **Later**; **System → Updates** keeps the
latest status. [Updates, verification and rollback](docs/updates.md)

## Open settings

Select **Settings** on the title screen. During play, press **Escape** or click both controller
sticks (**L3 + R3**) together. Tap **G** or **R3** for quick actions. Confirm a selection or tap the
shortcut again to close.

| Action              | Keyboard            | Controller          | Mouse          |
| ------------------- | ------------------- | ------------------- | -------------- |
| Move or focus a row | Arrow keys          | D-pad or left stick | Point at a row |
| Open or select      | Enter or Space      | Bottom face button  | Click          |
| Go back             | Escape or Backspace | Right face button   | Click **Back** |

Under **Display → Look Preset**, start with **Vanilla**, **Enhanced**, **Smooth**, **Steam Deck**,
or **Modern HD**; every preset picks **Widescreen → Auto** for the best ratio on your display. Under
**Display → Screen Filters**, choose a **Frame Limit** and **VSync** mode. Under **Display →
Rendering & Textures**, **Motion Smoothing** smooths compatible field scrolling while preserving
game timing. Under **Gameplay**, you can change **Message Speed** or manage mods. Use **Controls**
to rebind gameplay inputs. [Settings and controls](docs/settings.md)

Open **Gameplay → Language** to change the menu language. Auto follows your device. The bundled
languages work offline and use a separate folder from optional mods. If you move the executable,
keep the `languages/` folder beside it. In-game dialogue stays in its original language.

## Install and enable packs

Copy a trusted `.pk4` theme or profile pack into `mods/` next to the executable, restart, and enable
it in **Gameplay → Mods**. You can combine one theme, one display profile, and one language pack.
[PK4 packs](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/packs.md)

## Files and saves

| File or folder                     | Where to find it                                                                                              |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------- |
| `bof3.toml`                        | In your user settings folder. Put `portable.txt` or `bof3.toml` beside the executable to keep settings there. |
| `card1.mcr`, `card2.mcr`           | In `saves/` under the settings folder. Use `BOF3_SAVE_DIR` to choose another folder.                          |
| `slot_1.b3s` through `slot_10.b3s` | In `states/` under the saves folder. Keep the build that created a state so you can load it later.            |
| `bof3.log`, `bof3.previous.log`    | Beside the executable, with the settings folder as a fallback.                                                |

Use **Play → Save to Card** (or assign **Save to Card** to a radial wedge) at any time. In the field
it settles movement, transitions, or open field menus and opens the game's card and slot picker.
During battles, cutscenes, shops, or on the world map it writes an immediate suspend backup and
queues the card save to open automatically at the next safe field frame; select **Save to Card**
again to cancel. Use **Continue** to load memory cards across builds.

For a save state, start the build that created it and choose **Play → Save States**. States saved at
the main gameplay loop can load directly from the title screen. Enable **Gameplay → Saving &
Recovery → Crash Backup** to recover after an unexpected exit. After a crash or hang, the next
launch writes a sanitized offline `<bundle>.share.zip` (without saves, snapshots, or private paths)
in your crashes folder. [Saves and the overlay](docs/settings.md#saves-and-the-overlay)

## Troubleshooting

| What you see                    | What to check                                                                                           |
| ------------------------------- | ------------------------------------------------------------------------------------------------------- |
| The disc setup window reappears | Use the USA release (`SLUS-00422`) and check that all tracks referenced by your `.cue` are present.     |
| Update check says offline       | No action is needed; play normally and use **System → Updates → Check for Updates** later.              |
| The game window fails to start  | Run `bof3-enhanced --doctor` to check disc discovery, graphics, and audio. Read `bof3.log` for details. |
| A "Software rendering" warning  | Vulkan is unavailable. Install or update the graphics driver. `BOF3_RENDERER=vulkan` fails instead.     |
| An old save state cannot load   | Open it in the executable that created it. Use a memory card save to transfer progress between builds.  |

## Pocket Guide

Press `F6` (or the bound **Pocket Guide** shortcut) to open the in-overlay reader. **BOF3 Codex**
contains built-in reference sections for start/controls, story route, party roles, Dragon Genes and
forms, masters, skills, Examine skills, equipment, items, towns and shops, battles, fishing and
Manillo, Fairy Village, the Desert of Death, secrets/missables and Enhanced options. Use
`Tab`/`Shift+Tab` to switch between **BOF3 Codex** and **Local Guides**.

In the reader, move with the directional pad or arrow keys, `Confirm`/page for a page step,
`First`/`Last` for top/bottom, and open search with the Search key. Put your own `.txt` or `.md`
walkthroughs in a `guides/` folder beside the executable, your working directory or the data folder;
they appear under **Local Guides** and keep per-file reading positions.

## Common commands

Run these examples from a shell that can find `bof3-enhanced`. Use the executable's path if needed.

| Command                                        | Use it to                                                                                   |
| ---------------------------------------------- | ------------------------------------------------------------------------------------------- |
| `bof3-enhanced --help`                         | See player options.                                                                         |
| `bof3-enhanced --help-all`                     | See all options, including developer tools.                                                 |
| `bof3-enhanced --version`                      | Print version, short commit and build type.                                                 |
| `bof3-enhanced --build-info`                   | Print full commit hash, build type, compiler and target.                                    |
| `bof3-enhanced --check-update`                 | Advanced: ask GitHub whether a newer release exists, then exit.                             |
| `bof3-enhanced --download-update --out DIR`    | Advanced: download and SHA-256-verify the latest release archive for this platform.         |
| `bof3-enhanced --fullscreen`                   | Start fullscreen. Use `--windowed` for a window.                                            |
| `bof3-enhanced --set qol.skip_logo=true`       | Skip the logo for this run.                                                                 |
| `bof3-enhanced --log-channel cd=debug,spu=off` | Filter log channels. Use `--log-level` for the overall level.                               |
| `bof3-enhanced --vanilla`                      | Play with console-fidelity settings and without cheats, fast-forward, rewind, or autosaves. |

[Memory card import and export](docs/settings.md#command-line) ·
[Localization](https://github.com/raulcorreia7/bof3-enhanced/blob/main/docs/localization.md) ·
[Third-party notices](NOTICE)
