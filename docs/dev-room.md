# Dev Room

The Dev Room includes the Dark Chrysm Lab in Area 190 and the Workbench overlay. Both affect live
game state. Use a disposable save. The Dev Room never saves automatically.

Enable `gameplay.developer_mode` and enter from safe idle gameplay. Assist locks do not hide the Dev
Room.

- In Developer settings, choose **Enter Dev Room** to visit the lab or **Leave Dev Room** to return.
- Choose **Open Dev Room Workbench** or press **F9** to use the overlay from the field or main menu.
- In the console, use `devroom` to enter, `devroom menu` to open the Workbench and `devroom exit` to
  return. Use `devroom hall` to return to the hub, `devroom hall <0..4>` to select a Workbench hall
  or `devroom room <id>` to visit a built-in or registered content room.

The header always shows `DEV ROOM - live save edits. Use a disposable save.`

## Menu-only safe entry and zero random encounters

There is no world-map entrance tile injection. Entry into Area 190 is strictly menu/console-gated
and verified by `CanSafelyEnterDevRoomFromField()`, which refuses entry whenever the party is not in
safe idle field gameplay (title/attract demo, credits/ending, title intro or end-game save areas,
active cutscenes/scripts, menu/scroll locks, walk transitions, active scene events, or pending area
requests). `GuardUnauthorizedDevRoomEntry()` blocks any unauthorized Area 190 load or request, and
`DevRoomTick()` clamps `g_EncounterSteps = 0` every tick inside Area 190 so walking in the Sanctuary
never triggers random encounters.

## Dark Chrysm Lab

Follow the cyan and violet conduits from the reactor to a station. Stand on the pad in front of its
sign and press **Confirm**. Choose **Open workbench** for the listed tab, or pick a shortcut. The
same button lets you talk to a guide or inspect a book or exhibit.

| Sign    | Station                      | Position | Workbench tab | Direct destinations         |
| ------- | ---------------------------- | -------- | ------------- | --------------------------- |
| Monitor | Stress/Benchmark Console     | (50, 36) | Diagnostics   | Observatory                 |
| GATE    | Area Warp Gate               | (50, 20) | Areas         | Retail Area Preview         |
| BOSS    | Boss Arena Pod               | (75, 40) | Bosses        | Coliseum, Superboss Sanctum |
| ITEM    | Item & Shop Vault            | (25, 40) | Items         | Armory                      |
| GENE    | Character & Dragon Chamber   | (50, 61) | Party         | Dragon Dojo                 |
| VFX     | Lighting/VFX Calibration Bay | (25, 20) | Abilities     | Visual & Weather Stage      |

Choose **Cycle lamp banks** at the monitor or VFX pad to compare amber lamps, chrysm pylons and
vessels, then all fixtures together. The consoles and reactor stay on. With modern lighting and
Radiance Cascades enabled, the glass and reactor feed colored light into the room. Modern shadows
use up to three nearby mounts of different colors. Look at the party's feet on the engraved dial.

At VFX, **Toggle chrysm pulse** switches between expanding rings at the pad and drifting motes over
the hub. Leaving the room resets these tests. They leave display preferences unchanged.

To return to the field, step off the reactor and back onto its central seal, talk to the Sanctuary
Guide or press **R**.

### Explicit state machine

All Dev Room navigation flows through `bof3::detail::Fsm` using `runtime::DevRoomPhase`:

- `Inactive`: party is in normal retail play outside area 190.
- `GrandHall`: party is inside the Dark Chrysm Lab hub (`active_room_id = 0`).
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
| 1   | Bestiary Hall  | **Story Boss Coliseum**         | Three challengers, the Arena Nurse and four McNeil spirits        |
| 2   | Training Hall  | **Endgame & Superboss Sanctum** | Dragon Trialmaster, challenge books, Huge Slug and Shroom         |
| 3   | Inventory Hall | **Armory & Shops**              | Recruiter Rei (loadouts), Armorer (all gear), Master Tutor        |
| 4   | Control Room   | **Sprite & Animation Gallery**  | Stage Director: sprite sheets, actors, HFR & PBR diagnostics      |
| 5   | Visual Lab     | **Visual & Weather Stage**      | Stage Director, lighting, bloom, aspect ratios and weather        |
| 6   | Audio Lab      | **Audio & Reverb Studio**       | Sound Engineer: live BGM track cycle/stop, SPU reverb & StudioHd  |
| 7   | Scenario Lab   | **Localization & UI Lab**       | Scribe: text flags, fonts, Dragon Tier & locale reload            |
| 8   | Modder Wing    | **Modder Sandbox**              | Mod Steward: custom room & station registry sandbox               |
| 9   | World Hall     | **Retail Area Preview**         | Cartographer: optional retail map warp with saved return bookmark |
| 10  | Bestiary Hall  | **Enemy Menagerie**             | Field guides, a handler and four creature exhibits                |
| 11  | Training Hall  | **Master & Dragon Gene Dojo**   | Dragon Master, lessons, abilities and dragon forms                |
| 12  | Visual Lab     | **Dark Lab**                    | Lab Technician, sprite colors, camera and disc assets             |

### Visit the exhibits

In the Story Boss Coliseum, Endgame Sanctum or Enemy Menagerie, follow the central aisle to the
tablets beside the chamber doors. Each tablet names the creature inside. Stand on the star in the
chamber and press **Confirm** to inspect its stats, drops and resistances or start a fight.

The books in the Sanctum and Menagerie list more encounters. Select a guide or a book to see the
choices. The Workbench's Bosses tab has the full list of story fights.

In the Gaist duel (Bosses entry 35), the two tripods are battle targets. The Cliff forge supplies
their flames. The hidden torch actors keep their target slots.

### Visit the Dark Lab observatory

Take the Visual Lab doorway at `(30, 15)` or enter `devroom room 12`. The observatory uses the Myria
Station grating from the mounted disc while staying in Area 190. Its room ID and `dark_lab` slug are
unchanged.

Rotate the camera over the service shafts to compare the amber pool lights with the cyan pylons. The
polished panels use painted reflections. The glass, conduits and central seals also supply light to
presets with Radiance Cascades. The drifting motes share the weather stage's field actor slot. Talk
to the Lab Technician to check the camera or visit the Sprite Gallery or Visual & Weather Stage. The
south doorway at `(50, 53)` returns to the hub.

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
| `src/games/bof3/dev/sanctuary_terrain.*`  | Tile descriptors, floor plans, raised fixtures, walkable paths and service shafts     |
| `src/games/bof3/dev/dark_lab.h`           | Indexed glass, station stencils, reactor dials, reflections and emitter coordinates   |
| `src/games/bof3/dev/dev_room_internal.h`  | Private cross-TU declarations shared by the Dev Room game TUs                         |
| `src/games/bof3/dev/dev_room.cpp`         | Runtime lifecycle, safe entry/unauthorized guards, battle launch, NPC choices, tick   |
| `src/games/bof3/dev/dev_room_world.cpp`   | Area 190 map painting, NPC actor spawning/facing, doorways, bounds, and HUD snapshots |
| `src/games/bof3/dev/dev_room_catalog.cpp` | Disc catalog scan, area/enemy/item/shop/master queries, loadouts, and party edits     |
| `src/games/bof3/dev/data_dev_room.inc`    | Static area, scripted encounter, master, and shop names                               |
| `src/engine/ui/screens/dev_room.{h,cpp}`  | NPC dialog UI, optional Workbench overlay, search, and tab actions                    |
| `tests/game/dev_room_layout_test.cpp`     | Layout, doorway, NPC, safe entry gate, and FSM unit tests                             |
