# Quality-of-life design

This catalog records the port's design decisions and their effect on faithful play. For controls and
options you can use now, see [Settings and controls](settings.md) and the [player guide](play.md).
The verdicts below describe the design plan.

[Picture](#picture) · [Sound](#sound) · [Controls](#controls) · [Time savers](#time-savers) ·
[Saves and data](#saves-and-data) · [Comfort and access](#comfort-and-access)

| Verdict | Meaning                                         |
| ------- | ----------------------------------------------- |
| IN      | Planned for the port.                           |
| OPT     | Optional and off by default.                    |
| ASK     | Changes gameplay and needs an owner decision.   |
| LATER   | Deferred until after the initial faithful port. |
| NO      | Outside the scope of a faithful port.           |

Options stay off or neutral unless marked **DEFAULT**. Additions live in adapters unless marked
**PATCH**, which requires a game-logic change. The 1x faithful comparison runs with optional
additions off.

## Picture

The game's C packets carry 16-bit integer screen coordinates. Perspective correction and sub-pixel
vertices need a separate path from libgte to the GPU adapter to retain fractions. PsyZ's **OFF**
dither setting renders without the 15-bit dither for 24-bit color output.

| Item                                                                   | Seen in                   | Verdict                      | How / risk                                                                                              |
| ---------------------------------------------------------------------- | ------------------------- | ---------------------------- | ------------------------------------------------------------------------------------------------------- |
| Integer / aspect-correct scaling, borderless fullscreen, hi-DPI, vsync | every port                | IN, DEFAULT                  | SDL3/PsyZ settings                                                                                      |
| Internal resolution 2x–8x                                              | DuckStation, PC remasters | OPT                          | PsyZ multiplier; VRAM-reading effects must stay correct or fall back to 1x                              |
| Dithering on/off, 24-bit colour output                                 | emulators                 | OPT                          | PsyZ option; dither on = faithful                                                                       |
| Texture filtering (bilinear / xBR-style)                               | emulators, some remasters | OPT                          | sprites are pixel art — default nearest; filter can blur text                                           |
| Perspective-correct texturing, sub-pixel vertices (no wobble)          | PGXP, remasters           | OPT                          | needs precise vertices through libgte → PsyZ; verify per scene                                          |
| Widescreen 16:9 in 3D scenes                                           | remasters                 | OPT (goal)                   | projection + culling extents; 2D/menus stay 4:3; per-scene fallback; PATCH where the game culls for 4:3 |
| Ultrawide / arbitrary aspect                                           | modern ports              | LATER                        | after 16:9 is proven                                                                                    |
| CRT / scanline / LCD shaders                                           | collections               | OPT, low priority            | post-process on the final image only                                                                    |
| Smooth 60 fps (interpolated)                                           | some remasters            | LATER                        | game logic is 30/60-locked; interpolation needs object tracking — not faithful-cheap                    |
| Borders / wallpapers for 4:3                                           | collections               | OPT                          | image file beside the config                                                                            |
| Screenshot key, photo-clean capture (native + scaled)                  | every port                | IN                           | adapter                                                                                                 |
| Skip / shorten logo and intro movies                                   | every port                | IN (skip key), DEFAULT plays | Start skips the logo movie; an option to skip it always is open                                         |

## Sound

| Item                                                | Verdict | How / risk                                 |
| --------------------------------------------------- | ------- | ------------------------------------------ |
| Master / music / effects volume, mute on focus loss | IN      | mixer at the adapter (SPU output groups)   |
| Output device choice, latency setting               | IN      | SDL3                                       |
| Reverb / interpolation quality options              | OPT     | only what PsyZ exposes; default = faithful |
| Replacement / remastered music packs                | LATER   | optional asset override                    |

## Controls

| Item                                                                                                | Verdict                | How / risk                                                                                                         |
| --------------------------------------------------------------------------------------------------- | ---------------------- | ------------------------------------------------------------------------------------------------------------------ |
| Any gamepad, hot-plug, auto-map, keyboard                                                           | IN, DEFAULT            | SDL3 gamepad API                                                                                                   |
| Rebinding (config + in-window overlay), multiple pads, per-pad profiles                             | IN                     | settings seam                                                                                                      |
| Button prompts shown for the connected pad (Xbox/PlayStation/Switch glyphs)                         | OPT                    | the game draws PS glyphs from its own font — replacing them is an asset change: PATCH/asset swap, default original |
| Analog stick → movement with dead-zone options; right stick → camera rotation (the game uses L1/R1) | OPT                    | input mapping only, no logic change                                                                                |
| Vibration                                                                                           | IN if the game uses it | SDL3 rumble from libpad calls                                                                                      |
| Turbo / hold-to-repeat for confirm                                                                  | OPT                    | input adapter                                                                                                      |
| Mouse support in the original game menus                                                            | NO                     | changes the game's UI model                                                                                        |

## Time savers

The port delivers CD sectors from its VSync hook at the drive's rate. Faster delivery changes that
rate for eligible reads. XA and movie timing stay at 1x.

| Item                                                                | Seen in                               | Verdict     | How / risk                                                                                                                                                                      |
| ------------------------------------------------------------------- | ------------------------------------- | ----------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Fast-forward 2x/3x/4x (hold or toggle), separate battle-only option | FF7/8/9, Chrono Cross, SaGa remasters | OPT         | run more game frames per shown frame; capped audio is selectable time-stretched (default), anti-aliased pitch-shifted, or muted; uncapped fades to silence; never patches logic |
| Instant loading                                                     | all                                   | IN, DEFAULT | CD timing shortened where the game does not depend on it (measure: some scenes sync to CD/XA)                                                                                   |
| Faster text / instant text                                          | remasters                             | OPT         | fast-forward bound to dialogue, or the game's own message-speed option at maximum; anything beyond is ASK                                                                       |
| Skip seen cutscenes                                                 | modern ports                          | ASK         | needs scene knowledge; safe form = fast-forward only                                                                                                                            |
| Auto-save on area change + suspend/resume on quit                   | remasters                             | OPT         | a save STATE of the port (RAM snapshot), not a game save — cannot corrupt cards                                                                                                 |
| Save states (several slots), rewind (short buffer)                  | collections, emulators                | OPT         | snapshot of mapped RAM + adapter state; labelled "not a game save"                                                                                                              |
| Encounter rate off / battle assist / max money                      | FF remaster "boosters"                | ASK         | changes how the game plays; if yes: memory options clearly marked as cheats, never on by default, noted in the save export                                                      |
| Run by default / always-run toggle                                  | remasters                             | OPT         | input adapter holds the run button                                                                                                                                              |
| Fishing / minigame assists                                          | —                                     | NO          | gameplay change; out of scope for a faithful port                                                                                                                               |

## Saves and data

| Item                                                                 | Verdict     | How / risk                                                     |
| -------------------------------------------------------------------- | ----------- | -------------------------------------------------------------- |
| Memory-card images byte-compatible with emulators; import/export     | IN, DEFAULT | Saves seam, .mcr                                               |
| Friendly text export/import (TOML or JSON), checksums fixed, backups | IN          | generated from the decomp's save record                        |
| More than 2 cards / unlimited slots, per-profile cards               | OPT         | Saves seam backend                                             |
| Cloud-folder friendly layout (one folder, atomic writes)             | IN          | atomic rename on write                                         |
| In-game save anywhere                                                | ASK         | game change; the save-state feature covers the need faithfully |

## Comfort and access

| Item                                                                           | Verdict           | How / risk                                         |
| ------------------------------------------------------------------------------ | ----------------- | -------------------------------------------------- |
| Pause on focus loss, pause key, soft reset, quit confirm                       | IN, DEFAULT       | app                                                |
| In-window settings overlay (pad or keyboard driven)                            | IN                | drawn above the game image; game never sees it     |
| Per-user or portable data, zero-setup first run, `--doctor`                    | IN, DEFAULT       | app                                                |
| Clear error messages, crash file                                               | IN, DEFAULT       | log seam                                           |
| Language / region: other disc regions (PAL, JP)                                | LATER             | needs those builds matched in the decomp first     |
| Colour-blind / flashing-effect reduction filters                               | OPT, low priority | post-process; cannot alter game effects faithfully |
| Speedrun-friendly: frame counter, input display, deterministic RNG seed option | OPT, low priority | overlay only                                       |
| Achievements                                                                   | LATER             | optional future extension                          |
| Bestiary / item tracker / missable warnings, new UI                            | LATER             | optional future extension                          |
| HD textures, new fonts, re-translation, rebalance                              | LATER             | optional future extension                          |
