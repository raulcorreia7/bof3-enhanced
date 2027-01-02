# Developer mode

Developer mode unlocks live inspection, hot reload, profiling overlays, and the interactive command
console during Enhanced desktop sessions. Enable it with `--dev-mode` on the command line or by
setting `developer_mode = true` under `[gameplay]` in `bof3.toml` (see [settings.md](settings.md)
for the full settings reference).

For the in-world 3x3 Dev Room workbench and its station extension API, see
[dev-room.md](dev-room.md). For headless capture and `report.json` profiling, see
[Observing runs](testing.md#observing-runs-and-tracing).

## Hotkeys

All developer hotkeys require `developer_mode = true`.

| Key                       | Action                                                                 |
| ------------------------- | ---------------------------------------------------------------------- |
| `` ` `` or `Ctrl+Shift+C` | Toggle the interactive Developer Console                               |
| `F10`                     | Toggle the Dev Room workbench overlay (see [dev-room.md](dev-room.md)) |
| `Ctrl+F10`                | Toggle the top-right Profiler HUD                                      |
| `Ctrl+F11`                | Toggle the Developer Inspector panel                                   |
| `Q` / `E`                 | Switch Inspector tabs (`Frame`, `Profiler`, `Entities`, `Reloads`)     |
| `LB` / `RB`               | Switch Inspector tabs on a gamepad                                     |
| `Up` / `Down`             | Scroll the Inspector `Entities` list                                   |
| `Tab`                     | Autocomplete command names and setting IDs inside the console          |

When the Inspector panel is hidden, `Q`, `E`, `LB`, `RB`, `Up`, and `Down` pass straight through to
normal gameplay.

## Live hot reload

Developer mode supports seven reload categories, triggered manually from the console (`reload`) or
watched automatically (`watch`):

| Category   | What reloads                                                            |
| ---------- | ----------------------------------------------------------------------- |
| `mods`     | Script and manifest packs under `--mods-dir`                            |
| `locales`  | Localization catalogs and language tables                               |
| `shaders`  | Runtime shader overrides compiled from source or bytecode               |
| `textures` | Companion texture replacement packs and caches                          |
| `game`     | Reloadable desktop game module (`game.so`, `game.dylib`, or `game.dll`) |
| `ui`       | Overlay module and loose RML and RCSS overrides                         |
| `upscaler` | Upscaler module                                                         |

Linux dev builds watch by default. Use `--hot-reload` to opt in on other builds. Ctrl+F6 reloads all
targets and Ctrl+F7 reloads the game module. The Inspector `Reloads` tab records results. See
[live reload](settings.md#developer-shortcuts-and-live-reload) for build and watch commands.

### Limits

- Static builds and Android APKs do not reload `game` modules at runtime.
- `--vanilla` disables mod, script, texture, and localization hot reload.
- Hardcore mode locks assist-gated commands, `lua`/`luau` evaluation, and mod script reloads.
- A failed edit leaves the previously loaded module, script, or shader active.

### Shader overrides

Place modified shader sources inside the active shader override directory to iterate without
rebuilding the executable. When `slangc` is installed on `PATH`, the reload pipeline compiles Slang
(`.slang`) sources on demand; otherwise it accepts precompiled SPIR-V artifacts. Check the `Reloads`
tab or console output for compiler diagnostics when a shader edit fails to validate.

## Interactive console

Open the console with `` ` ``. Output lines are color-coded by severity (`Info`, `Success`, `Warn`,
`Error`). Press `Tab` to complete the current command or setting ID; ambiguous prefixes print a
candidate list and display an inline completion hint above the input bar. Use `Up` and `Down` for
command history and `Page Up` / `Page Down` (or the mouse wheel) to scroll output.

| Command                          | Description                                                                        |
| -------------------------------- | ---------------------------------------------------------------------------------- |
| `help`                           | List built-in, mod-registered, and action commands                                 |
| `clear`                          | Clear console output lines                                                         |
| `close`                          | Close the console overlay                                                          |
| `status`                         | Print skin, save slot, and HUD mode status                                         |
| `hud [0..2]`                     | Cycle or set `metrics_hud_mode`                                                    |
| `vram`                           | Toggle `debug_vram` overlay                                                        |
| `log <level>`                    | Set runtime log verbosity (`error`, `warn`, `info`, `debug`)                       |
| `get <id>`                       | Read a setting value by canonical ID                                               |
| `set <id> <value>`               | Update and save a setting value (blocked for locked assists)                       |
| `find <query>`                   | Search settings by ID or text                                                      |
| `devroom [menu\|exit\|hall <n>]` | Enter, exit, or open the Dev Room workbench                                        |
| `mods [reload]`                  | List loaded script mods or reload them                                             |
| `reload [category]`              | Trigger a live reload for `mods`, `locales`, `shaders`, `textures`, `game`, or all |
| `watch [args]`                   | Query or configure automatic hot-reload watching                                   |
| `profiler [on\|off]`             | Toggle or set the Profiler HUD visibility                                          |
| `inspector [on\|off\|tab]`       | Toggle the Inspector panel or jump to a tab                                        |
| `metrics [reset]`                | Print summary metrics or reset accumulated profiler samples                        |
| `lua <code>` / `luau <code>`     | Evaluate Luau in the developer REPL (requires non-vanilla, non-hardcore)           |

Mod packs can register additional console commands that appear in `help` and participate in `Tab`
completion. Overlay action names (such as `no_encounters`, `fast_run`, or `soft_reset`) can also be
invoked directly unless locked by vanilla or hardcore mode.

## Profiler HUD

Press `Ctrl+F10` (or run `profiler`) to toggle the compact dark-translucent panel anchored at the
top right of the safe area. It displays:

- Current FPS and average frame time in milliseconds
- Rolling frame-time sparkline bar graph scaled from recent samples
- GPU batch count, triangle count, and hazard flush count
- Top subsystem rows with `p50`, `p95`, `p99`, and `max` timings in milliseconds
- Hot-reload status indicator dot and short summary badge

## Inspector panel

Press `Ctrl+F11` (or run `inspector`) to toggle the Developer Inspector panel docked along the
bottom edge of the safe area. It keeps four tabs sized to fit cleanly at both `1280x720` and
`640x480` logical layouts:

- **Frame**: key-value breakdown of current frame state, pacing, and render stats
- **Profiler**: subsystem timing rows (`p50`, `p95`, `p99`, `max` ms) and reset status
- **Entities**: scrollable list of active entities and state summaries (`Up` / `Down`)
- **Reloads**: per-target reload status and recent reload events with ok/error color badges
