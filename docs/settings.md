# Settings and controls

Save states, rewind, suspend and crash backup are disabled in this build; the settings below that
mention them apply only to developer builds configured with `-DBOF3_SAVE_STATES=ON`.

[Open Settings](#open-settings) · [Controls](#controls) · [Display](#display-and-widescreen) ·
[Saves](#saves-and-the-overlay) · [Config files](#configuration-files) ·
[TOML keys](#toml-reference)

## Open settings

Select **Settings** on the title screen, or press **Escape** or **L3 + R3** during play. Use the
arrow keys or D-pad to move, **Enter** or the bottom face button to select, and **Escape** or the
right face button to go back. You can point and click in the overlay.

| To change…                                   | Open                                                                        |
| -------------------------------------------- | --------------------------------------------------------------------------- |
| Message speed or game behavior               | **Gameplay**                                                                |
| Save states, memory cards, or installed mods | **Play → Save States**, **Gameplay → Memory Cards**, or **Gameplay → Mods** |
| Picture, widescreen, or filters              | **Display**                                                                 |
| Volume, output device, or audio behavior     | **Sound**                                                                   |
| Gamepad layout or keyboard shortcuts         | **Controls → Controller** or **Keyboard**                                   |
| A setting when you know its name             | **Search Settings** in any tab                                              |

To hide the title-screen shortcut, set `title_settings_shortcut = false` under `[gameplay]`.

## Language

Choose **Gameplay → Language**. Auto follows the system language. Pick another language to switch
the overlay immediately. See [menu languages](localization.md) for coverage and overrides.

## Timing and game rules

**Gameplay → Startup & Title → Faster Title Load** shortens the wait between the opening logo and
intro. Turn it off for the original timing. The movie itself plays at its normal speed.

**Gameplay → Game Fixes → Random Rolls** defaults to **Original**. **PCG Mix** and **Xoshiro Mix**
change how the platform derives a roll from the current seed (the latter expands each seed with
SplitMix64 into a Xoshiro256++ state and takes its first output). They can change encounters, hits
and fishing. All modes advance the same seed once per draw, so switching preserves the draw
position. Rewinding or loading a state restores that state's mode. A memory card uses your current
selection. Choose Original for recorded routes made with the original rolls.

**Gameplay → Game Fixes** offers two independent switches. Both start off.

- **Desert Directions** corrects two turns in the US route notes. It leaves the disc untouched.
- **Keep Unequipped Gear** preserves gear when you cancel a queued item after changing equipment in
  battle. Enable it before changing gear. It cannot recover an item lost earlier.

## Controls

A keyboard or any SDL gamepad drives pad 0. Connect or reconnect gamepads during play. Change
bindings in the overlay or under `[input.keys]` and `[input.pad]`. Any omitted bindings use their
defaults.

The left stick maps to the game's eight directions (`left_deadzone` and `left_diagonal`). The right
stick turns the camera (`l1` and `r1`, using `right_deadzone`) and the triggers act as `l2` and `r2`
(`trigger_threshold`). These adapter settings leave game timing intact. The game uses a digital pad
(`PadInit(0)`) and has no native rumble output. Enhanced can pulse the last active gamepad when the
party loses HP during battle. Open **Controls → Controller Vibration** and set 0–100 percent with
the mouse or D-pad. The default is 0 (off). Changes apply immediately. Classic and Enhanced's
`--vanilla` mode do not expose this setting.

Join buttons with `+` to make a chord. The default **L3 + R3** chord opens the overlay and **Back +
Start** opens help. The overlay consumes those chords before they reach the game. **Guide** is
unbound by default so Steam and operating system overlays can use it.

Hold **L3** to fast-forward at the configured speed. Release it to return to the previous speed.
**Tab** keeps its own hold or toggle mode. Remap `fast_forward_hold` under **Controls →
Controller**. If you already assigned **L3** alone to another action, that binding takes priority on
upgrade.

Tap **G** or **R3** to open the radial menu. Point with either stick or the mouse. Left and right
step through the actions. Up and down jump to the top and bottom positions. Confirm or click to run
an action. Press Back, **G** or **R3** to close without activating the highlighted action.

- On **Fast-Forward**, use **Q/E**, the shoulder buttons or the mouse wheel to change speed. Confirm
  to toggle fast-forward. Back keeps the selected speed without toggling.
- On **Text Speed**, use the same controls for **1×**, **2×**, **4×** or **Instant**. Confirm
  without adjusting to toggle Instant on or off. You can also change **Gameplay → Message Speed**.
  At 1× the game uses its own text speed.
- Assign **Save to Card** (`card_save`) to any radial wedge to open the game's card picker. Stand
  still in a normal field with menu access. The game asks for the destination and confirms writes.
  Battles, cutscenes, the world map and transitions can block this command.
- On **Save State** and **Load State**, the same controls change the quick slot. All other actions
  leave the slot alone.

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

Use **Display → Widescreen → Automatic** to match the window. Fixed ratios such as **16:10** leave
borders on wider monitors. The **Fullscreen** switch controls the window itself.

For sharp sprites, try **Enhanced** with **Sharp Bilinear**. For a hard pixel grid, choose
**Nearest**. **MSAA 2x** smooths geometry. Leave **Post AA** off to keep text crisp. Use **SMAA** if
you prefer softer edges across the game image. Developer mode exposes the other filters. An existing
profile that selects one of them keeps that setting and shows its full list.

Select **Display → Look Preset** or set `look_preset` under `[video]`.

| Preset          | TOML value     | Rendering                                                                                                                                                                                               |
| --------------- | -------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Vanilla**     | `faithful`     | Original 1x rendering, console pixel aspect ratio, nearest sampling, and PS1 color.                                                                                                                     |
| **Vanilla+**    | `vanilla_plus` | 2x rendering, nearest texture sampling, Sharp Bilinear output, and PS1 color. Preserves your aspect ratio.                                                                                              |
| **Enhanced**    | `recommended`  | Automatic 1x–4x resolution, 2x MSAA where supported, nearest texture sampling, Sharp Bilinear output, 24-bit color, and FMV chroma smoothing. Preserves your aspect ratio.                              |
| **Steam Deck**  | `steam_deck`   | Fixed 2x rendering and 16:10 widescreen for the 1280×800 screen where supported, with nearest texture sampling and Sharp Bilinear output.                                                               |
| **Performance** | `performance`  | Low-end 1x rendering with nearest output, no filters, no AA, no widescreen, no motion smoothing, and rewind off. Selected automatically on first run on 2-core, 4 GB RAM, or software-rendered systems. |
| **HD Light**    | `hd_light`     | 2x rendering, 2x MMPX for polygons only, and Sharp Bilinear output. Leaves sprite pixels intact.                                                                                                        |
| **Modern HD**   | `modern_hd`    | 2x rendering, 2x OmniScale textures, 3D Pixel Art AA, Sharp Bilinear output, FXAA, and debanding.                                                                                                       |
| **Glow HD**     | `glow_hd`      | 4x rendering, 2x xBRZ textures, Sharp Bilinear texture sampling, Pixel Art AA output, 2x MSAA, debanding, and selective glow.                                                                           |
| **Crisp**       | `crisp`        | 4x rendering with Pixel Art AA and no texture upscaling.                                                                                                                                                |
| **Smooth**      | `smooth`       | 4x rendering with ScaleFX, Lanczos output, and SMAA.                                                                                                                                                    |
| **CRT**         | `crt`          | 2x rendering with a heavy CRT effect.                                                                                                                                                                   |

Try **Modern HD** for a modern widescreen display. If the frame rate drops, choose **HD Light**. All
three HD presets select automatic widescreen and VSync, 24-bit color and movie chroma smoothing.
Modern HD and Glow HD enable experimental motion smoothing. HD Light turns it off. Presets only
change video settings. Manage optional packs separately in **Gameplay → Mods**.

**Vanilla**, **Vanilla+**, and **Enhanced** preserve your widescreen setting. **Custom** indicates
manual settings. For one run, use `--set video.look_preset=modern_hd`.

- **Internal Resolution** selects a fixed scale from 1x through 8x. Use `video.internal_res = 0` for
  automatic resolution based on the drawable width and height.
- **Widescreen → Automatic** (`video.widescreen = "auto"`) matches the drawable aspect. Fixed and
  automatic modes use the window safe area when available. The horizontal extension is limited to
  120 columns per side. Fixed modes retain their extent across displays. **Off** uses the original
  bounds. Resizing, switching monitors, or toggling fullscreen takes effect after the current frame.
- **Display → Screen Filters → Experimental Motion Smoothing** smooths compatible field geometry,
  uses original poses at cuts, and preserves game timing. Set `video.motion_interpolation = true` in
  TOML or use `--set video.motion_interpolation=true` for one run.

Original and Classic builds retain retail game rendering. Console and mobile support depends on the
available platform backend. Use `--vanilla` for the separate console-fidelity launch mode.

## Experimental lighting and atmosphere

Open **Display → Experimental → Scene Preset** on Vulkan. Try **Remastered** at a campfire or in
battle, then switch to **Original** on the same scene. Original disables the experimental effects
and keeps the three slider positions. All effects start off. Software rendering and `--vanilla` skip
them.

**Subtle** adds low lighting and shadows with sparse particles. **Remastered** adds stronger local
light, contact shadows, edge lighting, surface detail and environmental effects while keeping the
original palette and time of day. **Vivid** increases contrast, color and light reach. **Golden
Hour**, **Moonlit**, **Rainy Evening** and **Winter** combine fixed outdoor lighting with weather
and color choices. Changing a control shows **Custom** when the result differs from the presets.
Your profile saves the individual controls independently of the existing display look preset.

Expand a group to fine-tune the scene.

- **Lighting** spreads color from local light sources such as the campfire, lamps, crystals and
  battle effects. High samples more directions. Adjust Light Intensity and Light Reach, or turn on
  Light Shafts and Rim Lighting to catch bright edges on sprites.
- **Shadows** projects soft shadows from anchored sprites, walls and models. Nearby lights and the
  outdoor clock can change the direction. Adjust Shadow Strength and use Ambient Occlusion for
  contact shading.
- **Time & Weather** offers Dawn, Noon, Dusk, Night and continuous cycles of about 5 or 20 minutes
  at normal speed. The clock follows game frames. It leaves story time and saves alone. Choose
  fireflies, rain, snow or drifting leaves. Add mist, moving clouds, dappled sun or ambient
  particles. Outdoor effects apply to recognized exteriors, world maps and outdoor battles.
  Interiors and scripted camp lighting keep their own time of day.
- **Color & Surfaces** offers Amber, Cool, Rich Color and Pastel grades, gentle sharpening of
  scenery, walking particles and water effects. Fishing areas can show ripples, highlights and short
  sprite reflections on blue-green surfaces.

For a moving sky with the Remastered settings, apply the preset first and then the clock override.

```sh
bof3-enhanced --set video.scene_preset=remastered --set video.day_night_cycle=slow
```

Lighting uses visible pixels, draw order and the game's actor and surface tags. A painted light
needs an identifiable source. Thin walls, screen edges, translucent effects and surfaces without
tags can produce incomplete shadows. Water detection can pick up other blue-green surfaces. Map
labels and UI draws mask the effects, which can leave a narrow unshaded margin around text.

Save states captured with effects active include the current light masks and pending actor tags.
Older snapshots and different viewport widths rebuild them as the game redraws each page. Memory
card saves and the original game clock are unchanged.

## Selective Glow palette

Enhanced can restrict Selective Glow to colors you choose. This example selects lavender and gold.
Set `display_effect` in the existing `[video]` section and add the `[glow]` section once.

```toml
[video]
display_effect = "selective_glow"

[glow]
colors = [0xC073FF, 0xFFE593]
```

Choose one to four RGB colors in `0xRRGGBB` form. Similar colors get a softer glow. The effect
selects displayed pixels by color across objects, textures, and movies. Removing `colors`, leaving
it empty or supplying invalid colors restores the usual brightness-based glow. Set `display_effect`
to `"off"` to disable the effect.

## Saves and the overlay

| File                                               | Location                                                                                |
| -------------------------------------------------- | --------------------------------------------------------------------------------------- |
| Memory cards (`card1.mcr`, `card2.mcr`)            | The saves folder. These are raw PlayStation card images.                                |
| Manual states (`slot_1.b3s` through `slot_10.b3s`) | `states/` under the saves folder.                                                       |
| Screenshots (PNG, **F12**)                         | `screenshots/` under the saves folder, or under the executable folder in portable mode. |

The saves folder is `saves/` under the settings folder unless set through `BOF3_SAVE_DIR`. Use
memory cards to carry progress between builds. A save state depends on the executable that created
it. New snapshots include gameplay rules. Match the CD loading mode, message speed, game fixes,
cheats, script mods and seed before loading. Video, audio output, theme and controller preferences
can differ. The saved RNG mode and stream return on load. Keep the sibling `.mods` file for the
manual slot's full mod selection. Older untagged files still use the existing compatibility checks.

## Configuration files

`bof3.toml` lives in your user settings folder. To keep it next to `bof3-enhanced`, put
`portable.txt` or `bof3.toml` next to the executable. Use `--config PATH` to select another file.
Each key is optional. Command-line overrides win for the run, and the port saves changes made in the
overlay, the window size, and a disc you pick. Run `bof3-enhanced --doctor` to see the config path
and saves folder that the port chose.

`--vanilla` starts with console-fidelity settings and disables config-file loading. It disables
cheats, fast-forward, rewind, intro fade, and suspend states. Memory cards stay in memory unless
`BOF3_SAVE_DIR` names a folder. Switches given after `--vanilla` still apply.

## Command line

Run `bof3-enhanced --help-all` for the full flag list, including disc paths, config overrides,
video, logging, and headless options.

For example, export slot 1 as TOML, then import it into slot 1 of another card. The export can also
use `--format json`.

```sh
bof3-enhanced --save-export card1.mcr slot1.toml --slot 1 --format toml
bof3-enhanced --save-import other-card.mcr slot1.toml --slot 1
```

## First run

If the port cannot find a disc, drop a USA `.cue`, raw `.bin` track, or extracted disc folder onto
the disc prompt. Press **Enter** to browse for an image or **F** to select a folder. If the prompt
reports another region, choose a USA image or folder with serial `SLUS-00422`. The port saves the
accepted path under `[disc] path`. **Escape** or closing the window quits. Headless runs report disc
problems in the log.

## The log

The port logs to the terminal and tries to write `bof3.log` beside the executable first. If that
folder is unavailable, it tries the user settings folder. The previous run is kept as
`bof3.previous.log`. Use `--log-file PATH` to choose another location.

```text
12:04:07.312  WARN  audio   device lost, reopening "Speakers"
```

**Info** shows startup milestones. Set **Debug** for more detail. `NO_COLOR` turns off terminal
colors. Repeated events use a `last message repeated N times` line. SDL and PsyZ share the log. Runs
without a window (`--headless`, `--seed`, `--input`, `--dump-vram`) write a log file only when you
supply `--log-file`.

## TOML reference

These are the default settings and supported keys. Copy only the sections and values you want to
change.

<!-- BEGIN GENERATED:settings -->

```toml
[disc]
path = ""  # The same, as a switch

[window]
width = 0  # Saved window width in pixels
height = 0  # Saved window height in pixels

[log]
level = "info"  # Log error, warn, info or debug and above (default: info; [log] level in the file)
channels = ""  # Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)

[video]
look_preset = "faithful"  # Curated visual preset (faithful, vanilla_plus, recommended, performance, steam_deck, hd_light, modern_hd, glow_hd, crisp, smooth, crt, or custom)
internal_res = 0  # Draw at N times the PS1 resolution (default: 0 Auto matches the window)
aspect = "display"  # Picture shape. Original matches the console on a TV, Native uses square pixels, Integer keeps sharp whole-pixel scaling, Stretch fills the window and 16:9 Crop trims the top and bottom.
widescreen = "auto"  # Render more geometry or automatically match the current display
fullscreen = false  # Borderless fullscreen window
metrics_hud_mode = 0  # Performance HUD layout (0=Off, 1=Simple, 2=Detailed)
filter = "nearest"  # Output presentation filter (nearest or bilinear)
present_shader = "nearest"  # Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, lanczos, cas, or fsr1)
tex_3d_filter = "nearest"  # Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, sharp_bilinear, or pixel_art_aa)
texture_scale = "off"  # Upscale sprites and textures using the selected scaler (off, 2x, 4x, 8x, or 16x)
texture_scale_algo = "xbrz"  # Pixel-art texture scaling algorithm (xbrz, mmpx, scalefx, hqx, omniscale, or adaptive)
aa_mode = "off"  # Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)
post_aa = "off"  # Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the display effect
scene_preset = "vanilla"  # Curated lighting and atmosphere preset (Vanilla, Crisp HD, HD-2D Warm, Cinematic GI, Christmas, Night). Vanilla switches every effect off.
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
water_effects = false  # Add ripples, reflections and caustics in fishing areas
footstep_particles = false  # Kick up leaves or dust while walking in selected areas
display_effect = "off"  # Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, ntsc_crt, ntsc_crt_heavy, selective_glow, or cool_shadows)
texture_policy = "smart"  # Which textures filtering and scaling apply to (smart, all, polys_only, or sprites_only)
dither = "auto"  # PS1 15-bit dithering mode (auto, off, on, or deband)
color_24bit = false  # 24-bit color output instead of 15-bit PS1 RGB555
chroma_smooth = false  # Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail
precise_geometry = true  # Keep fractional vertex positions and perspective-correct textures above 1x.
motion_interpolation = "off"  # Smooth compatible field geometry between 30 Hz frames (off, standard, smooth, or fluid). Uses original poses at cuts and keeps game timing.
flash_reduction = false  # Soften full-screen white flashes
vsync = "off"  # Vertical sync mode (adaptive, off, or on)
hud_opacity = 45  # HUD background opacity percent
hud_corner = "top_left"  # Corner for the performance HUD
show_fps = false  # Legacy flag selecting the simple HUD when metrics_hud_mode is 0
debug_vram = false  # Show the full 1024x512 PS1 VRAM

[gameplay]
input_display = false  # On-screen controller input overlay
info_panel = false  # Enemy HP, steal and drop in battle; encounter steps and desert water on the field
master_alert = false  # Show a notice when a party member can learn a skill from their master
loading_turbo = true  # Speed up area and battle loading screens automatically
asset_cache = true  # Cache decompressed EMI/VFS entries in a bounded LRU with background prefetch
async_texture_decode = true  # Decode mod replacement textures off-thread into a bounded LRU cache
developer_mode = false  # Reveal the Developer tab and enable the debug console
glyph_style = "auto"  # Button icons in prompts. Auto matches the connected controller.
vibration_strength = 0  # Vibrate when the party loses HP in battle (0 disables)
turbo_confirm = false  # Rapid-fire confirm button while held

[audio]
volume = 1.0  # Master output volume
music_volume = 1.0  # Music (BGM / XA) volume
sfx_volume = 1.0  # Sound effects volume
muted = false  # Silence all audio output
latency = "balanced"  # Audio output latency target (clamped to a safe minimum for the device)
low_pass = false  # Gentle analog-style low-pass filter on audio output
character = "off"  # Warm softens treble, Clear brings out detail (off, warm, or clear)
device = ""  # Audio playback device name (empty uses system default)
mute_output = false  # Mute system audio output while still running the SPU mixer and --audio-out ([audio] mute_output)
mute_on_focus_loss = false  # Mute audio when the window loses focus
pause_on_focus_loss = false  # Pause simulation when the window loses focus

[qol]
fast_forward_speed = 4  # Fast-forward speed multiplier (2, 3, 4, 8, 16, 32, or 0 for uncapped)
fast_run = false  # Double running speed on the field and world map
fast_forward_mode = "hold"  # Fast-forward activation mode (hold or toggle)
fast_forward_audio = "time_stretch"  # Audio while fast-forwarding: time stretch keeps pitch, pitch shift follows speed, mute fades to silence
desert_compass = false  # Show live compass heading, Oasis direction, and route hint in the Desert of Death
fairy_speed = 1  # Fairy Village progression ticks per battle (1x is retail, up to 5x)
always_run = false  # Keep the game's auto-run option switched on
always_sort = false  # Keep inventory and ability lists sorted in the last chosen order
fast_cd_load = false  # Accelerate non-streaming CD loads within the game's sector buffer limit ([qol] fast_cd_load)
message_speed = "1"  # Dialogue reveal speed (1x uses the in-game setting, 2x, 4x, or instant)
intro_fade = false  # Smoothly fade in the first frame on launch
battle_fast_forward = false  # Speed up simulation automatically while in battle
skip_logo = false  # Skip the startup publisher logo movie
quick_title = true  # Shorten the loading pause after the logo without skipping the movie
title_settings_shortcut = true  # Offer a shortcut to Enhanced settings on the title screen

[cheats]
no_random_encounters = false  # Disable random battles on the field and world map
exp_multiplier = 1  # Battle experience point multiplier
zenny_multiplier = 1  # Battle zenny reward multiplier
drop_rate_multiplier = 1  # Battle item drop rate multiplier
item_multiplier = 1  # Multiplier applied to received item quantities
fish_multiplier = 1  # Multiplier applied to caught fish quantities (1x-10x)
keep_fishing_lure = false  # Keep your equipped lure if the fishing line snaps
master_learn_all = false  # A master teaches every skill a member qualifies for in one talk, one message each
free_skill_notes = false  # Allow transferring skills in camp without spending Skill Ink
encounter_rate = 100  # Random battle frequency multiplier (0x off, 0.5x, 1x retail, 2x)
uncapped_damage = false  # Raise the 9999 battle damage limit to 32767 (via HOOK_CAP)
magic_int_boost = false  # Scale player offensive magic damage more strongly with high Intelligence
bench_exp_percent = 0  # Share of battle EXP that benched party members earn
level_lock = 0  # Per-character EXP lock bitmask (0 = none, 255 = all characters)
learn_rate_mode = "retail"  # Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed)
steal_rate_mode = "retail"  # Steal success (retail, pity per miss, 2x, 3x, guaranteed)
escape_rate_mode = "retail"  # Escape success (retail, 2x, guaranteed outside boss battles)
master_penalty_mode = "retail"  # Negative master level-up modifiers (retail, half, none)
master_level_mode = "retail"  # Levels needed per master lesson (retail, half, one)
post_battle_recovery = "off"  # After a win: cleanse survivors, also revive at 1 HP, or restore full HP and AP
field_step_regen = "off"  # Recover HP while walking on the field (light, medium, strong)
ap_cost_percent = 100  # Ability AP cost in percent of retail
dragon_ap_percent = 100  # Dragon transformation AP cost in percent of retail
shop_buy_percent = 100  # Shop buying price multiplier (25%-300%, default 100%; cheaper or pricier)
shop_sell_percent = 100  # Shop selling price multiplier (25%-300%, default 100%; lower or higher)
fishing_tension_mode = "retail"  # Line tension before it snaps (retail, forgiving, relaxed, no snap)
desert_water_mode = "retail"  # Water drain in the desert (retail, half, none)
rng_mode = "original"  # Choose original PS1 rolls or SplitMix64-seeded xoshiro256++ (disabled in Vanilla and Hardcore)

[fixes]
fix_desert_notes = false  # Correct two wrong turns in the written desert route
fix_item_rollback = false  # Preserve gear when cancelling a queued battle item after changing equipment

[mods]
allow_native_mods = false  # Allow unsandboxed native code (.so/.dll) mod plugins to load
catalog_urls = []  # Extra HTTPS mod catalog URLs as a TOML array, in addition to the official catalog

[saves]
card1 = "card1.mcr"  # Memory card image file name for Slot 1
card2 = "card2.mcr"  # Memory card image file name for Slot 2

[radial]
slot_1 = "save"  # Command assigned to radial menu wedge 1 (North)
slot_2 = "load"  # Command assigned to radial menu wedge 2 (North-East)
slot_3 = "rewind"  # Command assigned to radial menu wedge 3 (South-East)
slot_4 = "fast_forward"  # Command assigned to radial menu wedge 4 (South)
slot_5 = "fast_story"  # Command assigned to radial menu wedge 5 (South-West)
slot_6 = "menu"  # Command assigned to radial menu wedge 6 (North-West)

[updates]
check_automatically = true  # Check GitHub for a newer Enhanced release after startup without blocking play
skip_version = ""  # Release version skipped by automatic update prompts
```

<!-- END GENERATED:settings -->
