# Dev Room

The Dev Room includes the Dark Chrysm Lab in Area 190 and the Workbench overlay. Both affect live
game state. Use a disposable save. The Dev Room never saves automatically.

Enable `gameplay.developer_mode` and enter from safe idle gameplay. The Workbench respects the
Vanilla and Hardcore assist locks.

- In Developer settings, choose **Enter Dev Room** to visit the lab or **Leave Dev Room** to return.
- Choose **Open Dev Room Workbench** or press **F10** to use the overlay from the field or main
  menu.
- In the hall, press **Alt+1** through **Alt+9** to jump to a station.
- In the console, use `devroom` to enter, `devroom menu` to open the Workbench and `devroom exit` to
  return. Use `devroom hall` to return to the hub, `devroom hall <0..4>` to select a Workbench hall
  or `devroom room <id>` to visit a built-in or registered content room.

The header always shows `DEV ROOM - live save edits. Use a disposable save.`

## Balio and Sunder

In the Sanctuary, talk to the **Dummy Arena** steward beside the crossed swords at (55, 41). Choose
**Balio & Sunder: Reverse Story**. The same fight opens from **F10 > Control Room > Battle** or the
BOSS station.

This version of encounter 13 gives the party level 99 and unlocks all Dragon Genes for the session.
Party members keep at least 1 HP and full AP. Balio and Sunder take damage and refill to 30,000 HP
each round. Choose **Esc** on the battle wheel or press **F10** during the fight to restore the
Sanctuary, party and position. The story encounter keeps its original rules.

Use `devroom stage revenge` for manual control or `devroom spell 91 Leader revenge loop` to repeat
Flare. Both commands require the Sanctuary. Use `devroom return` to end a scripted session.

## Sandbox

Open **F10 > Control Room > Sandbox** from the lab or an idle field. Pick a scene or character and
choose **Stage on disc**. Open F10 again for **Live session**. Use **Return to bookmark** before
starting another take. The bookmark holds a machine snapshot in memory, including the field, party,
battle overlays, video and sound state. Return restores the room and position, flushes host audio
and clears rewind history. Battle results also trigger return. Save files and mod settings are
outside this snapshot. Use a disposable save and avoid saving during a take.

Use **Bestiary Hall > Bosses** to stage scripted fights in their home areas. Encounters include
Stallion (24), Dragon Zombie (32), Gaist and both torches (35), Angler (36), Sample 9 (47) and Myria
(55). Advance any opening dialogue normally. **Enemies** lists disc records and offers **Use for
ability tests** when the enemy belongs to a formation. The whole formation enters battle. Use
**Training Hall > Abilities** to choose an action, caster and arena. Left and right cycle choices.
Changing the arena switches back to scripted encounters.

| Console command                  | Action                                                                  |
| -------------------------------- | ----------------------------------------------------------------------- |
| `devroom stage ship`             | Visit the Black Ship. Substitute any key below.                         |
| `devroom stage Nina-adult`       | Load a party member and their field art at the farm.                    |
| `devroom boss 35`                | Fight Gaist as adult Ryu.                                               |
| `devroom formation 3 0`          | Stage Cedar Woods formation 0.                                          |
| `devroom spell 91 Adult 47 loop` | Repeat Flare against Sample 9.                                          |
| `devroom spell 93 Enemy 47`      | Have the first enemy cast Inferno.                                      |
| `devroom spell 0 Momo 3:0`       | Use a physical attack against a field formation.                        |
| `devroom aura 5 Leader 47`       | Apply Poison to the first enemy.                                        |
| `devroom refill`                 | Refill the current battle's HP and AP.                                  |
| `devroom compare`                | Switch to the Vanilla scene preset or back to the saved video settings. |
| `devroom capture forge`          | Save a pair and setup files under `screenshots/forge`.                  |
| `devroom return`                 | Restore the bookmark.                                                   |

The spell syntax is `devroom spell <id> [caster] [encounter] [loop]`. The console defaults to
`Leader` and encounter 47. Substitute `area:formation` for the encounter to use a retail group. The
action list covers attack 0 and the named ability records through 227. Empty disc records stay
reserved. Stomp (1) requires `Enemy`, Accession (151) requires `Ryu` or `Adult` and a single cast,
and Restore Form (217) requires `Whelp`. Loops use a single action per round and raise preview HP
limits to survive ordinary damage. Scripted events and lethal effects can end a take.

- Field keys include `mine`, `chrysm`, `deis`, `zublo`, `ship`, `sea`, `farm`, `cedar` and `camp`.
  Use `hall`, `gaist` or `sample9` for fights and `shop` or `menu` for transitions.
- Character keys include `Ryu`, `Adult`, `Nina`, `Nina-adult`, `Garr`, `Teepo`, `Rei`, `Momo`,
  `Peco` and `Whelp`. These also work as caster names. `Leader` keeps the current party.
- Dragon keys include `kaiser`, `trygon`, `wildfire`, `tiamat`, `myrmidon`, `mammoth` and `pygmy`.
  Each starts Accession with a disc gene recipe against Sample 9.

The Sandbox also lists display settings for lighting, shadows, water, weather, battle reveal,
viewport (4:3 through 32:9) and UI font. The session view samples frame and draw time, batches,
triangles and enabled sprite packs. Toggling a sprite extension affects its entire asset pack.
Manage packs containing scripts or native code through Mods. The comparison uses 2D HD+ when
starting from the Vanilla scene preset. Only a separate `--vanilla` run tests process parity.

### Replaying a take

Capture writes `vanilla.png` and `enhanced.png` at 1280x720 on one game tick. Reusing an output name
replaces the previous files. The Workbench uses the name `devroom`. The two TOML files serve
different purposes.

- `setup.toml` contains a single simulator preview key in the format used by `tools/preview.py` or a
  menu request. The comments preserve the full command and delay. A single key can replay only the
  base effect, encounter, room or area.
- `suite.toml` is a `tools/simulate.py` smoke case. Run with
  `--suite-file suite.toml --suite devroom` and `--snapshot` pointing to a compatible field
  snapshot. It uses the supported area, battle group, learned magic or menu fields. The suite cannot
  inject a specific battle turn.

For the full sequence, start with the same game build, disc, field snapshot, settings, packs and
input. Use a separate setup file containing `preview_area = 190` to enter the hub. For example,

```sh
bof3-enhanced --disc "$BOF3_DISC" --offscreen --mute --renderer vulkan --fast-cd-load \
  --load-snapshot field.b3s --sim-setup room.toml --set gameplay.developer_mode=true \
  --set video.scene_preset=hd2d_plus --frames 5000 \
  --ui-open "dev_room.stage ship@450|spell 91 Adult 47 loop@530"
```

The delay after `@` counts VBlanks from a successful start. Each timed take captures and restores
before the next one starts. Outputs use `devroom`, `devroom-1` and so on. Omit the delay for a
single live take with ordinary `--shot` frame selection. This route needs the offscreen UI pass. A
headless run can still use the simulator keys directly.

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

| Sign    | Station                      | Position | Workbench tab | Direct destinations          |
| ------- | ---------------------------- | -------- | ------------- | ---------------------------- |
| Monitor | Stress/Benchmark Console     | (50, 36) | Diagnostics   | Observatory                  |
| GATE    | Area Warp Gate               | (50, 20) | Areas         | Retail Area Preview          |
| BOSS    | Boss & Dummy Arena           | (75, 40) | Bosses        | Reverse Story, Coliseum      |
| ITEM    | Item & Shop Vault            | (25, 40) | Items         | Armory                       |
| GENE    | Character & Dragon Chamber   | (50, 61) | Party         | Dragon Dojo                  |
| VFX     | Lighting/VFX Calibration Bay | (25, 20) | Abilities     | Visual & Weather Stage       |
| Audio   | Audio Lab                    | (75, 20) | Diagnostics   | Audio Studio, music controls |
| Flags   | Scenario Lab                 | (75, 61) | Flags         | Scenario and chest flags     |
| Mods    | Modder Wing                  | (25, 61) | Extensions    | Registered extensions        |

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
