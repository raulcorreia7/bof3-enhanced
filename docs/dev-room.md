# Dev Room

The Dev Room (Developer Sanctuary) is a developer-mode-only physical sanctuary and optional
workbench built into Enhanced. It drives live game state and retail area data, so every action
affects the current save immediately. Use a disposable save; the Dev Room never writes a save by
itself.

It is available when `gameplay.developer_mode` is enabled; assist locks do not hide it. Enter it
only from safe idle gameplay via:

- Developer settings -> **Enter Dev Room** (warps directly into the physical Sanctuary Plaza; shows
  **Leave Dev Room** while inside)
- Developer settings -> **Open Dev Room Workbench** (opens the optional overlay without warping)
- `F9` from the field or main menu (opens the optional workbench overlay)
- Console command `devroom` (warps into the hall; `devroom menu` opens the workbench, `devroom exit`
  returns, `devroom hall` returns to the Grand Hall from a content room, `devroom hall <0..4>` jumps
  straight to a workbench hall, `devroom room <id>` enters a built-in or registered content room)

The header always shows `DEV ROOM - live save edits. Use a disposable save.`

## Menu-only safe entry and zero random encounters

There is no world-map entrance tile injection. Entry into Area 190 is strictly menu/console-gated
and verified by `CanSafelyEnterDevRoomFromField()`, which refuses entry whenever the party is not in
safe idle field gameplay (title/attract demo, credits/ending, title intro or end-game save areas,
active cutscenes/scripts, menu/scroll locks, walk transitions, active scene events, or pending area
requests). `GuardUnauthorizedDevRoomEntry()` blocks any unauthorized Area 190 load or request, and
`DevRoomTick()` clamps `g_EncounterSteps = 0` every tick inside Area 190 so walking in the Sanctuary
never triggers random encounters.

## Physical Sanctuary and talking characters

The physical 100x80 Sanctuary (unused retail area slot 190) is a connected 3x3 grand hall loop with
zero dead ends, plus 12 walk-in content rooms. Walking across floor pads does not auto-open the
full-screen Workbench menu; instead, talk to the visible in-world characters standing in each room
(press Confirm when nearby) to fight bosses and enemy formations in-arena, heal, swap loadouts,
grant items, cycle BGM, or adjust Dragon Tier. The Workbench remains optional via `F9` or explicit
character choices.

The party spawns on the pale return pad in **Sanctuary Plaza**; stepping off it and back on (or
talking to Guide Bunyan, or pressing `R` from any room) safely returns to the exact saved retail
area, position, facing, and prior `last_area_id` context.

### Explicit state machine

All Dev Room navigation flows through `bof3::detail::Fsm` using `runtime::DevRoomPhase`:

- `Inactive`: party is in normal retail play outside area 190.
- `GrandHall`: party is inside the 3x3 Sanctuary Plaza (`active_room_id = 0`).
- `SubRoom`: party is inside a walk-in content room (`active_room_id > 0`) with a bookmarked
  `return_wing`, `return_position`, and `return_facing`.
- `BattlePreview`: in-arena battle launched from the Grand Hall or a SubRoom with zero area warp;
  when battle ends, the party returns automatically to the exact bookmarked room and position.
- `Transitioning`: transient guard phase enforcing that every state change passes validation.

### Walk-in content rooms and in-arena challengers

Each Grand Hall doorway leads into a self-contained 40x32 content room with visible characters and a
guaranteed **Return Doorway** at `(50, 53)` back to the Grand Hall:

| ID  | Wing           | Content Room                    | Visible Characters & Focus                                        |
| --- | -------------- | ------------------------------- | ----------------------------------------------------------------- |
| 1   | Bestiary Hall  | **Story Boss Coliseum**         | 4 challengers: Early, Mid-Game, Tower & Sea bosses + Arena Nurse  |
| 2   | Training Hall  | **Endgame & Superboss Sanctum** | 4 challengers: Guardians, Lab/Beast, Final bosses + Trialmaster   |
| 3   | Inventory Hall | **Armory & Shops**              | Recruiter Rei (loadouts), Armorer (all gear), Master Tutor        |
| 4   | Control Room   | **Sprite & Animation Gallery**  | Stage Director: sprite sheets, actors, HFR & PBR diagnostics      |
| 5   | Visual Lab     | **Visual & Weather Stage**      | Stage Director, lighting, bloom, aspect ratios and weather        |
| 6   | Audio Lab      | **Audio & Reverb Studio**       | Sound Engineer: live BGM track cycle/stop, SPU reverb & StudioHd  |
| 7   | Scenario Lab   | **Localization & UI Lab**       | Scribe: text flags, fonts, Dragon Tier & locale reload            |
| 8   | Modder Wing    | **Modder Sandbox**              | Mod Steward: custom room & station registry sandbox               |
| 9   | World Hall     | **Retail Area Preview**         | Cartographer: optional retail map warp with saved return bookmark |
| 10  | Bestiary Hall  | **Enemy Menagerie**             | 4 handlers: Early, Mid, Late, and Rare formations in-arena        |
| 11  | Training Hall  | **Master & Dragon Gene Dojo**   | Dragon Master, lessons, abilities and dragon forms                |
| 12  | Visual Lab     | **Dark Lab**                    | Lab Technician, sprite colors, camera and disc assets             |

### Visit the Dark Lab

Take the second doorway in the Visual Lab at `(30, 15)`, next to the Visual & Weather Stage. From
inside the Sanctuary, you can also enter `devroom room 12` in the console.

Follow the blue rails onto the steel floor. With the Diorama scene selected, walk between the two
blue lights and rotate the camera to check the light on the grating and the shadows at the party's
feet. The room uses floor panels, rails and lamps from Myria Station on your mounted disc. It stays
in the Sanctuary, so the story events at Myria Station never run. Talk to the Lab Technician to
check the camera or visit the Sprite Gallery or Visual & Weather Stage. The south doorway at
`(50, 53)` returns you to the Grand Hall.

### Custom rooms and stations

Use the native C++ hooks to register custom rooms and stations.

- `runtime::DevRoomRegisterCustomRoom` / `DevRoomUnregisterCustomRoom` (IDs `>= 100`)
- `runtime::DevRoomRegisterStation` / `DevRoomUnregisterStation` (targeting Grand Hall `0` or any
  built-in/custom content room; negative `(x, y)` coordinates auto-slot cleanly)
- `runtime::DevRoomRegisterWorldExtension` (legacy physical stations; custom stations with `invoke`
  run their callback directly on step)

## Code map

| File                                      | Responsibility                                                                        |
| ----------------------------------------- | ------------------------------------------------------------------------------------- |
| `src/sdk/runtime/dev_room.h`              | Fixed-layout `runtime::DevRoom` ABI, `DevRoomNpcAction`, and extension registration   |
| `src/games/bof3/dev/dev_room_layout.h`    | Pure-C++ geometry constants, entry-gate predicate, `Fsm`, and `std::span` accessors   |
| `src/games/bof3/dev/dev_room_layout.cpp`  | Static room/doorway/station/NPC/loadout tables, lookups, and `Fsm` method definitions |
| `src/games/bof3/dev/sanctuary_terrain.h`  | Disc tiles, room floor plans, raised surfaces and walkable paths                      |
| `src/games/bof3/dev/dev_room_internal.h`  | Private cross-TU declarations shared by the Dev Room game TUs                         |
| `src/games/bof3/dev/dev_room.cpp`         | Runtime lifecycle, safe entry/unauthorized guards, battle launch, NPC choices, tick   |
| `src/games/bof3/dev/dev_room_world.cpp`   | Area 190 map painting, NPC actor spawning/facing, doorways, bounds, and HUD snapshots |
| `src/games/bof3/dev/dev_room_catalog.cpp` | Disc catalog scan, area/enemy/item/shop/master queries, loadouts, and party edits     |
| `src/games/bof3/dev/data_dev_room.inc`    | Static area, scripted encounter, master, and shop names                               |
| `src/engine/ui/screens/dev_room.{h,cpp}`  | NPC dialog UI, optional Workbench overlay, search, and tab actions                    |
| `tests/game/dev_room_layout_test.cpp`     | Layout, doorway, NPC, safe entry gate, and FSM unit tests                             |
