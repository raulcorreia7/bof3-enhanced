# Dev Room

The Dev Room is a developer-mode-only debugging workbench built into Enhanced. It drives the live
game state and retail area data instead of authoring a separate map, so every action affects the
current save immediately. Use a disposable save; the screen never writes a save by itself.

It is available when `gameplay.developer_mode` is enabled; assist locks no longer hide the overlay.
Enter it with:

- Developer settings -> **Enter Dev Room** (warps directly into the physical hall; opens the
  workbench if outside the field, and shows **Leave Dev Room** while inside)
- Developer settings -> **Open Dev Room Workbench** (opens the overlay without warping)
- `F9` from the field or main menu (opens the workbench overlay)
- Console command `devroom` (warps into the hall; `devroom menu` opens the workbench, `devroom exit`
  returns, `devroom hall` returns to the Grand Hall from a content room, `devroom hall <0..4>` jumps
  straight to a workbench hall, `devroom room <1..9|custom>` enters a specialized content room)
- Pressing Confirm (`X`) on the physical Dev Room entrance on a world map

The header always shows `DEV ROOM - live save edits. Use a disposable save.`

## Physical world room

On any world map, the first visit installs a visible entrance marker on an off-path walkable cell
near the party's arrival point without altering the cell's collision class (camping and encounters
continue to work normally). Stand on the marker and press **Confirm** to warp into the Dev Room's
physical 100x80 area (unused retail area slot 190): a connected 3x3 grand VR hall loop with dark
steel halls, medium steel corridors, light panel walls, a pale return pad, and generous 3x3 amber
station pads. The party spawns on the pale return pad; stepping off it and back on (or pressing `R`
from any room) safely returns to the exact saved retail area, position, facing, and prior
`last_area_id` context (including world-map battlefield exits). Toggling Developer Mode off restores
the original world-map tile cleanly.

All nine halls connect around both an inner cross and an outer perimeter ring with zero dead ends:

- Center hub: **Control Room** (`control`)
- North: **World Hall** (`world`)
- East: **Bestiary Hall** (`bestiary`)
- West: **Inventory Hall** (`inventory`)
- South: **Training Hall** (`training`)
- Northwest: **Visual Lab** (`visual_lab`)
- Northeast: **Audio Lab** (`audio_lab`)
- Southeast: **Scenario Lab** (`scenario_lab`)
- Southwest: **Modder Wing** (`mod_wing`, gallery space for custom Luau/native physical stations)

The canonical layout geometry and explicit `DevRoomPhase` state machine live in
`src/game/dev_room_layout.h` and are verified by `tests/game/dev_room_layout_test.cpp` (full 5x5 FSM
transition matrix, BFS reachability from the hub, disjoint 3x3 station pads, symmetric wing
doorways, SubRoom bounds, and no overlap with the return pad).

### Explicit state machine

All Dev Room navigation flows through `bof3::detail::Fsm` using `runtime::DevRoomPhase`:

- `Inactive`: party is in normal retail play outside area 190.
- `GrandHall`: party is inside the 3x3 Grand Hall (`active_room_id = 0`).
- `SubRoom`: party is inside a walk-in specialized content room (`active_room_id > 0`) with a
  bookmarked `return_wing`, `return_position`, and `return_facing`.
- `BattlePreview`: battle launched from the Grand Hall or a SubRoom; returning to field mode
  automatically transitions back to the exact bookmarked room and position.
- `Transitioning`: transient guard phase enforcing that every state change passes validation.

### Walk-in specialized content rooms

Each Grand Hall wing provides a distinct walk-in **Doorway** (clear of the wing's station pad, hub
return pad, and modder pedestals) into a self-contained 40x32 content room with interactive stations
and a guaranteed **Return Doorway** at `(50, 53)` back to the exact wing entrance:

| ID  | Wing           | Content Room               | Focus                                          |
| --- | -------------- | -------------------------- | ---------------------------------------------- |
| 1   | Bestiary Hall  | **Combat & Enemy Lab**     | Bosses, enemies, battle reveal toggle & return |
| 2   | Training Hall  | **Spell & VFX Showcase**   | Abilities, masters, lighting & camera shake    |
| 3   | Inventory Hall | **Party & Armory Lab**     | Party swap, dragon genes, stats, gear & shops  |
| 4   | Control Room   | **Sprite & Animation Lab** | Sprite sheets, actors, HFR & PBR diagnostics   |
| 5   | Visual Lab     | **Render & Camera Lab**    | HD-2D, bloom, daylight, aspect ratios & PGXP   |
| 6   | Audio Lab      | **Audio & Reverb Studio**  | BGM/SFX audition, SPU reverb & StudioHd        |
| 7   | Scenario Lab   | **Localization & UI Lab**  | Text flags, fonts, skins & locale reload       |
| 8   | Modder Wing    | **Modder Sandbox**         | Custom room & station registry sandbox         |
| 9   | World Hall     | **Retail Area Preview**    | Optional retail map warp with return bookmark  |

Custom rooms and stations can be registered through native C++ hooks:

- `runtime::DevRoomRegisterCustomRoom` / `DevRoomUnregisterCustomRoom` (IDs `>= 100`)
- `runtime::DevRoomRegisterStation` / `DevRoomUnregisterStation` (targeting Grand Hall `0` or any
  built-in/custom content room; negative `(x, y)` coordinates auto-slot cleanly)

Mod and native extensions can also register legacy physical stations through
`runtime::DevRoomRegisterWorldExtension`. The Luau scripting surface remains intentionally narrow on
`ui.dev_room.add_record` and `ui.dev_room.add_station`.

### In-world HUD and quick jumps

While walking inside area 190 with the workbench closed, Enhanced renders a live Dev Room HUD:

- **Top-center wing nameplate**: current wing name, color accent bar, player grid coordinates
  `(x, y)`, and contextual nearby station prompt.
- **Top-right Grand Hall minimap**: live 100x80 footprint with all nine color-coded wings,
  connecting corridors, amber built-in station pads, cyan modder pedestals, silver return-pad
  beacon, and live player dot.
- **Bottom-center quick-jump bar**: `1-9` jumps directly to any built-in hall pad, `R` returns to
  the saved field position, and `F9` opens the workbench overlay.

Mod stations registered through `dev.add_station` without explicit `x, y` coordinates automatically
slot onto open pedestal positions inside the Southwest **Modder Wing** (`kModderPedestalSlots` in
`src/game/dev_room_layout.h`).

### Extended testing hooks

`runtime::DevRoom` in `src/api/runtime/dev_room.h` exposes trailing defaulted testing hooks, all
wired into the Diagnostics lab actions and quick-jump controls:

- `warp_area_at(area, x, y)`: exact cell warp in the field
- `set_bgm(bgm_id)`: audition any BGM track (`0` stops BGM)
- `set_encounter_steps(steps)`: inspect or reset encounter pacing
- `set_party_stats(character_index, hp, ap)` and `set_zenny(amount)`: exact stat/currency stress
  tests
- `set_battle_all_enemies_hp(hp)` and `set_battle_party_full()`: fast battle verification
- `hall_station_count()` / `hall_station(index, out)`: enumerate every built-in physical station
- `hud_snapshot(out)`: read-only snapshot powering the live wing nameplate, minimap, and station
  prompt

## Map and halls

The opening overlay map mirrors the physical room: a central **Control Room** with four wings:

| Hall                      | Tabs                                      | What it is for                                                                                                                    |
| ------------------------- | ----------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| **Control Room** (center) | Battle, Actors, Sprites, Flags            | Live battle slots and HP, active field actors/NPCs, sprite-sheet fields, and scenario/puzzle flags                                |
| **World Hall** (north)    | Areas, Battles, Assets, Diagnostics, Mods | Every retail area and local formation, scanned disc archives, live runtime/camera/disc diagnostics, and registered mod extensions |
| **Bestiary Hall** (east)  | Bosses, Enemies                           | Every scripted/boss battle and every area enemy template with stats and drops                                                     |
| **Inventory Hall** (west) | Items, Shops                              | Every item/weapon/armor/accessory/vital record and every shop stock                                                               |
| **Training Hall** (south) | Abilities, Masters, Party                 | Abilities, master bonuses/lessons, character levels, party join/remove, wallet and dragon genes                                   |

Use the arrow keys or `Tab`/`Shift+Tab` on the map to move between halls, `Confirm`/`Enter` to enter
a hall, and `Back` to return to the map (or close the screen from the map). Inside a hall, the tab
strip shows only that hall's tabs. Typing filters the current tab; `Backspace` edits the filter;
`Tab`/`Shift+Tab` cycles the hall's tabs. `Confirm` moves into the action pane, `Back` returns to
the list, and `Left`/`Right` cycle choice rows.

## Debug coverage

- **Areas**: all 200 areas; warp to a safe walkable cell or launch any of the area's eight local
  encounter formations without visiting it first. Warps run on the first unpaused frame after the
  overlay closes.
- **Battles**: the current field area's formations with weights and enemy names.
- **Bosses**: all scripted encounters with mapped native area and live boss slot; launch the fight
  or warp to its area.
- **Enemies**: enemy templates scanned from the retail disc (or the current area when no disc
  catalog is loaded), with stats, drops and a direct formation fight link.
- **Items / Shops**: every valid item record and every shop stock; give/clear individual records,
  fill the inventory, or copy a shop's stock to the bag.
- **Abilities / Masters**: learn or replace abilities, clear abilities or the Skill Note, assign a
  master and teach its lesson abilities.
- **Party**: levels, party membership, heal HP/AP, refill AP, max zenny and unlock dragon genes.
- **Battle**: live party/enemy slots, enemy HP clamping, all-enemies-to-1-HP and restore actions.
- **Actors**: active area actors (NPCs and interactive objects) with flags, mode, sprite sheet,
  position, script/callback/message IDs; warp the party to an actor, bring an actor to the party,
  trigger an actor interaction, or hide/show it.
- **Sprites**: party and active field sprite sheets; cycle sheet page, row, CLUT/palette, 8-bit
  mode, mirror and facing to find the right sprite quickly.
- **Flags**: scenario, scene-event, search-spot, chest and game flag bits are individually
  inspectable and settable. Convenience actions reset the current scenario step, open/clear all
  chests, and mark/clear all search spots.
- **Assets**: scanned disc area archives (`BIN/WORLDxx/AREAyyy.EMI`) with size, TOC entry count and
  enemy-record count; warp directly to the archive's area.
- **Diagnostics**: runtime mode/request, current area and map size, active actor count, party size,
  encounter steps, camera and scroll target, scenario progress, and disc serial/description.
  **Teleport into world room** enters the walkable Dev Room world map described below.
- **Mods**: all rows contributed by registered extensions, alongside rows extensions place directly
  in any other tab.

## Dev Room world map

The Diagnostics tab can teleport into a physical, walkable Dev Room world map in unused retail area
slot 190. Its placeholder bundle is filled at runtime with a compact plus-shaped den: warm stone
rooms, darker slate corridors and muted stone wall borders around the center. The party spawns on
the pale cream pad at the hub center, and ordinary field movement, the menu and battle transitions
work there.

Each arm leads to a hall (north, east, south or west) for orientation. To get back, walk off the
pale cream hub pad and step back onto it; the Dev Room returns the party to the exact area and
position saved on entry. **Return to previous area** in the Diagnostics tab does the same thing from
the overlay.

## Code map

| File                            | Responsibility                                                                                         |
| ------------------------------- | ------------------------------------------------------------------------------------------------------ |
| `src/api/runtime/dev_room.h`    | Fixed-layout `runtime::DevRoom` ABI and native extension registration API                              |
| `src/game/dev_room.cpp`         | Service catalog, pending-action queue, direct state edits, actor/flag/asset diagnostics and frame tick |
| `src/game/dev_room_catalog.inc` | Static area, scripted encounter, master and shop names                                                 |
| `src/game/inventory_edit.*`     | Shared inventory record query/write helper used by both mod records and the Dev Room                   |
| `src/game/record_name.h`        | Shared 12-byte retail name decoder                                                                     |
| `src/ui/screens/dev_room.h`     | Overlay state, rows, selection and public UI entry points                                              |
| `src/ui/screens/dev_room.cpp`   | Input, search, tab rows/actions, map/hall drawing and overlay mode integration                         |
| `docs/dev-room.md`              | Player/developer behavior, code map and extension lifecycle rules                                      |

The service runtime state is grouped in `DevRoomRuntime` (queued action plus world-room phase), with
separate helpers for catalog loading, field placement and state edits. Queued field/battle changes
run once from `DevRoomTick` on the frame loop; immediate save/battle edits run while the overlay is
open. Add new tabs by extending `runtime::DevRoom`, `DevRoomTab`, and the
`RefreshRows`/`RefreshSelection`/`ExecuteAction` switch groups in the UI.

## Extending the Dev Room

The overlay is catalog-driven through `runtime::DevRoom` in `src/api/runtime/dev_room.h`. Mods that
are compiled into the game module (or native code linked against the runtime API) can register
additional searchable rows and optional actions:

```cpp
#include "runtime/dev_room.h"

runtime::DevRoomExtension extension{};
extension.name = "my_mod";
extension.context = &my_state;
extension.count = [](void* ctx) { return static_cast<MyState*>(ctx)->Rows().size(); };
extension.record = [](void* ctx, int index, runtime::DevRoomExtensionRecord& out)
{
    auto& row = static_cast<MyState*>(ctx)->Rows()[index];
    out = {};
    out.id = row.id.c_str();
    out.tab = static_cast<int>(runtime::DevRoomTab::Extensions); // or any existing tab
    out.label = row.label.c_str();
    out.summary = row.summary.c_str();
    out.detail = row.detail.c_str();
    out.action_label = row.action.c_str(); // optional
    out.context = ctx;
    out.invoke = &MyInvoke;                // optional; fills result text
    return true;
};
runtime::DevRoomRegisterExtension(&extension);
```

Rules and lifecycle:

- Register once during module/mod setup; call `runtime::DevRoomUnregisterExtension(&extension)`
  before unloading code or strings. `DevRoomRegisterExtension` replaces a provider with the same
  name; `DevRoomClearExtensions` is also called on session reset so stale callbacks cannot survive a
  reload.
- Strings are borrowed and must stay valid while registered. Provider and record counts are
  unbounded; the overlay samples every registered provider and record.
- `tab` is a `runtime::DevRoomTab` value. Rows targeted at the **Mods** tab (`Extensions`) appear
  there with the provider name prefix and are also listed in that tab's overview.
- `invoke` runs synchronously while the overlay is open. Return `true` on success and optionally
  write a short result line; state-edit rows refresh automatically. Reuse existing `DevRoom`
  functions or game state directly; do not start modal loops from the callback. Physical stations
  use the companion world-extension table:

```cpp
runtime::DevRoomWorldExtension world{};
world.name = "my_mod_world";
world.context = &my_state;
world.count = [](void* ctx) { return static_cast<MyState*>(ctx)->Stations().size(); };
world.station = [](void* ctx, int index, runtime::DevRoomWorldStation& out)
{
    auto& row = static_cast<MyState*>(ctx)->Stations()[index];
    out = {};
    out.id = row.id.c_str();
    out.room = row.room; // 0 Control, 1 World, 2 Bestiary, 3 Inventory, 4 Training
    out.x = row.x;       // 0..99 across, 0..79 down
    out.y = row.y;
    out.label = row.label.c_str();
    out.detail = row.detail.c_str();
    out.context = ctx;
    out.invoke = &MyStationInvoke; // optional; fills result text
    return true;
};
runtime::DevRoomRegisterWorldExtension(&world);
```

World station callbacks run when the party steps onto the cell, once per visit or on a rising edge
after leaving the cell. Without `invoke`, the matching Dev Room hall opens; with it, the callback
runs directly and an optional result string is logged. Call
`runtime::DevRoomUnregisterWorldExtension(&world)` before unloading code or strings.

- The screen shell is intentionally independent of decomp headers. UI code calls only the
  `runtime::DevRoom` table, so mods can contribute new entities without linking decomp internals.
