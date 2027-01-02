# BOF3 mod API (unified base version 1)

All Enhanced modding, manifest, profile, settings, localization, and catalog schemas share a single
base version: `1`. The runtime lives in one unversioned module (`src/engine/modding/script/` and
`src/sdk/mod/mod_api.h`, namespace `modding`). A script pack needs a `mod.toml` at its root
(`schema = 1`, or `api_version = 1` for existing packs) and at least one script entry point:
`scripts/data.luau`, `scripts/data-updates.luau`, `scripts/data-final-fixes.luau`,
`scripts/control.luau`, or the compatibility alias `scripts/mod.luau`. All scripts run in one
private Luau VM per pack. Build and install it like any [selectable pack](packs.md). The
[workshop](../tests/features/mods/proofs/workshop) is runnable source.
[Editor declarations](../sdk/luau/bof3.d.luau) cover the public tables; see [Hook ABI](hook-abi.md)
for the native C hook seam.

## A configurable rule

Save this as `mod.toml`.

```toml
schema = 1
scripts = true
id = "training"
name = "Training"
version = "1.0.0"
category = "gameplay"
capabilities = ["party.write"]

[[settings]]
key = "training"
type = "toggle"
label = "Enable training"
default = true

[[settings]]
key = "rules"
type = "page"
label = "Battle rules"
visible_when = { training = true }

[[settings]]
parent = "rules"
key = "bonus"
label = "Extra damage"
type = "slider"
default = 10
min = 0
max = 100
step = 5
unit = " HP"

[[settings]]
key = "rest"
label = "Restore HP and AP"
type = "button"
enabled_when = { training = true }
```

Save the following as `scripts/control.luau`. The menu reads all labels, defaults and conditions
from the manifest. The filter changes damage for both sides.

```luau
local settings = mod.settings
ui.menu.action("rest", game.party.heal)
settings.on_change("bonus", function(value)
    ui.toast("Extra damage " .. value)
end)

mod.filter("battle.damage", function(amount)
    if not settings.get("training") then return amount end
    return math.min(9999, amount + settings.get("bonus"))
end)
```

Use `api = 1` on both Enhanced and future hosts. The portable surface consists of these Luau names,
IDs, value types, units and callback conventions. Use `mod.api.revision` for the contract and
`mod.api.has("battle.damage")` or `mod.api.has("ui.menu")` before using an optional feature. A
hook's presence does not grant write access. Guest addresses, native layouts and experimental
function hooks are host-specific.

## Settings and buttons

Give each row a unique `key` using lowercase letters, digits or underscores and a nonempty `label`.
Use `help` for longer explanations. Declare parents and condition inputs before their children.
`parent` names a page. `visible_when` and `enabled_when` each compare one earlier setting with a
typed literal, for example `enabled_when = { mode = "custom" }`. Hidden rows disappear. Disabled
rows stay visible.

| Type                         | Additional fields                                                                              |
| ---------------------------- | ---------------------------------------------------------------------------------------------- |
| `bool` or `toggle`           | `default` as a Boolean                                                                         |
| `int` or `slider`            | Integer `default`, `min`, `max`, optional positive `step` and display `unit`                   |
| `choice` or `enum`           | `options` or `choices` as unique strings, `default` as a string and optional parallel `labels` |
| `action` or `button`         | Bind the key with `ui.menu.action(key, callback)`                                              |
| `section`                    | Heading                                                                                        |
| `page`, `group` or `submenu` | Nested page                                                                                    |

Read and change values with `mod.settings.get(key)` and `mod.settings.set(key, value)`. Choices use
option IDs even if labels change. Reads see changes in the same callback. The host persists
successful writes and delivers `on_change(key, function(value, key) ... end)` on the next step,
coalescing edits to the same setting. Set one listener per key. Existing `mods.settings.key` reads
still work for declared settings. A menu edit preserves timers and VM state.

Declare extra controls during control load with the same fields. The short forms supply `type`. A
button callback runs on selection. A value callback runs on change. Use
`ui.menu.register(row, callback)` for a row that already contains its type.

```luau
ui.menu.page({key="tools", label="Tools"})
ui.menu.toggle({key="debug", label="Show area", parent="tools", default=false})
ui.menu.button({key="inspect", label="Print area", parent="tools",
    enabled_when={debug=true}}, function()
    mod.log("area=" .. game.field.get().area)
end)
```

### Placement, ordering and sections

Rows, buttons, values and pages can also be contributed to allowed player pages instead of only the
pack's own menu page:

```toml
[[settings]]
key = "fast_cues"
type = "toggle"
label = "Faster cues"
default = false
placement = "page:audio"
section = "Mods"
order = 20
help = "Shorten audio cue tails."
```

- `placement` accepts a page ID (`"audio"` or `"page:audio"`), a tab root (`"tab:audio"`), or
  `group:audio` / `menu_group:audio`. The `menu_group` manifest key is a shorthand alias for a page
  ID and cannot be combined with `parent` or both placement spellings.
- Allowed placement targets are the player settings pages: **Play**, **Gameplay**, **Speed**, **Game
  Fixes**, **Quality of Life**, **Recovery**, **Cheats & Assists**, **Party Editor**, **Cheats**
  subpages, **Display**, **Rendering**, **Screen Filters**, **Color**, **HUD**, **Atmosphere**,
  **Audio**, **Controls**, its **Prompts/Controller/Keyboard/Sticks/Quick Wheel** subpages.
  Unsupported or privileged targets are ignored and the row stays on the pack's page.
- A `page` row with `placement` becomes a child page under that target and adds a link to it. Rows
  with `parent` stay on the named pack page; rows without either appear on the pack root page.
- `order` is an integer from `-100000` to `100000` and defaults to declaration order. `section`
  groups visible rows under a section heading on the target page; `visible_when` and `enabled_when`
  continue to use earlier settings and hide/disable rows dynamically.
- `help` and search terms are indexed with the mod entry. Contributed rows, links and child pages
  use mod-scoped IDs so two packs can share setting keys without collisions. Disabling or removing a
  pack removes its contributed rows and placed pages while keeping the pack toggle reachable.
- The same fields work in Luau declarations:
  `ui.menu.toggle({key="fast_cues", label="Faster cues", placement="page:audio", section="Mods", order=20})`.

## Loading, permissions and reload

The loader resolves `dependencies` in order. A bare ID is required, `"? other"` is optional,
`"! other"` is incompatible and `"~ other"` adds no ordering constraint. `author` and `version` are
optional strings. `--vanilla` skips the manager entirely.

Mods run through a Factorio-inspired two-stage lifecycle in deterministic dependency order:

1. **Stage 1 (data/prototype stage):** `scripts/data.luau`, then `scripts/data-updates.luau`, then
   `scripts/data-final-fixes.luau`. Each pass runs across every loaded mod before the next pass
   begins. `data.stage` reports the active pass (`"data"`, `"data-updates"`, or
   `"data-final-fixes"`). Mods read and mutate shared prototype tables via `data.raw.<domain>[id]`
   and register entries with `data.extend({ { type = "items", id = 1, ... } })`, and may also use
   `data.override` for raw table rows. If a mod fails during any data pass, its prototype writes for
   that pass and its staged row overrides roll back atomically without reverting earlier mods.
1. **Stage 2 (runtime control stage):** `data.raw` is frozen read-only and `data.stage` reports
   `"control"`. `scripts/control.luau` (or the compatibility alias `scripts/mod.luau` when
   `control.luau` is absent) registers live hooks, menus, console commands, Dev Room entries, and
   timers. Register hooks here, outside callbacks.
1. Events run in load order. Filters receive the previous result as their first argument. A
   successful callback commits its writes. An error rejects its staged actions. Script-local
   mutations and calls already made to the original game function cannot be undone.

Use `require("lib/palette")` to evaluate `scripts/lib/palette.luau` once per pack. Return one
non-nil value. Use lowercase paths with letters, digits, underscores, hyphens, slashes or dots.
Cycles and missing modules raise an error. There is no host file, shell, network or package loader.

With `--mods-dir DIR`, the loader also accepts `DIR/id/mod.toml` and a sibling `scripts/` directory.
Add `--watch-mods` to check every 60 VBlanks. Only the changed pack reloads. A failed edit leaves
the previous VM running. Manifest changes require a restart. Reload preserves the per-pack RNG and
the contents of `mod.storage`. Timers, module caches and callbacks start fresh. Already applied
gameplay changes survive. Use absolute patches on reload. Restart to return to stock data.

| Capability        | Grants                                                                       |
| ----------------- | ---------------------------------------------------------------------------- |
| `party.write`     | Characters, lineup, skills, time, flags, field, warp, genes and save records |
| `wallet.write`    | Zenny                                                                        |
| `inventory.write` | Inventory counts, grants and ability stock                                   |
| `battle.write`    | Live battlers, encounter requests and turn swaps                             |
| `data.write`      | Named data patches outside the data stage                                    |
| `text.read`       | `text.get(key, fallback)` for Enhanced localization strings                  |
| `text.write`      | `text.patch(key, value)` for valid catalog entries                           |
| `internals`       | Only declared paths after consent to this exact pack                         |

Use `mod.log`, `mod.warn` and `mod.error` with `--log-level info --log-file mod.log`. Errors include
pack and failure count. Ordinary VMs stop after three failed calls. Set a positive `heap_mb` to
limit the heap or a positive `interrupts` to limit Luau safepoints per call. Omit these fields for
no budget. Setting `interrupts = 0` also disables that budget. A runaway script can stall the game
or exhaust system memory. Only enable packs you trust. Text arguments must be free of NUL bytes.

## Data tables

`data.get(name, id)` returns a copy. `data.patch(name, id, fields)` validates the entire change
before staging it. Unknown, read-only and out-of-range fields raise errors. Use `pcall` when probing
optional records. IDs are zero-based. Named fields use integers. Full-row byte overrides remain
available through `data.has("data.items")` and `data.override("data.items", id, bytes)` during data
load. Avoid mixing them with named patches on the same row.

```luau
data.apply({
    {table="items", id=3, fields={price=1}},
    {table="spells", id=2, fields={power=80, cost=1}},
    {table="shops", id=0, fields={count=1, category1=0, item1=3}},
})
```

| Table                             | Fields and lifetime                                                                                                                       |
| --------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| `items`                           | `price`, `flags`, read-only `description`                                                                                                 |
| `weapons`, `armor`, `accessories` | `price`, `weight`, `equipability`, `flags`. Weapons and armor have `power`, weapons also have `element`                                   |
| `spells`                          | `cost`, `power`, `element`, `targeting`, `flags` and read-only `description`                                                              |
| `shops`                           | `count` and pairs `category1`, `item1` through `category11`, `item11`. The host validates active stock                                    |
| `growth`                          | `exp`, `hp`, `ap`, packed `power_defense` and `agility_intelligence`, `ability`, `extra_ability`                                          |
| `vital_items`                     | Read-only `description`                                                                                                                   |
| `masters`                         | Override required levels `lesson1` through `lesson6`. Zero inherits the game rule                                                         |
| `genes`                           | `cost`                                                                                                                                    |
| `enemies`                         | Area-local templates with `hp`, `ap`, `power`, `defense`, `agility`, `intelligence`, `exp`, `zenny`, `level`, `status` and read-only `id` |
| `formations`                      | Eight area-local rows with `weight` and read-only enemy indices                                                                           |
| `encounters`                      | `options`, read-only `group` and `boss`                                                                                                   |

Reapply area-local patches on `area.enter` when new area data loads. Edit a spawned battler with
`game.battle.patch`. This API edits existing slots. It does not allocate new disc resources or
rewrite native scripts. Text patches target the Enhanced localization catalog. Disc event text uses
separate encoded message archives.

## Game state

`game.party.get(id)` and `game.party.patch(id, fields)` work on saved characters. See
[Character and Stats](../sdk/luau/bof3.d.luau) for equipment, HP, AP, status, experience, master,
fatigue, base stats and resistances. Use `party.recalculate(id)` after equipment or base edits.
`party.lineup()` returns the active IDs as a Luau array. Use one-based positions for `swap`,
character IDs for `add` and `remove`, or `set_lineup({0, 1})`. Membership flags are distinct from
active order. Use `party.level_locked`, `party.set_level_locked`, `party.heal()`, `party.zenny()`
and `party.set_zenny`. `game.time.get()` reads the play clock.

- `game.inventory.count(category, item)`, `set`, `add` and `remove` cover items (0), weapons (1),
  armor (2), accessories (3) and vital items (4). A stack holds up to 99. Vital items use 0 or 1.
  `inventory.notes` holds ability stock. `party.skills` addresses a character's flattened slots.
- `game.battle.state()` reports active mode, round, encounter and slots. During an active turn, the
  read-only `action_type` and `action_id` identify the selected action. For an ability
  (`action_type == 4`), `action_id` is the ability table index, even before its hit resolves. Use
  `get`, `patch`, `damage`, `heal` and `status` on live copies. Allies start at slot 0 and enemies
  at 3. Read `order(index)` or `swap_turns(a, b)` within the live order. `start(encounter)` requires
  an idle field and starts at the party leader's current position.
- `game.field` and `game.world` expose area, scenario, request, BGM, encounter steps and the live
  party leader's position and facing. `get().x` and `get().y` are integer map cells. A patch
  preserves any fractional step and must fit inside the map. Position and facing become read-only
  during transitions and outside field mode. `actors.get(id)` and `actors.patch(id, fields)` target
  separate field actors. Wait for `mode == 2` and `request == 0` before `warp(area, x, y, facing)`.
  Use valid destinations for that map.
- `game.flags.get(bit)` and `set(bit, enabled)` address event flags. The `story` and `chests`
  subtables use the same methods. `game.genes.unlock(id, enabled)` changes the discovery mask.
  `game.masters.flags` reads or patches saved met and apprenticed bytes. `game.fishing` exposes
  catch records. `game.fairy` exposes culture, progress and read-only count.

A record can be unavailable in the current mode. Game logic can overwrite direct state edits. Use a
separate save when developing. Check the
[workshop control script](../tests/features/mods/proofs/workshop/scripts/control.luau) for timing
and validation examples.

Native game modules and native plugins can also add rows, actions and physical world-room stations
to the built-in Dev Room through `runtime::DevRoomRegisterExtension` and
`runtime::DevRoomRegisterWorldExtension`; see [Dev Room](dev-room.md).

## Hooks, HUD and input

- `mod.on(name, callback)` receives positional event arguments. Return `false` to cancel only
  cancellable events. Aliases include `area.enter`, `battle.turn`, `menu.open` and `learn`. `damage`
  and `steal` observe filtered damage and steal chance. `shop.open` follows shop mode.
- `mod.filter(name, function(value, ...) return value end)` must return a finite integer within the
  hook's range. `mod.func(name, {pre=fn, replace=fn, post=fn})` targets a function hook. A
  replacement receives `original` first. Enhanced reuses the incoming native arguments and caches
  the first result for `battle.calc_damage`, `field.encounter_can_run`, `inventory.item_add` and
  `party.apply_level_ups`. Other original calls raise an error. Use filters to change values.
- `after(frames, fn)` and `every(frames, fn)` return IDs for `game.timers.cancel(id)`. Timers use
  elapsed VBlanks since script load, with 128 timers per pack. `mod.rng(min, max)` includes both
  endpoints. `mod.rng(max)` starts at 1. `mod.rng()` returns a nonnegative 31-bit value.
- `frame` receives session VBlank, held, pressed and released masks. `input` receives the three
  masks on changes. `input.bind(mask, fn)` reacts to presses. `input.held`, `pressed` and `released`
  return the mask, or a Boolean when passed a mask.
- `ui.hud(fn)` registers a frame callback. Draw `ui.text`, `ui.rect`, `ui.panel` and `ui.bar` in a
  centered 1280 × 720 safe frame using RGB integers. Use `ui.toast` for a short message. Use
  `--offscreen --shot 120 --out build/hud` to capture the overlay. Headless screenshots show the
  game layer.
- `audio.sfx(id)` plays section sounds 0-23. `audio.cue("cancel")` and `audio.cue("confirm")` play
  menu cues. `audio.bgm()` reads the saved track ID.

The original `mods` table, `game.victory()`, `game.message`, `game.cue`, `game.set_flag`,
`inventory.grant` and `party.restore` remain available. Native event, filter, function, toggle and
row descriptors come from `config/hooks.toml` in the game source. Check the generated
`game/mod_hook_table.h` for argument names, cancellation, stability and ranges.

## Guest memory

Add `capabilities = ["internals"]` and `internals = ["memory"]` only when named records cannot
express the change. The player must approve the exact manifest and script payload in the menu.
Changing a module invalidates that approval. Consent cannot be granted by a script.

`mem.sym("g_Items")` resolves an allowed data table. `mem.read_bytes(address, size)` and
`mem.write_bytes(address, bytes)` transfer bytes within one validated span. Integer helpers use
`u8`, `u16`, `u32`, `i16` and `i32` suffixes in little-endian order. Under `internals = ["memory"]`
alone, only the low 64 KiB of guest RAM and selected pointer-free resident tables are exposed. Under
`internals = ["ram"]` (or `["unrestricted"]`), the full 2 MiB PS1 RAM, 1 KiB scratchpad and 15 named
resident globals are available via `mem.symbols()` and `mem.sym(name)`. Prefer `data.patch` for
validated edits.

## Unblocked SDK additions (`api = 1`)

- **Hybrid packs:** A single `mod.toml` may combine `api = 1` scripts with `theme`, `profile`,
  `localization`, `emblem`, `font`, `textures = true`, and native plugin payloads. Use the same pack
  layout in a ZIP or a development directory.
- With `asset.read`, call `mod.list_assets("data/")` to discover files.
  `mod.read_asset("data/rules.json")` returns the file as a binary-safe string. Parse JSON, TOML or
  binary tables in your mod. For large files, `mod.read_asset("data/table.bin", offset, length)`
  reads up to `length` bytes from a zero-based byte offset. It returns an empty string at EOF and
  `nil` for invalid paths, offsets beyond EOF or read errors. Paths are relative to the pack.
  Absolute paths, traversal, NUL bytes and loose symlinks are rejected.
- Native plugins can query `asset_size` and call `read_asset` with a caller-owned buffer. Check
  `NativeModHost.struct_size` and the callback pointers at initialization, then retain the callbacks
  and `asset_context` through shutdown. Normal native plugin consent and digest checks apply.
- **Capabilities & developer override:** Manifest capabilities now include `field.write`,
  `audio.write`, `settings.write`, `input.write`, `render.write`, `dev.write`, `asset.read`, and
  `unrestricted` (or `"*"`). Launch with `--unrestricted-mods` to bypass per-mod consent prompts
  outside `--vanilla` and RetroAchievements Hardcore.
- **Dynamic hooks & chained replacements:** `mod.on`, `mod.filter`, `mod.func`, `mod.opcode`, and
  `mod.on_custom` return integer handles that can be unregistered with `mod.off(handle)`. Runtime
  hook registration and `data.override` / `text.patch` are allowed in live sessions. Multiple mods
  defining `func.replace` chain so each wrapper's `original(...)` calls the previous mod before
  reaching the native C original. Inspect active hooks with `mod.hooks()`, dynamic caps with
  `mod.get_cap(name)`, and tables with `data.count(name)`, `data.row_size(name)`, and
  `data.tables()`.
- **Persistent nested storage & cross-mod IPC:** `mod.storage` and `mod.emit` / `mod.on_custom`
  support nested tables (depth up to 16, cycle-checked, binary-safe strings) and persist atomically
  to `mod-storage/<id>.dat` via `mod.save_storage()`, reload, and session exit. Share typed RPC
  functions across mods with `mod.export(name, fn)`, `mod.call(modId, name, ...)`, and `mod.mods()`.
- **Rich 2D canvas & viewport:** `ui.draw_ex(spec)`, `ui.border`, `ui.gradient`, `ui.line`,
  `ui.circle`, `ui.triangle`, `ui.clip_push`, `ui.clip_pop`, `ui.viewport()`, and
  `ui.measure_text(text, size?, bold?)` render translucent RGBA shapes, rounded panels, four-corner
  gradients, and bold/outlined text. Unbalanced clip pushes unwind automatically each frame.
- **Expanded game, audio, field, battle & party APIs:**
  - `game.party`: `learn_ability`, `equip_ability`, `clear_abilities`, `set_level`, `set_master`,
    `learn_master_skills`, `join`, `leave`.
  - `game.battle`: writable `turn`, `boss`, `acting`, `action_type`, `action_id`, `target`,
    `turn_cursor`; `start_formation`, `end_battle`, `refill_ap`.
  - `game.field`: `map_width`, `map_height`, `spawn_actor`, `hide_actor`, `interact_actor`,
    `warp_to_actor`, `bring_actor`, expanded actor fields, `game.camera`, `game.scenario`, and
    `game.flags.search_spots`.
  - `audio`: `play_se(id)` supports the full `0..65535` range; added `play_bgm`, `stop_bgm`, and
    `set_muted`.
  - `input`: `suppress(mask)` and `inject(mask)` apply per-frame pad overrides (gated off in
    `--vanilla` and Hardcore).
  - Data views: `dragon_forms`, `dragon_recipes`, `dragon_form_abilities`, `fishing_rods`,
    `fishing_trades`, read-only `fairy_gifts` and `battle_learn_odds`.
  - 26 of 28 public `HOOK_FUNC_*` originals are wired in `ModOriginal` (`Battle_RollEnemyDrops` and
    `Battle_TryEscape` are `static` in the decomp and await upstream exposure).
- **Host, Dev Room & console REPL:**
  - `host.info()` and `host.settings.{get,set,list}` (write-gated in `--vanilla` and Hardcore).
  - `ui.dev_room.add_record(spec, cb?)` and `ui.dev_room.add_station(spec, cb?)` register live Dev
    Room rows and world-room stations with automatic reload/teardown cleanup.
  - `console.register(name, help, cb)` adds custom commands to the Developer Console. Built-in
    console commands `lua <code>` / `luau <code>` run a persistent unrestricted REPL (requires
    Developer Mode and unlocked assists), and `mods` / `mods reload` inspect or hot-reload script
    packs.
- **Additional strict-typed SDK modules (`sdk/luau/bof3/`):** `bof3/constants`, `bof3/color`,
  `bof3/codec`, `bof3/canvas`, and `bof3/dev` join the existing seven embedded modules.

## Render, lighting and material hooks

All mutating `render.*` calls require the `render.write` capability (or `unrestricted`) and stay
dormant under `--vanilla`. `render.atmosphere.get()` is read-only. Active script overrides clear
automatically when a script session reloads or exits so stale lighting state never persists.

- `render.lighting`: `set_spell_rule(module_id, rule)`, `clear_spell_rule(module_id)`,
  `clear_spell_rules()`, and `set_glow_colors(colors)`. Spell rules accept `suppress` (overrides the
  default battle spell exclusion for `module_id`), `gain` (`0.0..4.0`), and `color_tint` / `tint`
  (`0xRRGGBB`). Module ID `0` acts as a wildcard fallback.
- `render.atmosphere`: `get()`, `override(patch)`, `clear()`, `set_area_profile(area_id, patch)`,
  and `clear_area_profile(area_id)`. Supported patch fields: `region`, `day_phase`, `sun_azimuth`,
  `radiance_gain`, `radiance_reach`, `shadow_strength`, `shadow_softness`, `ao_strength`,
  `rim_strength`, `shaft_strength`, `reflection_strength`, `reflection_ripple`,
  `reflection_zone_mask`, `fog_density`, `fog_color`, `weather`, `color_grade`, `ambient_particles`,
  `environment_light`, `water_effects`, `mist`, `scene_detail`, and `glow_colors`.
- `render.lights`: `add_emitter(spec)`, `update_emitter(id, spec)`, `remove_emitter(id)`, `clear()`,
  `add_vram_rule(spec)`, and `clear_vram_rules()`. Emitters support `space` (`"screen"`, `"world"`,
  or `"actor"`), `x`, `y`, `radius` (`1..240`), `intensity` (`0..4`), `color_rgb` / `color`,
  `flicker_amp`, `flicker_hz`, and `enabled`. VRAM rules match `page`, `clut` (`-1` for wildcard),
  `u0`/`v0`/`u1`/`v1`, `threshold`, `battle_only`, and `field_only`.
- `render.materials`: `set_profile(key, mat)`, `clear_profile(key)`, `clear_profiles()`, and
  `reload()`. Class keys `"global"`, `"ground"`, `"actor"`, and `"raised"` tune `roughness`,
  `metallic`, `normal_strength`, `specular_strength`, `emissive_gain`, `rim_gain`, `ao_gain`, and
  `albedo_tint`.

Limits and invariants:

- Up to 16 active dynamic emitters, 16 VRAM light rules, and 4 `glow_colors` swatches are evaluated
  per frame.
- Canonical 1x VRAM stays unmodified; all lighting, fog, and material effects run strictly in the
  presentation passes and honor the UI guard band. The lighting budget limits battle additions to
  0.11 linear and spell accents to 0.18. Bloom starts at 0.92.
- Pack-level declarative defaults and companion PBR textures (`media/normals/`, `media/orm/`,
  `media/emissive/`, and `media/materials/render.toml`) are documented in
  [Enhanced mods and ZIP packs](packs.md#companion-pbr-maps-and-render-overrides).

## Spell recipes

To give Flare a warm cast glow and two embers on contact, add the following file to a
[pack](packs.md#make-your-first-mod) as `assets/spells/ability_091.vfx.toml`.

```toml
schema = 1
duration_ms = 240
cancel_on_next_cast = true
replace_base = false

[[phases]]
id = "kindle"
trigger = "cast_start"
duration_ms = 240
light = { color = [1.0, 0.79, 0.67], radius = 44.0, intensity = 0.065 }

[[phases]]
id = "contact"
trigger = "impact"
duration_ms = 165
camera = { trauma = 0.085 }
light = { color = [1.0, 0.69, 0.51], radius = 58.0, intensity = 0.145 }
emitter_kind = "sdf"
particles = { preset = "ember", count = 2 }
feedback = { hitstop_ms = 85 }
```

A later pack can soften just the contact light by supplying the same path with these contents.

```toml
schema = 1

[[phases]]
id = "contact"
light = { intensity = 0.105 }
```

**Targets.** In `assets/spells/<id>.vfx.toml`, use `ability_` or `bmagic_` plus a decimal ID
(1..65535). For Flare, Enhanced looks up `ability_091` first. The fallback `bmagic_381` requires
Flare's effect module to be active, so it may start later. Unmatched spells keep built-in effects.
`--vanilla` bypasses recipes.

**Layers.** Include `schema = 1` in each file. Optional root `id` must match `<id>` exactly. Give
each `[[phases]]` a unique `id` using ASCII letters, digits, underscores or hyphens. Layers patch
matching IDs and append new ones. `inherit = false` starts fresh. By default `cancel_on_next_cast`
cancels pending phases. `replace_base = true` skips built-in modern accents while preserving the
original animation and combat timing. Invalid reloads keep the previous recipes.

**Cues.** Choose a `trigger` by timing and position. On cast, `cast_start` (default, alias `start`),
`charge` and `aura` use the caster when available. `projectile` uses the target. Each spell hit,
heal, revive or status cue starts `impact` and `aftermath` at the target. Delay any phase with
`start_ms` (default 0). Set `duration_ms` or cue-relative `end_ms`. New phases without either run to
the declared recipe end. Durations are 1 to 10000 whole milliseconds of game time. Root
`duration_ms` bounds all phases and defaults to the latest phase end.

**Effects.** Use either nested or flat keys per field. Unknown keys and custom Slang are rejected.

- `light.color`, `light.radius` and `light.intensity` map to `light_color_rgb`, `light_radius` and
  `light_intensity`. Use nonblack RGB in `0..1`, 12 to 240 logical pixels and intensity `0..0.18`.
  Recipes allow three light pulses per rolling second per trigger. Playback applies the same limit
  across triggers and targets in real time during play and game time during scripted captures.
- `particles.preset` and `particles.count` map to `particle_kind` and `particle_count`. Use a
  [built-in kind](#weather-and-particle-hooks) or `dust_mote` and 1 to 64 particles, up to 512 per
  recipe. Bursts use `emitter_kind = "sdf"` automatically. Each phase accepts one light and one
  burst, also written as `[[phases.lights]]` and `[[phases.particles]]`.
- `camera.trauma` or `camera_trauma` sets shake (`0..1`). Under `feedback` or directly on the phase,
  `hitstop_ms` holds the actor's pose (0..350 ms). Set either or both motors with `rumble_low` and
  `rumble_high` (0..1 each) and a positive `rumble_ms` up to 2000. `audio_duck_db` lowers music
  (`-20..0`).

**Player settings.** Enable **Battle Highlights** for lights, **Spell Particles** for bursts and
**Spell and Critical Hit Glow** for pose holds. Flash Reduction or Reduced Motion disables all
three. Impact Screen Shake, Controller Vibration and Impact Audio Ducking require interactive play
with Combat Vibration enabled. Reduced Motion also disables shake.

## Weather and particle hooks

All mutating `weather.*` and `particles.*` calls require the `render.write` capability (or
`unrestricted`) and stay disabled under `--vanilla`. `weather.get(area_id)` and `particles.count()`
are read-only. Active script overrides clear automatically when a script session reloads or exits.

- `weather`: `set(spec_or_preset)`, `clear()`, `get(area_id?)`, `set_area(area_id, spec_or_preset)`,
  and `clear_area(area_id)`. Supported presets: `"clear"`, `"rain"`, `"storm"`, `"snow"`,
  `"blizzard"`, `"dust"`, `"fireflies"`, `"embers"`, `"sandstorm"`, `"chrysm"`, and `"leaves"`.
  Optional table fields: `intensity` (`0.0..2.0`), `wind_x`, `wind_y`, `tint_rgb` / `tint`
  (`0xRRGGBB`), `light_gain`, and `enabled`.
- `particles`: `emit(spec)`, `clear()`, and `count()`. Supported kinds: `"rain"`, `"rain_splash"`,
  `"snow"`, `"firefly"`, `"ember"`, `"desert_sand"`, `"chrysm_sparkle"`, `"leaf_petal"`,
  `"flame_cinder"`, `"frost_shard"`, `"arcane_spark"`, `"holy_mote"`, `"aura_mote"`,
  `"shimmer_glint"`, `"light_beam"`, `"star_glimmer"`, `"slash_arc"`, `"impact_ring"`,
  `"claw_rend"`, `"lightning_bolt"`, `"venom_bubble"`, `"void_wisp"`, `"rock_debris"`,
  `"water_droplet"`, `"sacred_sigil"`, `"status_spiral"`, `"sound_wave"`, and `"shield_hex"`. Layer
  values `"effect"` and `"effect_front"` sort strictly behind `GameUI`. Optional fields: `count`,
  `origin_x`, `origin_y`, `spread_x`, `spread_y`, `speed`, `size`, `life_sec`, `emissive`,
  `color_rgb` / `color`, `end_color_rgb` / `end_color` (Oklab lifetime color blend), `alpha_scale`,
  `dir_angle_rad` / `angle`, `cone_half_angle_rad` / `cone`, `gravity`, `drag`, `velocity_aligned`,
  `world_anchored`, and `animated_lifetime`.

Limits and invariants:

- Particles share a pre-allocated SOA pool capped at 1024 active instances with zero per-frame heap
  allocations.
- Up to 8 brightest emissive sparks feed Radiance Cascades dynamic light slots per frame.
- Weather renders strictly into the world pass behind isolated `GameUI` (`ot[1]`) and `TopFade`
  (`ot[0]`).
- True HDR swapchain output (`[display.color]` `hdr = off|auto|on`, `hdr_peak_nits`,
  `hdr_paper_white_nits`, `tonemap = none|reinhard|aces|agx`) negotiates scRGB
  (`HDR_EXTENDED_LINEAR`) or HDR10 PQ (`HDR10_ST2084`) with automatic SDR fallback, keeps isolated
  `GameUI` at paper white, and lets world lights, spells, weather sparks, and companion brightmaps
  (`_e.png`, `_brightmap.png`, `_emissive.png`) bloom into HDR headroom.

## Declarative scaling overrides (`scaling_rules`)

Mods can customize difficulty curves, Dragon Tier progression, director pacing, combat bounds, and
per-enemy overrides without writing Luau by pointing `mod.toml` at an optional TOML file (packaged
inside a `.zip` pack or loose mod directory):

```toml
schema = 1
id = "custom-balance"
name = "Custom Balance"
version = "1.0.0"
scaling_rules = "scaling.toml"
```

- **Strict validation and layering:** `scaling_rules` is parsed by `scaling::ParseScalingConfigTOML`
  (`src/engine/scaling/src/toml_codec.cpp`), which rejects unknown sections, misspelled keys, wrong
  types, and out-of-range values with a clear diagnostic. Overrides compose cleanly in order:
  `Default -> data/data_scaling.toml -> mod scaling_rules`. Disabling a mod restores the base
  `data/data_scaling.toml` layer intact. Scaling mods stay blocked in `--vanilla` and Hardcore
  modes.
- **Canonical TOML sections:**
  - `[dragon_tier]`: Dragon Tier `I..XX` scaling bases, boss per-tier multipliers, party progression
    bases, and post-game log knee (`max_tier`, `hp_base`, `party_offense_base`, etc.).
  - `[enemy_tiers.<tier>]`: Per-tier stat exponents (`normal`, `scripted_event`, `mini_boss`,
    `major_boss`, `super_boss`) for `hp`, `ap`, `power`, `defense`, `agility`, `intelligence`, and
    `ability`.
  - `[curves.<curve>]`: Curve profiles (`vanilla`, `balanced`, `dynamic`, `challenge`, `overdrive`)
    controlling caps, multipliers, comeback, regen, AP/Dragon AP cost, and synergy tuning.
  - `[enemy_reference]`: Reference growth knees (`linear_max_level`, `mid_slope`, `post_slope`) and
    archetype clamping bounds (`archetype_min`, `archetype_max`).
  - `[combat]`: Shared combat bounds, reward exponents, asymptotic crit tuning
    (`crit_soft_knee_pct = 22`, `max_non_guaranteed_crit_pct = 40`), debuff caps, and anti-sponge
    enemy turn-regen factors (`enemy_turn_regen_normal_factor = 0.65`,
    `enemy_turn_regen_boss_factor = 0.20`).
  - `[director.<mode>]`: Dragon Trial Director tuning (`standard`, `aggressive`, `forgiving`,
    `chaos`).
  - `[[enemies]]`: Targeted enemy overrides specifying exactly one scope (`all = true`,
    `family = "dragon" | "demon"`, `id = <0..255>`, or `encounter_id = <0..511>`), optional `tier`,
    and stat/reward/level multipliers. Overlapping scopes compose deterministically:
    `global -> family -> enemy_type -> encounter_id`.
- **Modder workflow:** Place custom scaling rules in `data/data_scaling.toml` (see
  [Scaling and balance](scaling-balance.md) for curve tables, bounds, and `scaling_test`
  verification).

## Live prototypes, rules, remote RPC, commands, and lifecycle

Mods can stage prototypes across three startup passes (`settings.luau`, `data.luau`,
`data-updates.luau`, and `data-final-fixes.luau`) and also mutate prototypes, rule pipelines,
inter-mod RPC interfaces, and console commands live during `control.luau` without restarting the
session. Live prototype writes during `control` require the `data.write` (or `unrestricted`)
capability. All game table mutations and hook dispatches stay bypassed under `--vanilla`, and
removing or restoring a table prototype immediately reverts its retail bytes.

### Live prototype graph (`data`)

- `data.raw.<domain>[id]`: read, upsert, deep-merge, or assign `nil` to remove and tombstone an
  entry. Supports both string IDs (custom modded content) and integer IDs (base game rows).
- `data.extend(entries)`: atomically insert or merge a batch of `{ type, id, ... }` prototypes with
  nested tables and arrays. Invalid entries roll back the entire batch without bumping generation.
- `data.patch(category, id, delta)`: deep-merge `delta` into an existing prototype (or retail table
  row) with atomic validation and rollback. Returns `true` when updated.
- `data.remove(category, id)` and `data.restore(category, id)`: remove with tombstone or restore to
  the startup base snapshot (or retail bytes for base rows).
- `data.get(category, id)`, `data.ids(category)`, `data.categories()`, `data.count(category?)`, and
  `data.generation()`: inspect live prototype state deterministically.
- `data.on_change(fn)`: subscribe to live prototype diffs
  (`{ kind, category, id, generation, fields }`); returns a handle removable with
  `mods.off(handle)`.

### Composable rule pipelines (`rules`)

- `rules.add(pipeline, ruleId, stage, priority, fn)`: register or update a rule in `"before"`,
  `"resolve"`, or `"after"` stage ordered by ascending `(stage, priority, owner, ruleId)`.
- `rules.remove(pipeline, ruleId)`: remove a rule live without restart.
- `rules.execute(pipeline, value, tag?, params?)`: run all stages and return `(value, cancelled)`.
  Cancelling in `"before"` or `"resolve"` skips remaining pre/resolve rules while still running
  `"after"` observers.
- `rules.list(pipeline?)`, `rules.param(name)`, and `rules.tag()`: inspect registered pipelines or
  rules and read the active execution tag and numeric parameters.

### Inter-mod RPC (`remote`), live commands (`commands`), lifecycle (`script`), and utilities

- `remote`: `add_interface(name, methods)`, `remove_interface(name)`, `call(name, fnName, ...)`, and
  `interfaces()` expose structured multi-return inter-mod RPCs with automatic cleanup on mod unload
  or reload.
- `commands`: `add_command(name, help, fn)`, `remove_command(name)`, `list()`, and
  `call(name, parameter?)` register and run live debug commands (`fn({ name, parameter })`). The
  developer console also lists these commands when assists are available. Built-in commands take
  precedence, followed by `console.register` and then live commands.
- `script`: `on_init(fn?)`, `on_load(fn?)`, `on_configuration_changed(fn?)`, and
  `on_nth_tick(interval, fn?)` bind lifecycle and periodic tick callbacks (`nil` unregisters).
  `on_init` runs after the session binds all loaded controls, including on a full script reload.
  `on_load` runs after a save slot restores storage for every loaded mod. Raw machine snapshots lack
  this storage. A hot reload that changes a mod version triggers `on_configuration_changed` in the
  active controls.
- `util.deepcopy(value)` deep-copies nested tables safely (including cyclic references), and
  `mods.reload(id?)` re-syncs live control registrations without forcing a full session restart.
