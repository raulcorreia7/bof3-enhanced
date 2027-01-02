# Settings and controls

Release builds compile save states, rewind, suspend, and crash backup out
(`-DBOF3_SAVE_STATES=OFF`); use memory cards to keep progress. Developer builds with
`-DBOF3_SAVE_STATES=ON` enable those slots and bindings.

[CLI flags](#command-line) · [Open Settings](#open-settings) · [Gameplay](#gameplay-and-presets) ·
[Controls](#controls) · [Display](#display-and-widescreen) · [Atmosphere](#atmosphere-and-lighting)
· [Saves & Config](#saves-and-configuration) · [TOML reference](#toml-reference)

## Command line

Common options work directly as CLI flags (no environment variables required) and override
`bof3.toml` for the current run:

| Flag                                     | Description                                                                      |
| ---------------------------------------- | -------------------------------------------------------------------------------- |
| `--disc PATH`                            | Open a `.cue`, `.bin`, `.iso`, or extracted USA disc folder                      |
| `--save-dir DIR`                         | Store memory cards (`card1.mcr`, `card2.mcr`) and screenshots in `DIR`           |
| `--preset NAME`                          | Apply a look or scene preset, including `vanilla`, `modern_hd` and `diorama`     |
| `--difficulty NAME`                      | Apply a gameplay preset (`off`, `balanced`, `dynamic`, `challenge`, `overdrive`) |
| `--dragon-tier N`                        | Set Dragon Trial tier (`0` to `20`; `0` = Off)                                   |
| `--widescreen MODE`                      | Set widescreen viewport (`auto`, `16_10`, `16_9`, `21_9`, `32_9`, `off`)         |
| `--fps MODE`                             | Set presentation frame limit (`vsync`, `adaptive`, `30`-`240`, `unlimited`)      |
| `--vsync MODE`                           | Set VSync (`auto`, `on`, `off`)                                                  |
| `--scale N`                              | Set internal 3D render scale (`0`/auto or `1`-`8`)                               |
| `--mute`                                 | Silence audio output for this run                                                |
| `--renderer MODE`                        | Select graphics backend (`auto`, `vulkan`, `software`; `opengles` on Android)    |
| `--fullscreen` / `--windowed`            | Start fullscreen or windowed                                                     |
| `--vanilla`                              | Console-fidelity defaults; disables config loading, mods, and assists            |
| `--set KEY=VALUE`                        | Override any canonical setting ID for this run                                   |
| `--config PATH`                          | Load and save settings from a custom `bof3.toml`                                 |
| `--log-file PATH` / `--log-channel SPEC` | Choose log file path or per-channel log levels (e.g. `cd=debug,spu=off`)         |
| `--doctor` / `--safe-mode`               | Print environment diagnostics, or launch with safe recovery defaults             |

Developer and capture flags are listed under `bof3-enhanced --help-all`:

| Developer flag            | Description                                                                    |
| ------------------------- | ------------------------------------------------------------------------------ |
| `--shader-dir DIR`        | Load runtime shader overrides from `DIR`                                       |
| `--update-dir DIR`        | Override the update staging/install directory                                  |
| `--replay-config-dir DIR` | Isolate headless capture config (`bof3.toml`, `mods.settings`) from user prefs |
| `--trace-file PATH`       | Write a TSV runtime event trace (`CORE_TRACE` equivalent)                      |
| `--frametime-log PATH`    | Write per-tick frame timing CSV (`CORE_FRAMETIME_LOG` equivalent)              |
| `--gpu-debug`             | Enable GPU validation/debug diagnostics                                        |

Export or import memory card slots as TOML or JSON (`--format toml|json`):

```sh
bof3-enhanced --save-export card1.mcr slot1.toml --slot 1 --format toml
bof3-enhanced --save-import other-card.mcr slot1.toml --slot 1
```

## Open settings

Select **Settings** on the title screen, or press **Escape** or **L3 + R3** during play. Use arrow
keys or D-pad to move, **Enter** or the bottom face button to select, and **Escape** or the right
face button to go back. For the original lettering and native menu layout, select **Display -> HUD &
Overlays -> UI Font -> Classic**. Modern keeps the game textures and uses smooth lettering.

| To change...                            | Open                                                                    |
| --------------------------------------- | ----------------------------------------------------------------------- |
| Mode preset, Dragon Trial, or QoL       | **Gameplay**                                                            |
| Memory cards or installed mods          | **Play -> Memory Cards** or **System -> Mods**                          |
| Picture, widescreen, or filters         | **Display**                                                             |
| Volume, output device, or audio quality | **Audio**                                                               |
| Gamepad layout or keyboard shortcuts    | **Controls -> Controller** or **Keyboard**                              |
| Menu language                           | **System -> Language & Packs** (see [localization.md](localization.md)) |
| Any setting by name                     | **Search Settings** in any tab                                          |

Set `title_settings_shortcut = false` under `[gameplay.qol]` to hide the title-screen shortcut.

## Gameplay and presets

Select **Gameplay -> Mode Preset** (`--difficulty` or `[gameplay.qol] mode_preset`) to apply a
curated gameplay bundle:

| Preset        | TOML value  | Behavior                                                                                                                                  |
| ------------- | ----------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| **Off**       | `off`       | Retail PS1 rules, original RNG, 1x message speed, 0% stat scaling, and all assists off.                                                   |
| **Balanced**  | `balanced`  | Modern RNG, 2x message speed, fast CD load, 125% run speed, light recovery, half master penalties, Balanced curve, Dragon Trial Off.      |
| **Dynamic**   | `dynamic`   | Balanced QoL plus Dynamic curve (125% stat scaling, 10% spell crit), Dragon Tier II, Standard AI Director, tiered bosses, adaptive packs. |
| **Challenge** | `challenge` | Unbiased Modern RNG, no free recovery, 25% step regen, retail rewards, Challenge curve, Dragon Tier V, Aggressive AI Director.            |
| **Overdrive** | `overdrive` | High-octane QoL, Overdrive curve (150% stat scaling, 15% spell crit, 75% AP/Dragon AP), Dragon Tier IV, Standard AI Director.             |
| **Custom**    | `custom`    | Manual settings that differ from a preset; individual edits persist across saves.                                                         |

Custom `schema = 1` presets can also live in `presets/<name>.toml` or inline under
`[presets.<name>]` in `bof3.toml`.

### Scaling, Dragon Trial, and RNG

- **Leveling Speed (`cheats.rewards.leveling_speed`):** Defaults to `150%` (`0%` = none, `100%` =
  retail). Independent of mode presets; only `--vanilla` and Hardcore lock it to `100%`.
- **Dragon Trial (`--dragon-tier` / `cheats.scaling.dragon_trial`):** Primary difficulty dial (`0`
  Off through `20` Dragon Tier XX), with optional Director (`off`, `gentle`, `standard`,
  `aggressive`).
- **Area Monster Level Scaling (`cheats.scaling.monster_level_scaling`):** Defaults to `off`. Bands
  (`under` `P-2`, `close` `P-1`, `equal` `P`, `over` `P+2`, `hard` `P+4`, or `custom` offset/target)
  scale bidirectionally (`1..255`), capping HP/AP at `32767` while preserving `65535` infinite
  values.
- **Pack and Boss scaling:** Configure `cheats.enemy_pack_scaling` (`off`..`adaptive`) and
  `cheats.boss_scaling_mode` (`native`, `level_matched`, `tiered`) independently.
- **Full scaling guide and simulator data:** See [scaling-balance.md](scaling-balance.md) for the
  five scaling curves, Dragon Tier progression, glossary, and simulator tables.
- **Random Rolls (`cheats.battle.rng`):** `original` (retail PS1 LCG, forced under `--vanilla` and
  Hardcore), `modern` (xoshiro256++ with bad-luck protection), `lucky` (faster pity + player edge),
  or `raw_modern` (unbiased xoshiro256++).
- **Game Fixes (`[gameplay.fixes]`):** `fix_desert_notes` (corrects two turns in US desert notes)
  and `fix_item_rollback` (preserves gear when canceling a queued battle item after swapping
  equipment). Both default to `false`.
- **Party Change Anywhere (`cheats.party_change_anywhere`):** `off`, `joined`, or `all`.
- **Enemy Action Tickets (`gameplay.enemy_action_tickets`):** Defaults to `auto` (`off`, `auto`,
  `tactical`, `aggressive`, `custom`). Coordinates oversized random enemy packs (`> 3` living
  enemies) with per-round action budgets without altering bosses, scripted fights, confused or
  charging foes, or small packs. Six sub-options tune the behavior:
  - `enemy_ticket_attackers` (`1`-`8`, default `3`): max offensive tickets per round in `custom`
    mode.
  - `enemy_ticket_aoe` (`0`-`3`, default `1`): max AoE offensive skills per round in `custom` mode.
  - `enemy_ticket_support` (`0`-`4`, default `2`): max heal/buff/debuff tickets per round in
    `custom` mode.
  - `enemy_ticket_defend` (`0`-`4`, default `2`): max defend tickets per round in `custom` mode.
  - `enemy_ticket_anti_dogpile` (default `true`): spreads single-target offensive hits across living
    party members instead of random focus-fire dogpiles.
  - `enemy_ticket_allow_examine` (default `true`): lets reserve enemies without tickets observe
    instead of defending.

## Controls

Keyboard and SDL gamepads drive pad 0 with hot-plug support. Rebind in **Controls** or under
`[input.keys]` and `[input.pad]`.

- **Sticks and triggers:** Left stick maps to 8 directions; right stick turns the camera with R1
  plus Left or Right; triggers map to `L2`/`R2`. Overlay menus use a separate deadzone and repeat
  cadence.
- **Vibration and screen shake (`[controls.options]`):** Opt-in (`0%` default) with independent
  **Combat**, **Field & Minigame**, and **Menu & UI** toggles, plus capped visual micro-shake (max
  2.4 logical pixels). Disabled in Classic and `--vanilla`.
- **Chords and radial wheel:** Join buttons with `+` (default **L3 + R3** opens Settings, **Back +
  Start** opens Help; **Guide** stays unbound for Steam/OS overlays). Hold **L3** to fast-forward.
  Tap **G** or **R3** for the 6-wedge radial wheel (use Q/E, shoulders, or mouse wheel on
  **Fast-Forward**, **Fast Run**, or **Text Speed** to adjust speed).
- **Text reveal:** Pressing confirm while dialogue is revealing completes the current page
  immediately without skipping the next page.

Under `[input]`, keymap accepts "modern" (default) or "classic". The classic preset uses arrows,
Z/X/A/S, Q/W, Return and Backspace. Explicit key bindings override the preset. Set confirm_layout to
"auto" (default), "western" (South confirms) or "japanese" (East confirms).

### Developer shortcuts and live reload

In developer mode, press F10 for the workbench, Ctrl+F10 for the profiler, Ctrl+F11 for the
inspector, and grave or Ctrl+Shift+C for the console. Alt+1 through Alt+9 jump to hall stations.

Run **make dev-hot** or **make watch** with watchexec, Ninja, mold, ccache, slangc and spirv-val
installed. Pass DISC and MODS_DIR as make variables. Edit game, UI or upscaler code to rebuild
affected modules. Host changes require a restart. HOT_SHADER_DIR selects the live Slang and SPIR-V
override directory. By default Ninja rebuilds affected stages, validates SPIR-V, and publishes
changed outputs to the watched build directory.

Linux dev builds watch automatically. Other builds opt in with `--hot-reload`. Vanilla disables
watching. Ctrl+F6 reloads all targets, including mods. Ctrl+F7 reloads only the game module. A
single toast reports elapsed time. The watcher also tracks ZIP packs, scripts, RML and RCSS. Use the
console commands **watch off** and **watch on** to suspend and resume automatic reloads.

<!-- BEGIN GENERATED:controls -->

| action             | keyboard                   | gamepad                                             |
| ------------------ | -------------------------- | --------------------------------------------------- |
| up                 | Up, W                      | dpad_up, left_stick_up                              |
| down               | Down, S                    | dpad_down, left_stick_down                          |
| left               | Left, A                    | dpad_left, left_stick_left, right_stick_left        |
| right              | Right, D                   | dpad_right, left_stick_right, right_stick_right     |
| cross              | Return, Space, Z           | south                                               |
| circle             | Left Shift, Right Shift, X | east                                                |
| square             | I, C                       | west                                                |
| triangle           | F, Backspace, V            | north                                               |
| l1                 | Q, PageUp                  | left_shoulder                                       |
| r1                 | E, PageDown                | right_shoulder, right_stick_left, right_stick_right |
| l2                 | 1, \[                      | left_trigger                                        |
| r2                 | 2, \]                      | right_trigger                                       |
| l3                 | 3                          | left_stick                                          |
| r3                 | 4                          | right_stick                                         |
| start              | T, Keypad Enter            | start                                               |
| select             | M, \\                      | back                                                |
| menu               | Escape                     | left_stick+right_stick                              |
| help               | F1                         | back+start                                          |
| radial             | G                          | right_stick                                         |
| fast_forward       | Tab                        | (none)                                              |
| quick_save         | F5                         | (none)                                              |
| quick_load         | F9                         | (none)                                              |
| prev_slot          | F2                         | (none)                                              |
| next_slot          | F3                         | (none)                                              |
| rewind             | F4                         | (none)                                              |
| fullscreen         | F11, Alt+Return            | (none)                                              |
| screenshot         | F12                        | (none)                                              |
| pause              | P                          | (none)                                              |
| soft_reset         | Ctrl+R                     | (none)                                              |
| fast_forward_cycle | Shift+Tab                  | (none)                                              |
| metrics_hud        | F8                         | (none)                                              |
| fast_forward_hold  | (none)                     | left_stick                                          |
| pocket_guide       | F6                         | back+north                                          |

<!-- END GENERATED:controls -->

## Display and widescreen

Select **Display -> Look Preset** (`--preset` or `[display] look_preset`):

| Look       | TOML value   | Picture                                                                                | Motion      |
| ---------- | ------------ | -------------------------------------------------------------------------------------- | ----------- |
| Vanilla    | `vanilla`    | Original 1x, console proportions, nearest sampling and PS1 color                       | Off         |
| Enhanced   | `enhanced`   | Auto, 2x MMPX textures, Pixel Art AA output, Subtle smoothing and CMAA2                | Smooth      |
| Smooth     | `smooth`     | Auto, 4x MSAA, 4x MMPX textures, Sharp Bilinear sampling and Lanczos output            | Smooth      |
| Steam Deck | `steam_deck` | 2x, original texture size and Pixel Art AA output                                      | Standard    |
| Modern HD  | `modern_hd`  | Auto, 4x MMPX textures, Pixel Art AA sampling and output, Balanced smoothing and CMAA2 | Smooth      |
| Custom     | `custom`     | Your own settings                                                                      | Your choice |

Enhanced, Smooth and Modern HD use 24-bit color, debanding and smoother movie colors. Steam Deck
keeps 24-bit color and reduces the work needed for each frame. All four use Smart texture selection.

In **Display**, choose a Look Preset, window mode, widescreen and frame limit. Expand **Advanced**
for VSync, Render Resolution and Screen Scaling. **Live Preview** is at the end of the page. During
a preview, Apply Draft and Revert Draft move to the top.

- **Render Resolution (`--scale` / `internal_res`):** `1x` to `8x`, or `0` (**Auto**: 4x on 800p, 5x
  on 1080p, 6x on 1440p, 8x on 4K).
- **Widescreen** (`--widescreen`) draws more of the world at the sides. **Auto** follows the screen
  through 16:10, 16:9, 21:9, 32:10, 32:9 and up to 4:1. **Off** restores 4:3.
- **Wide Boss Framing** (`display.wide_boss_framing`) requires widescreen and a non-Vanilla look. It
  gives Myria more space at the edge and completes Dragon Lord's wing from the original poses. Gaist
  and Sample 9 use new wing outlines drawn from their own sprite sheets. The camera makes room for
  the tips during the transformation and fight. Bosses keep their size. In the Sample 9 fight, the
  party gauges sit in two rows so you can see all three fighters. Turn this off to compare the
  original framing.
- **Battle Occlusion Reveal** helps you follow fighters behind scenery. **Backlit Rim** (default
  across non-Vanilla presets) keeps foreground walls solid while tracing a crisp edge around hidden
  fighters. **Dithered Stipple** opens a subtle Bayer-screened cutout toward the sprite center, and
  **Soft Cutaway** feathers an opening inside continuous wall depth. Earlier choices remain
  available: **Silhouette**, **Translucent**, **Contour**, **Watercolor**, **Soft Window**,
  **Fresnel Glass**, and **Chrysm Echo** (**Reduced Motion** and **Flash Reduction** keep the
  outline and turn off the glints). Choose **Off** to let scenery cover the fighters.
- **Pixel Art Smoothing** keeps single-pixel details visible while softening stepped diagonals.
  Choose **Subtle** for a light touch, or **Off** for the original corners.
- **Smooth Sprite Outlines** softens the steps where a character meets the scenery at 2x internal
  resolution or higher. It uses the color of the painted outline around hair, boots and hems. This
  option defaults to off. Pick a Look and Scene first, then turn it on under **Rendering &
  Anti-Aliasing -> Advanced**.
- **Screen Scaling (`aspect`):** `fit`, `fit_crt`, `integer`, `zoom_fill`, or `stretch`.
- **VSync & Frame Limit (`--vsync`, `--fps`):** `vsync = auto` engages Harmonic VSync Lock on
  60/90/120/150/180/240 Hz displays when Motion Smoothing is `smooth` or `fluid`. `frame_limit`
  (`vsync`, `adaptive`, `30`-`240`, `unlimited`) caps presentation without changing game speed.
- **Decoupled Render (`decoupled_render`):** Presents at the frame limit or display refresh
  independently of Motion Smoothing while keeping PS1 simulation at 1x console cadence.
- **Precise Geometry** under **Display -> Rendering & Anti-Aliasing** keeps 3D surfaces and
  projected spell effects steady at higher resolutions. Turn it off for whole-pixel positions and
  affine texture mapping. Lighting still uses scene depth. Vanilla leaves it off.
- **Motion Smoothing** interpolates movement between game frames. See [rendering.md](rendering.md).
- **Renderer backend (`--renderer`):** `auto`, `vulkan`, or `software` (Android `auto` tries Vulkan
  -> Hardware OpenGL ES -> Software).

## Atmosphere and lighting

Choose **Display -> Look Preset** first. Then open **Atmosphere & Lighting -> Scene Preset** on
Vulkan. A new Look can reset scene controls.

Choose **Diorama** for the full scene preset. To keep your current lighting and water choices, open
**Color & Surfaces -> Diorama Details** instead. This switch adds reflected floor light and protects
sprite edges during smoothing. It leaves direct world lighting and projected shadows under their own
controls.

All scene presets preserve the game's original bright palette by default (`base_light = 100`,
`color_grade = "off"`, `experimental_shadow_mode = "off"`). Lower **Scenery Brightness**
(`video.base_light`, `50`-`100%`) or choose a **Color Grade** manually if you want a darker or
stylized look for lamps and spells.

- **Vanilla:** turns all scene lighting and effects off.
- **Crisp HD:** subtle in-world lights, Modern Shadows, contact shadows, and low ambient occlusion.
- **2D HD:** radiance cascades, water effects, subtle bloom, PBR shading, and spell/combat effects.
- **2D HD+:** high-detail radiance with All Spell Lights, stronger materials, and spell auras.
- **Diorama:** high radiance, medium ambient occlusion, balanced bloom, and **Diorama Details**
  enabled at original brightness and color grade. **Depth of Field** starts off so the whole scene
  stays sharp; turn it on to soften distant backgrounds while keeping actors and menus sharp.

Key shadow and effect toggles:

- **Modern Shadows (`video.modern_shadows`):** decoupled from Diorama Details and enabled by default
  in non-Vanilla looks and scene presets. Casts depth-aware 3D projected shadows from actors and
  scenery without darkening the scene (`shadow_strength` defaults to `55%`). Soft Shadows can still
  draw simpler shadows when Modern Shadows is off.
- **Hide Painted Shadows (`video.hide_painted_shadows`):** defaults to `false`. Hides the original
  baked-in PS1 painted ground shadows on field maps when you prefer modern dynamic shadows instead.
- **Contact Shadows & Light Beams:** use **Contact Shadows** to ground characters on the floor, or
  choose **Light Beams** under **Shadows and Beams** (`experimental_shadow_mode`) to catch dust from
  **Ambient Particles**. With modern lighting and Radiance Cascades, this setting also controls
  rising sparks above molten rock and faint glints around the chrysm in Dauna Mine.
- **Time & Weather:** choose your scene before setting time of day or weather (`Drizzle`,
  `Blizzard`, `Changing Skies`, etc.). Enclosed rooms stay sheltered.
- **Spell & Combat Particles:** **Spell Particles** controls casts and impacts; **Combat Particles**
  controls hits separately. Under **Accessibility**, **Reduced Motion** stops added shake,
  particles, flicker, and impact ripples without affecting motion smoothing or original animations;
  **Flash Reduction** softens white flashes and turns off extra spell sparks and light beams.

```sh
bof3-enhanced --preset diorama
bof3-enhanced --set video.scene_preset=diorama --set video.day_night_cycle=dusk --set video.weather=rain
```

See [scene depth and lighting](rendering.md#scene-depth-and-lighting) for limitations. Software
rendering and `--vanilla` skip these effects.

To restrict **Selective Glow** to custom colors (1 to 4 `0xRRGGBB` entries):

```toml
[display.filters]
display_effect = "selective_glow"

[display.atmosphere]
glow_colors = [0xC073FF, 0xFFE593]
```

## Saves and configuration

| File                                               | Location                                                                                 |
| -------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| `bof3.toml`                                        | User settings folder, or beside the executable when `portable.txt` / `bof3.toml` exists  |
| Memory cards (`card1.mcr`, `card2.mcr`)            | `saves/` under the settings folder, or `--save-dir DIR`                                  |
| Manual states (`slot_1.b3s` through `slot_10.b3s`) | `states/` under the saves folder (`-DBOF3_SAVE_STATES=ON` builds only)                   |
| Screenshots (PNG, **F12**)                         | `screenshots/` under the saves folder (or executable folder in portable mode)            |
| `bof3.log`, `bof3.previous.log`                    | Beside the executable, falling back to the settings folder (`--log-file PATH` overrides) |

- **`bof3.toml`:** Requires `schema_version = 1` (or `schema = 1`). Invalid or outdated files are
  atomically replaced with canonical defaults. Run `bof3-enhanced --doctor` to see resolved paths.
- **`--vanilla`:** Disables config loading, cheats, fast-forward, intro fade, and save states;
  memory cards stay in memory unless `--save-dir` is given. Flags after `--vanilla` still apply.
- **Updates:** `bof3-launcher` reads `[system.updates]` and `[system.content]` from `bof3.toml`. See
  [updates.md](updates.md).
- **Logging:** `NO_COLOR` disables terminal colors. Headless runs write a log file only when
  `--log-file` is passed.

### Share saves

Open **Play > Memory Cards > Share Saves**. Choose **Individual Save** and a slot, **Full Memory
Card** and a card, or **Multiple Memory Cards** for both mounted cards. Auto selects the first
occupied single block for export and the first free block for import. A numbered slot can replace an
existing single-block save. Save to each card before exporting it.

**Export Save String** copies compressed `BOF3S1:` text locally. **Share via Paste URL** publishes
the selected data only after confirmation and copies the link. The default service is
`https://paste.rs/`. You can edit **Paste Service** to use an HTTPS endpoint that accepts a plain
text POST and returns a raw URL. Anyone with access to the paste can read the saves. A full card
includes every game on that card.

For import, select the matching scope and destination. Enter the string or raw HTTPS link in **Save
String or URL**, or choose **Paste from Clipboard**, then confirm **Import Save**. Pastebin,
dpaste.org and Rentry page links convert to raw links. For Gist, use the raw URL. The game checks
the header, size and CRC before replacing files. Each existing file gets a timestamped `.bak` copy
beside it. Load the restored save from the game's load menu.

The console uses the same card and slot selection. Run `save export slot`, `save export card` or
`save export cards` to copy. Run `save import card` to read the clipboard, or append the string or
URL. Use `slot` or `cards` for the other scopes.

From the command line, choose `slot`, `card`, `cards` or `state` as the format. For `cards`, supply
a directory containing `card1.mcr` and `card2.mcr`. For `state`, supply a compatible `.b3s` file. A
single share decompresses to at most 1,049,600 bytes including its header. Use a single hyphen for
standard input or output. Keep the game closed during CLI imports.

```sh
bof3-enhanced --save-export card1.mcr - --format slot --slot 2
bof3-enhanced --save-import card2.mcr - --format slot < save.txt
bof3-enhanced --save-export saves pair.txt --format cards
bof3-enhanced --save-import saves - --format cards < pair.txt
bof3-enhanced --save-import card1.mcr "$RAW_URL" --format card
```

To publish explicitly, use `bof3-enhanced --save-upload card1.mcr "$ENDPOINT" --format card`.

## TOML reference

Keep the schema line at the top of a new file. When editing an existing file, copy only the keys you
want to change into their matching sections. Explicit values can override a preset.

<!-- BEGIN GENERATED:settings -->

```toml
schema_version = 1

[display]
look_preset = "modern_hd"  # vanilla, enhanced, smooth, steam_deck, modern_hd. Manual changes may show Custom.
vsync = "auto"  # auto, off, on
frame_limit = "vsync"  # vsync, adaptive, 30, 60, 90, 120, 144, 240, unlimited
decoupled_render = true  # Draw frames at your frame limit or monitor refresh rate for smoother motion while keeping original game speed
# off, silhouette, translucent, contour, watercolor, soft_window, fresnel_glass, chrysm_echo, backlit_rim, dither_stipple, soft_cutaway
battle_occlusion_reveal = "backlit_rim"
wide_boss_framing = true  # Show more of large bosses in widescreen

[display.window]
width = 0  # Saved window width in pixels
height = 0  # Saved window height in pixels
fullscreen = true  # Borderless fullscreen window

[display.resolution]
internal_res = 0  # 0, 1, 2, 3, 4, 5, 6, 7, 8
aspect = "fit"  # fit, fit_crt, integer, zoom_fill, stretch
widescreen = "auto"  # off, auto, 16_10, 16_9, 21_9, 32_9
opening_movie = "auto"  # auto, native, 720, 1080, 1440

[display.rendering]
texture_filter = "pixel_art_aa"  # nearest, bilinear, sharp_bilinear, pixel_art_aa, pixel_art_smooth
pixel_art_smoothing = "balanced"  # off, subtle, balanced, strong
sprite_contours = false
texture_scale = "4x"  # off, 2x, 4x, 8x, 16x
aa = "msaa_2x"  # off, msaa_2x, msaa_4x, ssaa_2x
texture_policy = "smart"  # all, polys_only, sprites_only, smart
precise_geometry = true  # Reduce jitter in 3D scenery and projected spell effects
motion_interpolation = "smooth"  # off, standard, smooth, fluid

[display.filters]
output_filter = "pixel_art_aa"  # sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, lanczos, cas, fsr1, pixel_art_smooth
post_aa = "cmaa2"  # off, fxaa, smaa, cmaa2
cas_sharpness = 0  # Sharpening strength when Output Filter is set to Sharpen (0 uses the default)
display_effect = "off"  # off, crt, selective_glow, crt_heavy, ntsc, lcd, ntsc_crt, ntsc_crt_heavy, cool_shadows

[display.color]
dither = "deband"  # auto, off, on, deband
color_24bit = true  # Use fuller 24-bit color instead of classic 15-bit PS1 color for smoother gradients
chroma_smooth = true  # Reduce blocky color artifacts in pre-rendered movie cutscenes while keeping them sharp
hdr = "off"  # off, auto, on
hdr_peak_nits = 1000  # Brightest highlight level for your HDR display in nits (200 to 4000)
hdr_paper_white_nits = 200  # Brightness level for menus and normal white areas in HDR (80 to 500)
tonemap = "none"  # none, reinhard, aces, agx, khronos_pbr_neutral

[display.hud]
metrics_hud = "off"  # off, simple, detailed
hud_opacity = 45  # HUD background opacity percent
hud_corner = "top_left"  # top_left, top_right, bottom_left, bottom_right
input_display = false  # On-screen controller input overlay
info_panel = false  # Enemy HP, steal and drop in battle, encounter steps and desert water on the field
neutral_overlay = false
ui_font = "modern"  # game, pixel, modern, game_hq
ui_scale = 100  # Make overlay menus, text, and HUD elements larger or smaller

[display.accessibility]
flash_reduction = false  # Soften full-screen white flashes
reduced_motion = false  # Stop added shake, particles, lamp flicker and impact distortion. Keep the original battle animations and your motion smoothing setting

[display.atmosphere]
scene_preset = "vanilla"  # vanilla, crisp_hd, hd2d, hd2d_plus, diorama. Manual changes may show Custom.
diorama_details = false  # Add reflected ground light and protect sprite edges during smoothing. Keep your current water, bloom and color grade settings
day_night_cycle = "off"  # off, dawn, day, dusk, night, fast, slow, golden, blue_hour, overcast, blood_moon
weather = "off"  # off, showers, drizzle, rain, storm, snow, blizzard, sandstorm, leaves, fireflies, embers, chrysm_motes
color_grade = "off"  # off, gold, cool, rich, pastel, filmic_neutral, vibrant_jrpg, twilight_noir, sepia_memory
depth_fog = "off"  # off, subtle, balanced, strong
scene_detail = "off"  # off, subtle, balanced, strong
surface_sheen = "off"  # off, subtle, balanced, strong
depth_of_field = "off"  # off, subtle, balanced, strong
bloom = "off"  # off, subtle, balanced, strong
radiance_cascades = "off"  # off, low, medium, high, ultra
base_light = 100  # Scenery Brightness with Radiance Cascades (50 to 100 percent; 100 preserves original brightness)
radiance_all_lighting = false  # Let every bright spell, spark and beam light nearby surfaces when Radiance Cascades is on
contact_shadows = "off"  # off, subtle, balanced, strong
pbr_micro_relief = "off"  # off, subtle, balanced, strong
spell_impact_fx = "off"  # off, subtle, balanced, strong
spell_particles = "off"  # off, subtle, balanced, strong
modern_shadows = true  # Cast depth-aware 3D projected shadows from actors and scenery without darkening the scene
hide_painted_shadows = false  # Hide baked-in PS1 painted ground shadows on field maps
soft_shadows = "low"  # off, low, medium, high, ultra
light_intensity = 65  # Brightness of colored light and shafts (25 to 300 percent)
light_reach = 80  # Distance traveled by light from fires and spells (25 to 250 percent)
shadow_strength = 55  # Darkness of projected sprite shadows (0 to 250 percent)
ambient_occlusion = "off"  # off, low, medium, high, ultra
rim_lighting = "off"  # off, subtle, balanced, strong
ambient_particles = "off"  # off, subtle, balanced, strong
water_effects = "off"  # off, subtle, balanced, strong
pbr_shading = "off"  # off, subtle, balanced, strong
combat_particles = "off"  # off, subtle, balanced, strong
status_aura_fx = "off"  # off, subtle, balanced, strong
battle_modern_fx = "off"  # off, subtle, balanced, strong
experimental_pbr_mode = "off"  # off, anisotropic_cel, chrysm_iridescence, hybrid_plus
experimental_shadow_mode = "off"  # off, raymarch_umbra, emitter_volumetrics, hybrid_plus
experimental_spell_aura_mode = "off"  # off, elemental_prism, halo_ribbons, hybrid_plus

[audio.volume]
volume = 1.0  # Master output volume
music_volume = 1.0  # Music (BGM / XA) volume
sfx_volume = 1.0  # Sound effects volume
muted = false  # Silence all audio output

[audio.output]
latency = "balanced"  # Audio output latency target (kept above a safe minimum for your device)
low_pass = false  # Gentle analog-style low-pass filter on audio output
character = "off"  # Warm softens treble, Clear brings out detail (off, warm, or clear)
voice_interpolation = "gaussian"  # SPU voice resampling filter (gaussian, cubic_hermite, or sinc8)
mix_quality = "hardware16"  # Internal SPU mixer precision (hardware16 or studio_float32)
stereo_width = 1.0  # Stereo imaging width for Studio Float32 mixing (0.0 mono, 1.0 natural, 1.5 wide)
device = ""  # Audio playback device name (empty uses system default)

[audio.behavior]
mute_output = false  # Mute system audio output while still running the SPU mixer and --audio-out ([audio] mute_output)
mute_on_focus_loss = false  # Mute audio when the window loses focus
pause_on_focus_loss = false  # Pause simulation when the window loses focus
fast_forward_audio = "time_stretch"  # Audio while fast-forwarding: time stretch keeps pitch, pitch shift follows speed, mute fades to silence

[gameplay.speed]
fast_forward_speed = 4  # Fast-forward speed multiplier (0 for uncapped, or 1-100 exact; quick presets: 2, 3, 4, 8, 16, 32, 0)
fast_forward_mode = "hold"  # Fast-forward activation mode (hold or toggle)
fast_cd_load = false  # Accelerate non-streaming CD loads within the game's sector buffer limit ([qol] fast_cd_load)
battle_fast_forward = false  # Speed up simulation automatically while in battle
loading_turbo = false  # Speed up area and battle loading screens automatically
asset_cache = true  # Cache decompressed EMI/VFS entries in a bounded LRU with background prefetch
async_texture_decode = true  # Decode mod replacement textures off-thread into a bounded LRU cache

[gameplay.qol]
master_alert = false  # Show a notice when a party member can learn a skill from their master
fast_run = false  # Run faster on the field and world map using the configured Fast Run speed
fast_run_speed = 150  # Field running speed (10%-1000%, default 150%; keeps walking speed untouched)
desert_compass = false  # Show live compass heading, Oasis direction, and route hint in the Desert of Death
fairy_speed = 1  # Fairy Village progression ticks per battle (0-1000x; 0 = off, 1x is retail)
mode_preset = "off"  # Curated gameplay preset (off, balanced, dynamic, challenge, overdrive, or custom)
always_run = false  # Keep the game's auto-run option switched on
always_sort = false  # Keep inventory and ability lists sorted in the last chosen order
message_speed = "1"  # Dialogue reveal speed (0/instant, or 1-64x; quick presets: 1, 2, 4, instant)
intro_fade = false  # Smoothly fade in the first frame on launch
skip_logo = false  # Skip the startup publisher logo movie
quick_title = true  # Shorten the loading pause after the logo without skipping the movie
title_settings_shortcut = true  # Offer a shortcut to Enhanced settings on the title screen

[gameplay.fixes]
fix_desert_notes = false  # Correct two wrong turns in the written desert route
fix_item_rollback = false  # Preserve gear when cancelling a queued battle item after changing equipment

[gameplay.enemy_action_tickets]
enemy_action_tickets = "auto"  # off, auto, tactical, aggressive, custom (coordinates oversized random packs > 3 enemies)
enemy_ticket_attackers = 3  # Max offensive tickets per round in custom mode (1-8)
enemy_ticket_aoe = 1  # Max AoE offensive skills per round in custom mode (0-3)
enemy_ticket_support = 2  # Max heal/buff/debuff support tickets per round in custom mode (0-4)
enemy_ticket_defend = 2  # Max defend tickets per round in custom mode (0-4)
enemy_ticket_anti_dogpile = true  # Spread single-target offensive hits across living party members
enemy_ticket_allow_examine = true  # Let reserve enemies without tickets observe instead of defending

[cheats.rewards]
leveling_speed = 150  # Global EXP multiplier for all rewards (-10000% to +10000%, default 150%; <=0% = none, 100% is retail)
zenny_multiplier = 1  # Battle zenny reward multiplier (-1000 to +1000x; <=0 = none)
drop_rate_multiplier = 1  # Battle item drop rate multiplier (-1000 to +1000x; <=0 = none)
item_multiplier = 1  # Multiplier applied to received item quantities (-1000 to +1000x; <=0 = none)
bench_exp_percent = 0  # Share of battle EXP that benched party members earn (-10000% to +10000%)

[cheats.battle]
uncapped_damage = false  # Raise damage (9999 -> 32767), battle stat (999 -> 32767), and enemy level (999 -> 9999) limits
escape_rate_mode = "retail"  # Escape success (retail, 2x, guaranteed, smart pity outside boss battles)
escape_rate_percent = 100  # Fine multiplier for flee odds (0% blocks escaping, 100% default, up to 1000%)
post_battle_recovery = "off"  # After a fight (all party members): cleanse, revive, revive + cleanse, or full restore
battle_regen_percent = 0  # End-of-round HP/AP regen or drain for party and enemies (-5000% to +5000%, 0% off; HP 2% + soft-capped DEF, AP 1.5% + soft-capped INT, non-lethal drain, party +10% edge, Peco extra +10%)
ap_cost_percent = 100  # Ability AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
dragon_ap_percent = 100  # Dragon transformation AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
rng = "original"  # Original (PS1), Modern (Fair), Lucky (Generous), or Modern (Unbiased)

[cheats.scaling]
scaling_curve = "off"  # Progression curve for combat and level scaling (5 curves: off, balanced, dynamic, challenge, overdrive)
dragon_trial = 0  # Challenge and reward tier (0 = off, 1-20 = Dragon Tier I through XX)
dragon_trial_director = "off"  # Adaptive Director around your baseline (off, gentle, standard, aggressive)
max_level = 99  # Maximum reachable party level (99 retail, up to 255 unlocked with extended growth and caps)
magic_int_scaling = 0  # Scale offensive magic and dragon damage for party and enemies with Intelligence (-5000% to +5000%, 0% off; party +10% edge)
healing_int_scaling = 0  # Scale HP healing (and Heal vs undead) for party and enemies with Intelligence (-5000% to +5000%, 0% off; party +10% edge)
skill_pwr_scaling = 0  # Scale physical attacks, skills, and breath for party and enemies with Power and Agility (-5000% to +5000%, 0% off; party +10% edge)
crit_agi_scaling = 0  # Adjust critical and reprisal chance with Agility for party and enemies (-5000% to +5000%, 0% off; capped 0-100%, party +10% edge)
turn_speed_scaling = 0  # Scale turn-order priority for party and enemies with Agility (-5000% to +5000%, 0% off; max 32767, party +10% edge)
monster_level_scaling = "off"  # Scale area enemies up or down to a party-level band or custom offset/target (off, under -2, close -1, equal, over +2, hard +4, custom); off by default in all presets so Dragon Trial is the primary difficulty knob
monster_level_offset = -1  # Relative enemy level offset from party average (-9999 to +9999; editing switches preset to custom when scaling is active)
monster_level_target = 0  # Fixed enemy target level (0 = use offset, 1-9999 = force exact level; switches preset to custom when scaling is active)

[cheats.skills]
master_learn_all = false  # A master teaches every skill a member qualifies for in one talk, one message each
free_skill_notes = false  # Allow transferring skills in camp without spending Skill Ink
learn_rate_mode = "retail"  # Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed, fast pity)
learn_rate_percent = 100  # Fine multiplier for Examine skill learn odds (0% blocks learning, 100% default, up to 10000%)
steal_rate_mode = "retail"  # Steal success (retail, pity per miss, 2x, 3x, guaranteed)
steal_rate_percent = 100  # Fine multiplier for Steal and Pilfer odds (0% blocks, 100% default, up to 10000%)
master_penalty_mode = "retail"  # Negative master level-up modifiers (retail, half, none)
master_level_mode = "retail"  # Levels needed per master lesson (retail, half, one)

[cheats.exploration]
no_random_encounters = false  # Disable random battles on the field and world map
encounter_rate = 100  # Random battle frequency in percent of retail (-10000% to +10000%, default 100%; <=0% off)
field_step_regen = "light"  # HP and AP regen/drain preset while walking (off, light 50%, medium 100%, strong 200%, custom)
field_step_regen_percent = 50  # Exact HP and AP regen/drain rate while walking (-5000% drain to +5000% regen; non-lethal HP floor 1, AP floor 0)
shop_buy_percent = 100  # Shop buying price multiplier (-10000% to +10000%, default 100%; <=0% = free)
shop_sell_percent = 100  # Shop selling price multiplier (-10000% to +10000%, default 100%; <=0% = 0 sell)
desert_water_mode = "retail"  # Water drain in the desert (retail, half, none)

[cheats.minigames]
fish_multiplier = 1  # Multiplier applied to caught fish quantities (-1000 to +1000x; <=0 = none, 99 stack)
keep_fishing_lure = false  # Keep your equipped lure if the fishing line snaps
fishing_tension_mode = "retail"  # Line tension before it snaps (retail, forgiving, relaxed, no snap)

[cheats.level_lock]
level_lock = 0  # Per-character EXP lock bitmask (0 = none, 255 = all characters)

[controls.options]
vibration_strength = 0  # Master controller vibration strength (0 disables)
vibration_combat = true  # Vibrate on hits, crits, spells, status, and battle outcomes
vibration_field = true  # Vibrate on chests, encounters, floor hazards, fishing, and minigames
vibration_ui = true  # Subtle controller ticks for menu cursors, confirms, errors, and saves
screen_shake = 0  # Subtle visual micro-shake on heavy impacts (0 disables)
turbo_confirm = false  # Rapid-fire confirm button while held

[controls.prompts]
glyph_style = "auto"  # Button icons in prompts. Auto matches the connected controller.

[controls.radial]
slot_1 = "card_save"  # Command assigned to radial menu wedge 1 (North)
slot_2 = "screenshot"  # Command assigned to radial menu wedge 2 (North-East)
slot_3 = "pause"  # Command assigned to radial menu wedge 3 (South-East)
slot_4 = "fast_forward"  # Command assigned to radial menu wedge 4 (South)
slot_5 = "fast_story"  # Command assigned to radial menu wedge 5 (South-West)
slot_6 = "menu"  # Command assigned to radial menu wedge 6 (North-West)

[controls.touch]
touch_opacity = 65  # Opacity of on-screen virtual touch controls (15%-100%)
touch_scale = 100  # Size multiplier for on-screen virtual touch controls (75%-135%)
touch_layout = "standard"  # Spacing preset for on-screen touch controls (Compact, Standard, Spread)
touch_stick_mode = "dpad"  # Switch between 8-way virtual D-Pad and Analog Stick
touch_haptics = true  # Short tactile pulse when pressing on-screen virtual controls
touch_auto_dim = true  # Dim the controls after a few seconds without touch input

[mods]
allow_native_mods = false  # Allow unsandboxed native code (.so/.dll) mod plugins to load
catalog_urls = []  # Extra HTTPS mod catalog URLs in addition to the official catalog

[achievements]
enabled = false  # Enable RetroAchievements integration using a saved local token
hardcore = false  # Enforce Hardcore integrity rules (locks cheats, rewind, save-state load, and Dev Room)
notifications = true  # Show HUD toast notifications for sign-in, game load, and achievement unlocks
username = ""  # RetroAchievements display username (tokens stay in a private 0600 credentials file, never in bof3.toml)

[system.updates]
check_automatically = true  # Check the update feed before the startup movie without blocking startup or play
channel = "stable"  # Release channel: stable (latest release) or prerelease (newest release)
target = "auto"  # Release target triple; auto matches this platform
repository = "raulcorreia7/bof3-enhanced"  # GitHub owner/repository for the default feed and download base
feed_url = ""  # Release API JSON URL; empty uses the official GitHub feed for the repository
download_base = ""  # Release asset URL prefix ending with /; empty uses the official GitHub URL
allow_custom_source = false  # Explicitly allow HTTPS update sources outside the official GitHub repository
prompt_enabled = true  # Ask before applying available game or registered content updates at startup
auto_apply = false  # Install available updates at startup without asking
show_changelog = true  # Show release notes in the startup update prompt
prompt_timeout_seconds = 10  # Seconds before continuing with the current game when no choice is made; 0 waits forever
check_frequency_hours = 0  # Minimum hours between automatic update checks; 0 checks every startup
skip_version = ""  # Release version skipped by automatic update prompts

[system.content]
enabled = true  # Check the registered content manifest before startup
manifest_url = ""  # HTTPS URL of the registered content manifest; empty uses bundled content-registry.toml
manifest_file = ""  # Local registered content manifest path; requires content.allow_custom_source = true
allow_custom_source = false  # Allow HTTPS content URLs outside the official release allowlist and local manifests
auto_update = false  # Install available registered content updates at startup without asking when no game update is pending

[system.log]
level = "info"  # Log error, warn, info or debug and above (default: info; [log] level in the file)
channels = ""  # Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)

[system.developer]
debug_vram = false  # Show the full 1024x512 PS1 VRAM
developer_mode = false  # Reveal the Developer tab and enable the debug console

[saves]
card1 = "card1.mcr"  # Memory card image file name for Slot 1
card2 = "card2.mcr"  # Memory card image file name for Slot 2

[disc]
path = ""  # The same, as a switch
```

<!-- END GENERATED:settings -->
