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
| `--preset NAME`                          | Apply a look preset (`vanilla`, `enhanced`, `smooth`, `steam_deck`, `modern_hd`) |
| `--difficulty NAME`                      | Apply a gameplay preset (`off`, `balanced`, `dynamic`, `challenge`, `overdrive`) |
| `--dragon-tier N`                        | Set Dragon Trial tier (`-5` to `16`; `0` = Standard)                             |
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
face button to go back. Mouse point-and-click works everywhere in the overlay.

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
- **Dragon Trial (`--dragon-tier` / `cheats.scaling.dragon_trial`):** Primary difficulty knob (`-5`
  Whelp V through `0` Standard/bit-exact identity up to `+16` Kaiser XVI), with optional AI Director
  (`off`, `gentle`, `standard`, `aggressive`).
- **Area Monster Level Scaling (`cheats.scaling.monster_level_scaling`):** Defaults to `off`. Bands
  (`under` `P-2`, `close` `P-1`, `equal` `P`, `over` `P+2`, `hard` `P+4`, or `custom` offset/target)
  scale bidirectionally (`1..255`), capping HP/AP at `32767` while preserving `65535` infinite
  sentinels.
- **Pack and Boss scaling:** Configure `cheats.enemy_pack_scaling` (`off`..`adaptive`) and
  `cheats.boss_scaling_mode` (`native`, `level_matched`, `tiered`) independently.
- **Full math and simulator data:** See [scaling-balance.md](scaling-balance.md) for the five
  scaling curves, 9 typed entrypoints, Dragon Tier exponents, and `balance-sim` tables.
- **Random Rolls (`cheats.battle.rng`):** `original` (retail PS1 LCG, forced under `--vanilla` and
  Hardcore), `modern` (xoshiro256++ with bad-luck protection), `lucky` (faster pity + player edge),
  or `raw_modern` (unbiased xoshiro256++).
- **Game Fixes (`[gameplay.fixes]`):** `fix_desert_notes` (corrects two turns in US desert notes)
  and `fix_item_rollback` (preserves gear when canceling a queued battle item after swapping
  equipment). Both default to `false`.
- **Party Change Anywhere (`cheats.party_change_anywhere`):** `off`, `joined`, or `all`.

## Controls

Keyboard and SDL gamepads drive pad 0 with hot-plug support. Rebind in **Controls** or under
`[input.keys]` and `[input.pad]`.

- **Sticks and triggers:** Left stick maps to 8 directions; right stick turns the camera
  (`L1`/`R1`); triggers map to `L2`/`R2`. Overlay menus use a separate deadzone and repeat cadence.
- **Vibration and screen shake (`[controls.options]`):** Opt-in (`0%` default) with independent
  **Combat**, **Field & Minigame**, and **Menu & UI** toggles, plus capped visual micro-shake (max
  2.4 logical pixels). Disabled in Classic and `--vanilla`.
- **Chords and radial wheel:** Join buttons with `+` (default **L3 + R3** opens Settings, **Back +
  Start** opens Help; **Guide** stays unbound for Steam/OS overlays). Hold **L3** to fast-forward.
  Tap **G** or **R3** for the 6-wedge radial wheel (use Q/E, shoulders, or mouse wheel on
  **Fast-Forward**, **Fast Run**, or **Text Speed** to adjust speed).
- **Text reveal:** Pressing confirm while dialogue is revealing completes the current page
  immediately without skipping the next page.

<!-- BEGIN GENERATED:controls -->

| action             | keyboard        | gamepad                           |
| ------------------ | --------------- | --------------------------------- |
| up                 | Up              | dpad_up, left_stick_up            |
| down               | Down            | dpad_down, left_stick_down        |
| left               | Left            | dpad_left, left_stick_left        |
| right              | Right           | dpad_right, left_stick_right      |
| cross              | Z               | south                             |
| circle             | X               | east                              |
| square             | A               | west                              |
| triangle           | S               | north                             |
| l1                 | Q               | left_shoulder, right_stick_left   |
| r1                 | W               | right_shoulder, right_stick_right |
| l2                 | 1               | left_trigger                      |
| r2                 | 2               | right_trigger                     |
| l3                 | 3               | left_stick                        |
| r3                 | 4               | right_stick                       |
| start              | Return          | start                             |
| select             | Backspace       | back                              |
| menu               | Escape          | left_stick+right_stick            |
| help               | F1              | back+start                        |
| radial             | G               | right_stick                       |
| fast_forward       | Tab             | (none)                            |
| quick_save         | F5              | (none)                            |
| quick_load         | F7              | (none)                            |
| prev_slot          | F2              | (none)                            |
| next_slot          | F3              | (none)                            |
| rewind             | F4              | (none)                            |
| fullscreen         | F11, Alt+Return | (none)                            |
| screenshot         | F12             | (none)                            |
| pause              | P               | (none)                            |
| soft_reset         | Ctrl+R          | (none)                            |
| fast_forward_cycle | Shift+Tab       | (none)                            |
| metrics_hud        | F8              | (none)                            |
| fast_forward_hold  | (none)          | left_stick                        |
| pocket_guide       | F6              | back+north                        |

<!-- END GENERATED:controls -->

## Display and widescreen

Select **Display -> Look Preset** (`--preset` or `[display] look_preset`):

| Preset         | TOML value   | Rendering                                                                                                                                                              |
| -------------- | ------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Vanilla**    | `vanilla`    | Original 1x rendering, console pixel aspect ratio, nearest sampling, PS1 color, and scene effects off.                                                                 |
| **Enhanced**   | `enhanced`   | Automatic resolution, 2x MSAA, 2x MMPX textures, Pixel Art AA output, FXAA, 24-bit color, FMV chroma smoothing, and Smart texture policy.                              |
| **Smooth**     | `smooth`     | 4x rendering, 2x MMPX textures with Sharp Bilinear sampling, Lanczos output, SMAA, debanding, 24-bit color, and FMV chroma smoothing.                                  |
| **Steam Deck** | `steam_deck` | 2x rendering, 2x MMPX textures, Pixel Art AA output, FXAA, 24-bit color, FMV chroma smoothing, and Smart texture policy.                                               |
| **Modern HD**  | `modern_hd`  | 4x rendering, 2x MMPX textures with Pixel Art AA sampling and output, FXAA, debanding, 24-bit color, FMV chroma smoothing, Smart texture policy, and motion smoothing. |
| **Custom**     | `custom`     | Manual settings that do not match a preset.                                                                                                                            |

Key display controls:

- **Render Resolution (`--scale` / `internal_res`):** `1x` to `8x`, or `0` (**Auto**: 4x on 800p, 5x
  on 1080p, 6x on 1440p, 8x on 4K).
- **Widescreen (`--widescreen` / `widescreen`):** Renders extra horizontal world geometry (up to 368
  columns per side plus a 48-px overdraw guardband, covering 16:10, 16:9, 21:9, 32:10, and 32:9).
  **Auto** matches the drawable safe area; **Off** restores 4:3.
- **Screen Scaling (`aspect`):** `fit`, `fit_crt`, `integer`, `zoom_fill`, or `stretch`.
- **VSync & Frame Limit (`--vsync`, `--fps`):** `vsync = auto` engages Harmonic VSync Lock on
  60/90/120/150/180/240 Hz displays when Motion Smoothing is `smooth` or `fluid`. `frame_limit`
  (`vsync`, `adaptive`, `30`-`240`, `unlimited`) caps presentation without changing game speed.
- **Decoupled Render (`decoupled_render`):** Presents at the frame limit or display refresh
  independently of Motion Smoothing while keeping PS1 simulation at 1x console cadence.
- **Motion Smoothing & PGXP (`motion_interpolation`, `precise_geometry`):** Pre-projection 3D
  interpolation and subpixel geometry precision. See [rendering.md](rendering.md).
- **Renderer backend (`--renderer`):** `auto`, `vulkan`, or `software` (Android `auto` tries Vulkan
  -> Hardware OpenGL ES -> Software).

## Atmosphere and lighting

Open **Display -> Atmosphere & Lighting** on Vulkan (skipped under software rendering and
`--vanilla`). Presets include **Vanilla**, **Crisp HD**, **2D HD**, **2D HD+**, and experimental
presets, with collapsible sections for **Lighting & Shadows**, **Time & Weather** (Dawn/Noon/Dusk/
Night or 5/20-minute outdoor cycles, weather, mist, clouds), and **Color & Surfaces** (color grades,
scene detail, water effects, walking particles).

```sh
bof3-enhanced --set video.scene_preset=hd2d_plus --set video.day_night_cycle=slow
```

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

## TOML reference

These are the default settings and supported keys. Copy only the sections and values you want to
change.

<!-- BEGIN GENERATED:settings -->

```toml
[display]
look_preset = "vanilla"  # Curated visual preset (vanilla, enhanced, smooth, steam_deck, modern_hd, or custom)
vsync = "off"  # Vertical sync (auto, off, or on). Auto matches the display refresh; On forces driver vsync.
frame_limit = "vsync"  # Presentation frame cap (vsync, adaptive, 30-240, or unlimited). Does not change game speed; driver VSync or the display can still limit frames.
decoupled_render = false  # Render and present frames at the frame limit or display refresh rate independently of Motion Smoothing (keeps PS1 simulation speed unchanged)
battle_occlusion_reveal = "silhouette"  # Reveal battle combatants behind foreground pillars, trees, or walls (off, silhouette, or translucent).
opening_movie = "auto"  # Choose the opening movie tier when an optional 60fps pack is installed via Browse Mods; falls back to the disc movie otherwise

[display.window]
width = 0  # Saved window width in pixels
height = 0  # Saved window height in pixels
fullscreen = false  # Borderless fullscreen window

[display.resolution]
internal_res = 1  # Internal 3D render scale (1x-8x or 0/Auto: 4x on 800p, 5x on 1080p, 6x on 1440p, 8x on 4K)
aspect = "fit"  # Screen scaling: fit, fit_crt (CRT 4:3), integer, zoom_fill (Fill Zoom), or stretch
widescreen = "auto"  # Viewport width: renders extra horizontal world geometry (off, auto, 16_10, 16_9, 21_9, 32_9)

[display.rendering]
texture_filter = "nearest"  # Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, sharp_bilinear, or pixel_art_aa)
texture_scale = "off"  # Upscale sprites and textures with MMPX (off, 2x, 4x, 8x, or 16x)
aa = "off"  # Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)
texture_policy = "all"  # Which textures filtering and scaling apply to (smart, all, polys_only, or sprites_only)
precise_geometry = false  # Keep fractional vertex positions and perspective-correct textures above 1x.
motion_interpolation = "off"  # Smooth compatible field geometry between 30 Hz frames (off, standard, smooth, or fluid). Uses original poses at cuts and keeps game timing.

[display.filters]
output_filter = "nearest"  # Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, lanczos, cas, or fsr1)
post_aa = "off"  # Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the display effect
display_effect = "off"  # Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, ntsc_crt, ntsc_crt_heavy, selective_glow, or cool_shadows)

[display.color]
dither = "auto"  # PS1 15-bit dithering mode (auto, off, on, or deband)
color_24bit = false  # 24-bit color output instead of 15-bit PS1 RGB555
chroma_smooth = false  # Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail
hdr = "off"  # Negotiate scRGB or HDR10 PQ swapchain output with automatic SDR fallback.
hdr_peak_nits = 1000  # Target display peak luminance in nits (200 to 4000).
hdr_paper_white_nits = 200  # Reference white luminance for isolated GameUI and SDR surfaces (80 to 500).
tonemap = "none"  # Tone mapping curve applied before swapchain encoding (none, reinhard, aces, agx).

[display.hud]
metrics_hud = "off"  # Performance HUD layout (off, simple, or detailed)
hud_opacity = 45  # HUD background opacity percent
hud_corner = "top_left"  # Corner for the performance HUD
input_display = false  # On-screen controller input overlay
info_panel = false  # Enemy HP, steal and drop in battle; encounter steps and desert water on the field
ui_font = "game"  # Font used for Enhanced menus and localized text (game matches the disc skin with BOF3 pixel fallback, pixel uses the built-in BOF3 bitmap font everywhere, modern uses Inter or a custom TTF/OTF override, game_hq uses 2x smoothed BOF3 glyphs)

[display.accessibility]
flash_reduction = false  # Soften full-screen white flashes

[display.atmosphere]
scene_preset = "vanilla"  # Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, Modernized HD-2D & Battle as modern_hd2d, Experimental Remaster++ as experimental_remaster, or Custom). Vanilla switches every effect off.
day_night_cycle = "off"  # Outdoor lighting follows game time or stays at your chosen hour.
weather = "off"  # Choose an outdoor effect for woods, roads and fishing areas.
color_grade = "off"  # Change the world palette while preserving the original interface.
mist = false  # Add thin bands of moving mist outdoors.
scene_detail = false  # Bring out fine texture on terrain and architecture.
radiance_cascades = "off"  # Local lighting from field and battle effects on Vulkan (off, low, high)
soft_shadows = "off"  # Soft shadows from actors, walls and models on Vulkan (off, low, high)
light_intensity = 65  # Brightness of colored light and shafts
light_reach = 80  # Distance traveled by light from fires and spells
shadow_strength = 80  # Darkness of projected sprite shadows
ambient_occlusion = false  # Shade creases and ground near sprites using screen-space coverage
rim_lighting = false  # Catch light on exposed edges of nearby sprites
light_shafts = false  # Draw short rays through gaps around bright light sources
ambient_particles = false  # Add drifting dust, leaves and sparks in selected areas
environment_light = false  # Animate cloud shadows and dappled light outdoors
area_atmospheres = false  # Apply built-in per-area lighting, weather, and fog presets (mod overrides still apply)
water_effects = false  # Add ripples, reflections and caustics in fishing areas
footstep_particles = false  # Kick up leaves or dust while walking in selected areas
pbr_shading = "off"  # Cook-Torrance GGX PBR shading with warm gouache key, cool wash shadows, sepia-ink preservation, and multi-scale normals (off, subtle, balanced, strong)
shadow_maps = "off"  # 2.5D depth and point-light contact-hardening shadow maps (off, subtle, balanced, strong)
combat_particles = "off"  # Reactive particle bursts for all attacks, spells, Dragon shifts, buffs, level-ups, and field cues (off, subtle, balanced, strong)
status_aura_fx = "off"  # Subtle sustained auras, shimmers, and light beams around buffed, afflicted, Dragon, or Weretiger combatants (off, subtle, balanced, strong)
battle_modern_fx = "off"  # Active turn pools, target focus rings, spell contrast focus, shockwaves, and reactive glimmers in battle (off, subtle, balanced, strong)
experimental_pbr_mode = "off"  # Alternative experimental PBR path with BoF3 Chrysm mineral interference and Yoshikawa gouache cel-metals (off, anisotropic_cel, chrysm_iridescence, hybrid_plus)
experimental_shadow_mode = "off"  # Alternative experimental cerulean sky-wash shadow and emitter volumetric path (off, raymarch_umbra, emitter_volumetrics, hybrid_plus)
experimental_spell_aura_mode = "off"  # Alternative experimental spell prism and 8-fold Dragon crest halo path with archetype-aware beams (off, elemental_prism, halo_ribbons, hybrid_plus)
yoshikawa_style = "off"  # Apply Tatsuya Yoshikawa sepia-ink preservation, warm gouache midtone richness, cool cerulean watercolor shadow wash, and painted spell harmony where applicable (off, subtle, balanced, strong)

[audio.volume]
volume = 1.0  # Master output volume
music_volume = 1.0  # Music (BGM / XA) volume
sfx_volume = 1.0  # Sound effects volume
muted = false  # Silence all audio output

[audio.output]
latency = "balanced"  # Audio output latency target (clamped to a safe minimum for the device)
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
fast_run_speed = 150  # Field walking and running speed (10%-1000%, default 150%; exact harmonic cadence)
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

[cheats.rewards]
leveling_speed = 150  # Global EXP multiplier for all rewards (-10000% to +10000%, default 150%; <=0% = none, 100% is retail)
zenny_multiplier = 1  # Battle zenny reward multiplier (-1000 to +1000x; <=0 = none)
drop_rate_multiplier = 1  # Battle item drop rate multiplier (-1000 to +1000x; <=0 = none)
item_multiplier = 1  # Multiplier applied to received item quantities (-1000 to +1000x; <=0 = none)
bench_exp_percent = 0  # Share of battle EXP that benched party members earn (-10000% to +10000%)

[cheats.battle]
uncapped_damage = false  # Raise damage (9999 -> 32767), battle stat (999 -> 32767), and enemy level (999 -> 9999) limits via HOOK_CAP
escape_rate_mode = "retail"  # Escape success (retail, 2x, guaranteed, smart pity outside boss battles)
escape_rate_percent = 100  # Fine multiplier for flee odds (0% blocks escaping, 100% default, up to 1000%)
post_battle_recovery = "off"  # After a fight (all party members): cleanse, revive, revive + cleanse, or full restore
battle_regen_percent = 0  # End-of-round HP/AP regen or drain for party and enemies (-5000% to +5000%, 0% off; HP 2% + soft-capped DEF, AP 1.5% + soft-capped INT, non-lethal drain, party +10% edge, Peco extra +10%)
ap_cost_percent = 100  # Ability AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
dragon_ap_percent = 100  # Dragon transformation AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
rng = "original"  # Original (PS1), Modern (Fair), Lucky (Generous), or Modern (Unbiased)

[cheats.scaling]
scaling_curve = "off"  # Progression curve for combat and level scaling (5 curves: off, balanced, dynamic, challenge, overdrive)
dragon_trial = 0  # Diablo-style Dragon Tier (0 = off, 1-10 = Dragon Tier I through X)
dragon_trial_director = "off"  # AI Director mode adapting Dragon Tier around your baseline (off, gentle, standard, aggressive)
max_level = 99  # Maximum reachable party level (99 retail, up to 255 unlocked with extended growth and caps)
magic_int_scaling = 0  # Scale offensive magic and dragon damage for party and enemies with Intelligence (-5000% to +5000%, 0% off; party +10% edge)
healing_int_scaling = 0  # Scale HP healing (and Heal vs undead) for party and enemies with soft-capped Intelligence (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)
skill_pwr_scaling = 0  # Scale physical attacks, skills and breath for party and enemies with soft-capped Power+Agility/2 (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)
crit_agi_scaling = 0  # Adjust critical and reprisal chance with soft-capped Agility for party and enemies (-5000% to +5000%, 0% off; clamped 0-100%, party +10% edge)
turn_speed_scaling = 0  # Scale turn-order priority for party and enemies with soft-capped Agility (-5000% to +5000%, 0% off; s16 max 32767, party +10% edge)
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

[mods]
allow_native_mods = false  # Allow unsandboxed native code (.so/.dll) mod plugins to load
catalog_urls = []  # Extra HTTPS mod catalog URLs as a TOML array, in addition to the official catalog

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
