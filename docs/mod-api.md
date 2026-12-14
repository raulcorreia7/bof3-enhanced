# Mod API

Enhanced has one mod API, v1. A mod is a PK4 with a `mod.toml`. Every hook, table and toggle comes
from one table in the decomp, `config/hooks.toml`. The build generates the descriptors, the C header
and the checks from it, so adding a hook takes one row plus its call site.

## Primitives

| Primitive           | What a mod does                                                                                 | Hook kind        |
| ------------------- | ----------------------------------------------------------------------------------------------- | ---------------- |
| Events              | Runs at a point. A row with `cancel = true` can stop the action (pre); the rest observe (post). | `event`          |
| Filters             | Changes a value, clamped to the row's range.                                                    | `value`          |
| Function hooks      | Runs before, after or instead of a hooked game function.                                        | `func`           |
| Data                | Overrides table rows once at load.                                                              | `row`            |
| Toggles             | Turns game fixes and features on or off.                                                        | `fix`, `feature` |
| State and lifecycle | Reads typed state, calls actions, keeps storage, uses seeded random numbers, reads settings.    | —                |

Handlers from several mods run in load order, each seeing the previous result. Enhanced's own
gameplay code runs after mods, then observers. Rows marked `tier = "internal"` stay out of the API
and say why in `internal_reason`.

## Manifest

```toml
api_version = 1
api = 1
id = "steady-steps"
name = "Steady steps"
dependencies = ["? other-mod"]
capabilities = ["party.write"]

[[settings]]
key = "rate"
label = "Encounter rate"
type = "int"
default = 100
min = 0
max = 200
step = 10
```

`dependencies` entries take `?` (optional), `!` (incompatible) or `~` (no ordering) before the id.
Capabilities are `party.write`, `battle.write`, `wallet.write`, `inventory.write` and `text.read`.
`internals = ["party.gold"]` lists the Game internals paths the mod needs: Decomp-named data and
functions with no stability promise, enabled only after the player consents. `version` and `author`
are shown in the mod manager. Settings are `bool`, `int` or `choice`.

Scripts are `scripts/control.luau` (runs during play) and `scripts/data.luau` (runs once at load and
edits table rows). Data packs instead name `theme`, `profile`, `localization`, `emblem` or `font`.

## Game module ABI

`src/api/mod/mod_api_v1.h` is the only C boundary. Each table starts with `version` and `size`, and
fields are only ever appended. `ModHost` is the table the host gives the game module: filter,
notify, reject, rows and reject_rows. The module refuses a table with a different `version`, or with
a `size` smaller than the fields it reads. `ModApiV1` is the table for native mods. Hook descriptors
(`kModHooks`) and data tables (`kModTables`) are generated into `game/mod_hook_table.h`.
