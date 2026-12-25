#pragma once

#include "runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace bof3::detail
{

using Phase = runtime::DevRoomPhase;

// The unused retail area 190 slot provides a 100x80 placeholder map bundle.
inline constexpr int kAreaID = 190;
inline constexpr int kMapWidth = 100;
inline constexpr int kMapHeight = 80;
inline constexpr int kGrandHallID = runtime::kDevRoomGrandHallID;
inline constexpr int kCustomRoomIDBase = runtime::kDevRoomCustomIDBase;
inline constexpr int kBuiltInWingCount = 9;
inline constexpr int kMaxRoomStations = 4;

inline constexpr int kHubX = 50;
inline constexpr int kHubY = 40;
inline constexpr int kPadX0 = 48;
inline constexpr int kPadX1 = 53;
inline constexpr int kPadY0 = 39;
inline constexpr int kPadY1 = 42;
inline constexpr int kStationPadHalfExtent = 1; // 3x3 walkable pad around each station anchor.

// Shared walkable geometry for every specialized walk-in content room.
inline constexpr int kSubRoomX0 = 30;
inline constexpr int kSubRoomY0 = 24;
inline constexpr int kSubRoomX1 = 70;
inline constexpr int kSubRoomY1 = 56;
inline constexpr int kSubRoomSpawnX = 50;
inline constexpr int kSubRoomSpawnY = 50;
inline constexpr int kSubRoomReturnX = 50;
inline constexpr int kSubRoomReturnY = 53;
inline constexpr std::uint8_t kFacingNorth = 3U;
inline constexpr std::uint8_t kFacingSouth = 1U;
inline constexpr std::uint8_t kFacingEast = 0U;
inline constexpr std::uint8_t kFacingWest = 2U;

inline constexpr std::uint16_t kTileWall = 1;
inline constexpr std::uint16_t kTileCorridor = 2;
inline constexpr std::uint16_t kTilePad = 3;
inline constexpr std::uint16_t kTileStation = 4;
inline constexpr std::uint16_t kTileWingBase = 5;
inline constexpr std::uint16_t kTileWingMax = 13;
inline constexpr std::uint16_t kTileDoorway = 14;
inline constexpr std::uint16_t kTileReturnDoorway = 15;
inline constexpr std::uint16_t kTileSubRoomFloor = 16;
inline constexpr std::uint16_t kTileCarpet = 17;
inline constexpr std::uint16_t kTileWalkway = 18;
inline constexpr std::uint16_t kTileColumn = 19;
inline constexpr std::uint16_t kTileArena = 20;
inline constexpr std::uint16_t kTileMaxUsed = kTileArena;
inline constexpr std::uint16_t kTileFloor = kTileWingBase; // Hub floor tile.

// Stable built-in specialized content room identifiers.
inline constexpr int kRoomCombatLab = 1;
inline constexpr int kRoomSpellVfxLab = 2;
inline constexpr int kRoomPartyArmoryLab = 3;
inline constexpr int kRoomSpriteGallery = 4;
inline constexpr int kRoomRenderCameraLab = 5;
inline constexpr int kRoomAudioReverbLab = 6;
inline constexpr int kRoomLocalizationUILab = 7;
inline constexpr int kRoomModderSandbox = 8;
inline constexpr int kRoomRetailPreview = 9;

struct GridPoint
{
    int x = 0;
    int y = 0;

    [[nodiscard]] constexpr bool operator==(const GridPoint& other) const noexcept = default;
};

struct RoomRect
{
    int x0;
    int y0;
    int x1;
    int y1;
    std::uint16_t tile;
    int wing_index; // 0..8 for named wings, -1 for corridors.
    const char* name;
    std::uint32_t minimap_rgba;
};

struct StationSpec
{
    const char* id;
    int room;
    int x;
    int y;
    const char* label;
    const char* detail;
    std::uint32_t accent_rgba;
};

struct DoorwaySpec
{
    int target_room_id;
    int home_wing;
    GridPoint pos;
    GridPoint return_pos;
    std::uint8_t return_facing;
    const char* label;
    std::uint32_t accent_rgba;
    bool is_retail_preview;
};

struct RoomStationSpec
{
    const char* id;
    int x;
    int y;
    int workbench_room;
    int default_tab;
    const char* label;
    const char* detail;
    std::uint32_t accent_rgba;
};

struct RoomSpec
{
    int id;
    const char* slug;
    const char* name;
    const char* subtitle;
    int home_wing;
    int workbench_room;
    int default_tab;
    std::uint32_t accent_rgba;
    std::uint32_t tile_color;
    bool is_retail_preview;
    std::array<RoomStationSpec, kMaxRoomStations> stations;
    int station_count;
};

// Named wing and content-room RGBA accent palette.
inline constexpr std::uint32_t kColorControlBlue = 0x4E89B8FFU;
inline constexpr std::uint32_t kColorControlAccent = 0x5FA8E0FFU;
inline constexpr std::uint32_t kColorWorldEmerald = 0x47A37DFFU;
inline constexpr std::uint32_t kColorWorldAccent = 0x58C79BFFU;
inline constexpr std::uint32_t kColorCombatRed = 0xC45B4BFFU;
inline constexpr std::uint32_t kColorCombatAccent = 0xE07463FFU;
inline constexpr std::uint32_t kColorArmoryAmber = 0xC99A3EFFU;
inline constexpr std::uint32_t kColorArmoryAccent = 0xE6B856FFU;
inline constexpr std::uint32_t kColorTrainingGreen = 0x67A857FFU;
inline constexpr std::uint32_t kColorTrainingAccent = 0x80C76DFFU;
inline constexpr std::uint32_t kColorVisualViolet = 0x8C6CC4FFU;
inline constexpr std::uint32_t kColorVisualAccent = 0xA98AE0FFU;
inline constexpr std::uint32_t kColorAudioTeal = 0x3FA5A5FFU;
inline constexpr std::uint32_t kColorAudioAccent = 0x54C4C4FFU;
inline constexpr std::uint32_t kColorScenarioOchre = 0xC77C43FFU;
inline constexpr std::uint32_t kColorScenarioAccent = 0xE0965EFFU;
inline constexpr std::uint32_t kColorModderCyan = 0x52B5D9FFU;
inline constexpr std::uint32_t kColorModderAccent = 0x6FD1F2FFU;
inline constexpr std::uint32_t kColorCorridorSlate = 0x535D6BFFU;
inline constexpr std::uint32_t kColorReturnBeacon = 0xE0EBF8FFU;

// Area 190 tile palette swatches (upper byte selects palette cell 0..15).
inline constexpr std::uint32_t kSwatchDoorway = 0x02800000U;
inline constexpr std::uint32_t kSwatchScenario = 0x03800000U;
inline constexpr std::uint32_t kSwatchCombat = 0x04800000U;
inline constexpr std::uint32_t kSwatchVisual = 0x05800000U;
inline constexpr std::uint32_t kSwatchCorridor = 0x06800000U;
inline constexpr std::uint32_t kSwatchWall = 0x07800000U;
inline constexpr std::uint32_t kSwatchAudio = 0x08800000U;
inline constexpr std::uint32_t kSwatchArmory = 0x09800000U;
inline constexpr std::uint32_t kSwatchWorld = 0x0A800000U;
inline constexpr std::uint32_t kSwatchTraining = 0x0B800000U;
inline constexpr std::uint32_t kSwatchStation = 0x0C800000U;
inline constexpr std::uint32_t kSwatchPad = 0x0D800000U;
inline constexpr std::uint32_t kSwatchControl = 0x0E800000U;
inline constexpr std::uint32_t kSwatchModder = 0x0F800000U;

// Connected 3x3 grand VR hall loop: central hub, four cardinal halls, and
// four corner labs linked by outer corridors so every wing is reachable with
// zero dead ends.
inline constexpr std::array<RoomRect, 17> kRooms = {{
    // Center hub and four cardinal halls.
    {42, 34, 58, 46, kTileWingBase + 0, 0, "Control Room", kColorControlBlue},
    {42, 14, 58, 26, kTileWingBase + 1, 1, "World Hall", kColorWorldEmerald},
    {66, 32, 84, 48, kTileWingBase + 2, 2, "Bestiary Hall", kColorCombatRed},
    {16, 32, 34, 48, kTileWingBase + 3, 3, "Inventory Hall", kColorArmoryAmber},
    {42, 54, 58, 68, kTileWingBase + 4, 4, "Training Hall", kColorTrainingGreen},
    // Four corner labs.
    {16, 14, 34, 26, kTileWingBase + 5, 5, "Visual Lab", kColorVisualViolet},
    {66, 14, 84, 26, kTileWingBase + 6, 6, "Audio Lab", kColorAudioTeal},
    {66, 54, 84, 68, kTileWingBase + 7, 7, "Scenario Lab", kColorScenarioOchre},
    {16, 54, 34, 68, kTileWingBase + 8, 8, "Modder Wing", kColorModderCyan},
    // Inner cross corridors from hub.
    {47, 26, 53, 34, kTileCorridor, -1, "North Corridor", kColorCorridorSlate},
    {58, 37, 66, 43, kTileCorridor, -1, "East Corridor", kColorCorridorSlate},
    {34, 37, 42, 43, kTileCorridor, -1, "West Corridor", kColorCorridorSlate},
    {47, 46, 53, 54, kTileCorridor, -1, "South Corridor", kColorCorridorSlate},
    // Outer ring corridors linking the corner labs.
    {34, 18, 42, 22, kTileCorridor, -1, "Northwest Corridor", kColorCorridorSlate},
    {58, 18, 66, 22, kTileCorridor, -1, "Northeast Corridor", kColorCorridorSlate},
    {22, 26, 28, 32, kTileCorridor, -1, "West Ring", kColorCorridorSlate},
    {72, 26, 78, 32, kTileCorridor, -1, "East Ring", kColorCorridorSlate},
}};

// South perimeter corridors completing the outer loop.
inline constexpr std::array<RoomRect, 4> kOuterSouthCorridors = {{
    {22, 48, 28, 54, kTileCorridor, -1, "Southwest Ring", kColorCorridorSlate},
    {72, 48, 78, 54, kTileCorridor, -1, "Southeast Ring", kColorCorridorSlate},
    {34, 59, 42, 63, kTileCorridor, -1, "Southwest Corridor", kColorCorridorSlate},
    {58, 59, 66, 63, kTileCorridor, -1, "Southeast Corridor", kColorCorridorSlate},
}};

// Nine generous 3x3 amber station pads mapping to the five workbench halls and
// four dedicated testing labs. `room` indexes the workbench room (0 Control,
// 1 World, 2 Bestiary, 3 Inventory, 4 Training).
inline constexpr std::array<StationSpec, 9> kBuiltInStations = {{
    {"control", 0, 50, 36, "Control Room", "Battle, actors, sprites, flags, and diagnostics.",
     kColorControlAccent},
    {"world", 1, 50, 20, "World Hall", "All 200 areas, encounters, assets, and mods.",
     kColorWorldAccent},
    {"bestiary", 2, 75, 40, "Bestiary Hall", "Scripted bosses and area enemy templates.",
     kColorCombatAccent},
    {"inventory", 3, 25, 40, "Inventory Hall", "Items, equipment, and shop stocks.",
     kColorArmoryAccent},
    {"training", 4, 50, 61, "Training Hall", "Abilities, masters, lessons, party, and genes.",
     kColorTrainingAccent},
    {"visual_lab", 0, 25, 20, "Visual Lab", "Sprites, camera, display diagnostics, and overlays.",
     kColorVisualAccent},
    {"audio_lab", 1, 75, 20, "Audio Lab", "BGM audition, diagnostics, and opening movie checks.",
     kColorAudioAccent},
    {"scenario_lab", 0, 75, 61, "Scenario Lab", "Scenario steps, chests, search spots, and flags.",
     kColorScenarioAccent},
    {"mod_wing", 1, 25, 61, "Modder Wing", "Luau and native extension rows and stations.",
     kColorModderAccent},
}};

// Walk-in doorway inside every Grand Hall wing, each strictly clear of the
// wing's 3x3 station pad, hub return pad, and modder pedestals. Stepping on a
// doorway transitions GrandHall -> Transitioning -> SubRoom.
inline constexpr std::array<DoorwaySpec, kBuiltInWingCount> kGrandHallDoorways = {{
    {kRoomSpriteGallery,
     0,
     {44, 40},
     {46, 40},
     kFacingEast,
     "Sprite Gallery",
     kColorControlBlue,
     false},
    {kRoomRetailPreview,
     1,
     {50, 15},
     {50, 17},
     kFacingSouth,
     "Retail Area Preview",
     kColorWorldEmerald,
     true},
    {kRoomCombatLab,
     2,
     {82, 40},
     {80, 40},
     kFacingWest,
     "Combat & Enemy Lab",
     kColorCombatRed,
     false},
    {kRoomPartyArmoryLab,
     3,
     {18, 40},
     {20, 40},
     kFacingEast,
     "Party & Armory Lab",
     kColorArmoryAmber,
     false},
    {kRoomSpellVfxLab,
     4,
     {50, 66},
     {50, 64},
     kFacingNorth,
     "Spell & VFX Showcase",
     kColorTrainingGreen,
     false},
    {kRoomRenderCameraLab,
     5,
     {25, 15},
     {25, 17},
     kFacingSouth,
     "Render & Camera Lab",
     kColorVisualViolet,
     false},
    {kRoomAudioReverbLab,
     6,
     {75, 15},
     {75, 17},
     kFacingSouth,
     "Audio & Reverb Studio",
     kColorAudioTeal,
     false},
    {kRoomLocalizationUILab,
     7,
     {75, 66},
     {75, 64},
     kFacingNorth,
     "Localization & UI Lab",
     kColorScenarioOchre,
     false},
    {kRoomModderSandbox,
     8,
     {17, 61},
     {19, 61},
     kFacingEast,
     "Modder Sandbox",
     kColorModderCyan,
     false},
}};

// Deterministic gallery pedestal slots inside the Southwest Modder Wing
// ({16, 54, 34, 68}). Extensions omitting (x, y) auto-slot here cleanly.
inline constexpr std::array<GridPoint, 8> kModderPedestalSlots = {{
    {19, 57},
    {23, 57},
    {27, 57},
    {31, 57},
    {19, 65},
    {23, 65},
    {27, 65},
    {31, 65},
}};

// Deterministic auto-slots inside any SubRoom (strictly clear of built-in
// room stations at y = 32, spawn at (50, 50), and return doorway at (50, 53)).
inline constexpr std::array<GridPoint, 8> kSubRoomCustomSlots = {{
    {36, 44},
    {44, 44},
    {56, 44},
    {64, 44},
    {36, 28},
    {44, 28},
    {56, 28},
    {64, 28},
}};

// Declarative table of all nine specialized walk-in content rooms.
inline constexpr std::array<RoomSpec, kBuiltInWingCount> kContentRooms = {{
    {kRoomCombatLab,
     "combat",
     "Combat & Enemy Lab",
     "Bosses, encounters, battle reveal & auto-return",
     2,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     kColorCombatRed,
     kSwatchCombat,
     false,
     {{
         {"combat_bosses", 38, 32, 2, static_cast<int>(runtime::DevRoomTab::Bosses),
          "Boss Encounters", "Launch scripted bosses with room auto-return", kColorCombatAccent},
         {"combat_enemies", 50, 32, 2, static_cast<int>(runtime::DevRoomTab::Enemies),
          "Enemy Catalog", "Inspect stats, drops, and formations", kColorCombatAccent},
         {"combat_live", 62, 32, 0, static_cast<int>(runtime::DevRoomTab::Battle),
          "Battle Controls", "Toggle battle reveal, HP, and party state", kColorCombatRed},
         {},
     }},
     3},
    {kRoomSpellVfxLab,
     "vfx",
     "Spell & VFX Showcase",
     "Abilities, spells, dragon forms & lighting FX",
     4,
     4,
     static_cast<int>(runtime::DevRoomTab::Abilities),
     kColorTrainingGreen,
     kSwatchTraining,
     false,
     {{
         {"vfx_abilities", 38, 32, 4, static_cast<int>(runtime::DevRoomTab::Abilities),
          "Spells & Skills", "Browse, learn, and equip abilities and breaths",
          kColorTrainingAccent},
         {"vfx_masters", 50, 32, 4, static_cast<int>(runtime::DevRoomTab::Masters),
          "Masters & Lessons", "Assign masters and grant skill lessons", kColorTrainingAccent},
         {"vfx_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "VFX Diagnostics", "Radiance Cascades, lighting & camera shake", kColorTrainingGreen},
         {},
     }},
     3},
    {kRoomPartyArmoryLab,
     "armory",
     "Party & Armory Lab",
     "Roster, dragon genes, stats, gear & shops",
     3,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     kColorArmoryAmber,
     kSwatchArmory,
     false,
     {{
         {"armory_party", 38, 32, 4, static_cast<int>(runtime::DevRoomTab::Party), "Party & Genes",
          "Swap party, edit levels, unlock dragon genes", kColorArmoryAccent},
         {"armory_items", 50, 32, 3, static_cast<int>(runtime::DevRoomTab::Items), "Items & Gear",
          "Grant or clear items, weapons, and armor", kColorArmoryAccent},
         {"armory_shops", 62, 32, 3, static_cast<int>(runtime::DevRoomTab::Shops), "Shop Stocks",
          "Inspect shop inventories and copy to bag", kColorArmoryAmber},
         {},
     }},
     3},
    {kRoomSpriteGallery,
     "sprites",
     "Sprite & Animation Gallery",
     "Party/NPC sheets, palettes, HFR & PBR maps",
     0,
     0,
     static_cast<int>(runtime::DevRoomTab::Sprites),
     kColorControlBlue,
     kSwatchControl,
     false,
     {{
         {"gallery_sprites", 38, 32, 0, static_cast<int>(runtime::DevRoomTab::Sprites),
          "Sprite Inspector", "Cycle sheet page, row, CLUT, mirror & facing", kColorControlAccent},
         {"gallery_actors", 50, 32, 0, static_cast<int>(runtime::DevRoomTab::Actors),
          "Actors & NPCs", "Inspect, hide, summon, and interact with actors", kColorControlAccent},
         {"gallery_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "HFR & PBR Info", "Motion smoothing and material diagnostics", kColorControlBlue},
         {},
     }},
     3},
    {kRoomRenderCameraLab,
     "render",
     "Render & Camera Lab",
     "HD-2D, bloom, daylight, aspect ratios & PGXP",
     5,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     kColorVisualViolet,
     kSwatchVisual,
     false,
     {{
         {"render_camera", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Camera & Display", "Inspect camera coordinates, angle & aspect", kColorVisualAccent},
         {"render_flags", 50, 32, 0, static_cast<int>(runtime::DevRoomTab::Flags),
          "World Occluders", "Toggle scene state and visual flags", kColorVisualAccent},
         {"render_sprites", 62, 32, 0, static_cast<int>(runtime::DevRoomTab::Sprites),
          "Sprite Shading", "Compare sheets, palettes & scalers", kColorVisualViolet},
         {},
     }},
     3},
    {kRoomAudioReverbLab,
     "audio",
     "Audio & Reverb Studio",
     "BGM/SFX audition, SPU reverb & StudioHd",
     6,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     kColorAudioTeal,
     kSwatchAudio,
     false,
     {{
         {"audio_bgm", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "BGM & SFX Deck", "Play, step, and stop BGM tracks live", kColorAudioAccent},
         {"audio_assets", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets),
          "Audio Archives", "Browse scanned disc area archives", kColorAudioAccent},
         {"audio_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Reverb Console", "Hardware vs StudioHd diagnostics", kColorAudioTeal},
         {},
     }},
     3},
    {kRoomLocalizationUILab,
     "ui",
     "Localization & UI Lab",
     "Text tables, game/pixel/modern fonts & skins",
     7,
     0,
     static_cast<int>(runtime::DevRoomTab::Flags),
     kColorScenarioOchre,
     kSwatchScenario,
     false,
     {{
         {"ui_flags", 38, 32, 0, static_cast<int>(runtime::DevRoomTab::Flags), "Text & Flags",
          "Inspect scenario text and puzzle flags", kColorScenarioAccent},
         {"ui_diag", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics), "Font & Skins",
          "Verify UI font, HUD scaling & locale reload", kColorScenarioAccent},
         {"ui_assets", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets), "Locale Assets",
          "Review area data and text resources", kColorScenarioOchre},
         {},
     }},
     3},
    {kRoomModderSandbox,
     "mods",
     "Modder Sandbox",
     "Data-driven custom rooms & station registry",
     8,
     1,
     static_cast<int>(runtime::DevRoomTab::Extensions),
     kColorModderCyan,
     kSwatchModder,
     false,
     {{
         {"mods_registry", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Extensions),
          "Extensions List", "Inspect registered mod rows & custom rooms", kColorModderAccent},
         {"mods_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Sandbox State", "Inspect FSM phase, room ID & runtime info", kColorModderCyan},
         {},
         {},
     }},
     2},
    {kRoomRetailPreview,
     "retail",
     "Retail Area Preview",
     "Optional warp to retail maps with auto-return",
     1,
     1,
     static_cast<int>(runtime::DevRoomTab::Areas),
     kColorWorldEmerald,
     kSwatchWorld,
     true,
     {{
         {"retail_areas", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Areas),
          "Retail Area Warp", "Warp to any of 200 areas (keeps return bookmark)",
          kColorWorldAccent},
         {"retail_battles", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Battles),
          "Local Formations", "Launch current area encounter formations", kColorWorldAccent},
         {"retail_assets", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets),
          "Area Archives", "Browse disc EMI archives and jump in", kColorWorldEmerald},
         {},
     }},
     3},
}};

// ---- Geometry and catalog lookup helpers -------------------------------------

[[nodiscard]] constexpr bool InRect(int x, int y, int x0, int y0, int x1, int y1) noexcept
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

[[nodiscard]] constexpr bool ReturnPadContains(int x, int y) noexcept
{
    return InRect(x, y, kPadX0, kPadY0, kPadX1, kPadY1);
}

[[nodiscard]] constexpr bool SubRoomContains(int x, int y) noexcept
{
    return InRect(x, y, kSubRoomX0, kSubRoomY0, kSubRoomX1, kSubRoomY1);
}

[[nodiscard]] constexpr bool SubRoomReturnDoorwayContains(int x, int y) noexcept
{
    return InRect(
        x, y, kSubRoomReturnX - kStationPadHalfExtent, kSubRoomReturnY - kStationPadHalfExtent,
        kSubRoomReturnX + kStationPadHalfExtent + 1, kSubRoomReturnY + kStationPadHalfExtent + 1);
}

[[nodiscard]] constexpr bool StationPadContains(const StationSpec& station, int x, int y) noexcept
{
    return InRect(x, y, station.x - kStationPadHalfExtent, station.y - kStationPadHalfExtent,
                  station.x + kStationPadHalfExtent + 1, station.y + kStationPadHalfExtent + 1);
}

[[nodiscard]] constexpr bool RoomStationPadContains(const RoomStationSpec& station, int x,
                                                    int y) noexcept
{
    return InRect(x, y, station.x - kStationPadHalfExtent, station.y - kStationPadHalfExtent,
                  station.x + kStationPadHalfExtent + 1, station.y + kStationPadHalfExtent + 1);
}

[[nodiscard]] constexpr bool DoorwayContains(const DoorwaySpec& doorway, int x, int y) noexcept
{
    return x == doorway.pos.x && y == doorway.pos.y;
}

[[nodiscard]] constexpr const RoomRect* RoomAt(int x, int y) noexcept
{
    for (const RoomRect& room : kRooms)
    {
        if (InRect(x, y, room.x0, room.y0, room.x1, room.y1))
        {
            return &room;
        }
    }
    for (const RoomRect& room : kOuterSouthCorridors)
    {
        if (InRect(x, y, room.x0, room.y0, room.x1, room.y1))
        {
            return &room;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const RoomSpec* FindRoomSpec(int room_id) noexcept
{
    for (const RoomSpec& spec : kContentRooms)
    {
        if (spec.id == room_id)
        {
            return &spec;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const DoorwaySpec* FindDoorwayForWing(int wing_index) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorways)
    {
        if (doorway.home_wing == wing_index)
        {
            return &doorway;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const DoorwaySpec* FindDoorwayForRoom(int room_id) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorways)
    {
        if (doorway.target_room_id == room_id)
        {
            return &doorway;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const DoorwaySpec* FindDoorwayAt(int x, int y) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorways)
    {
        if (DoorwayContains(doorway, x, y))
        {
            return &doorway;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr GridPoint ResolveModderSlot(int auto_index) noexcept
{
    const std::size_t idx =
        static_cast<std::size_t>(auto_index < 0 ? 0 : auto_index) % kModderPedestalSlots.size();
    return kModderPedestalSlots[idx];
}

[[nodiscard]] constexpr GridPoint ResolveSubRoomModderSlot(int auto_index) noexcept
{
    const std::size_t idx =
        static_cast<std::size_t>(auto_index < 0 ? 0 : auto_index) % kSubRoomCustomSlots.size();
    return kSubRoomCustomSlots[idx];
}

[[nodiscard]] constexpr bool IsValidCustomRoomID(int room_id) noexcept
{
    return room_id >= kCustomRoomIDBase;
}

[[nodiscard]] constexpr int BuiltInStationNear(int x, int y, int radius) noexcept
{
    for (std::size_t i = 0; i < kBuiltInStations.size(); ++i)
    {
        const StationSpec& st = kBuiltInStations[i];
        if (x >= st.x - radius && x <= st.x + radius && y >= st.y - radius && y <= st.y + radius)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

[[nodiscard]] constexpr const char* PhaseName(Phase phase) noexcept
{
    switch (phase)
    {
    case Phase::Inactive:
        return "Inactive";
    case Phase::GrandHall:
        return "Grand Hall";
    case Phase::SubRoom:
        return "SubRoom";
    case Phase::BattlePreview:
        return "Battle Preview";
    case Phase::Transitioning:
        return "Transitioning";
    }
    return "Unknown";
}

// ---- Explicit Dev Room state machine -----------------------------------------

struct Context
{
    int active_room_id = kGrandHallID;
    int target_room_id = kGrandHallID;
    int return_wing = -1;
    GridPoint return_position{kHubX, kHubY};
    std::uint8_t return_facing = kFacingEast;
    int return_field_area = -1;
    int return_field_x = 0;
    int return_field_y = 0;
    int return_field_z = 0;
    int saved_last_area_id = -1;
    int saved_last_x = 0;
    int saved_last_y = 0;
    std::uint8_t saved_last_cell_type = 0U;
    int battle_return_room_id = kGrandHallID;
    GridPoint battle_return_position{kHubX, kHubY};
    std::uint8_t battle_return_facing = kFacingEast;
    std::uint8_t return_field_facing = kFacingEast;
    bool return_pad_armed = false;
    int preview_area = -1;
};

struct Fsm
{
    Phase phase = Phase::Inactive;
    Phase next_phase = Phase::Inactive;
    Phase prev_phase = Phase::Inactive;
    Context ctx{};

    [[nodiscard]] constexpr bool IsInDevRoom() const noexcept
    {
        return phase == Phase::GrandHall || phase == Phase::SubRoom;
    }

    [[nodiscard]] constexpr bool CanTransitionTo(Phase target) const noexcept
    {
        if (phase == target)
        {
            return false;
        }
        switch (phase)
        {
        case Phase::Inactive:
        case Phase::GrandHall:
        case Phase::SubRoom:
        case Phase::BattlePreview:
            return target == Phase::Transitioning;
        case Phase::Transitioning:
            return target != Phase::Transitioning;
        }
        return false;
    }

    constexpr bool TransitionTo(Phase target) noexcept
    {
        if (!CanTransitionTo(target))
        {
            return false;
        }
        if (target == Phase::Transitioning)
        {
            prev_phase = phase;
            phase = Phase::Transitioning;
            return true;
        }
        phase = target;
        next_phase = target;
        return true;
    }

    constexpr void Reset() noexcept
    {
        phase = Phase::Inactive;
        next_phase = Phase::Inactive;
        prev_phase = Phase::Inactive;
        ctx = {};
    }

    constexpr bool BeginEnterGrandHall(int field_area, int fx, int fy, int fz,
                                       std::uint8_t facing = kFacingEast) noexcept
    {
        if (phase != Phase::Inactive || !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::GrandHall;
        ctx.target_room_id = kGrandHallID;
        ctx.return_field_area = field_area;
        ctx.return_field_x = fx;
        ctx.return_field_y = fy;
        ctx.return_field_z = fz;
        ctx.return_field_facing = facing;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginEnterSubRoom(int room_id, int wing_index, GridPoint return_pos,
                                     std::uint8_t return_facing) noexcept
    {
        if (room_id <= kGrandHallID || (phase != Phase::GrandHall && phase != Phase::SubRoom) ||
            !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::SubRoom;
        ctx.target_room_id = room_id;
        // Preserve the Grand Hall wing bookmark when jumping directly between sub-rooms.
        if (prev_phase == Phase::GrandHall)
        {
            ctx.return_wing = wing_index;
            ctx.return_position = return_pos;
            ctx.return_facing = return_facing;
        }
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginReturnToHall() noexcept
    {
        if (phase != Phase::SubRoom || !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::GrandHall;
        ctx.target_room_id = kGrandHallID;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginBattlePreview(GridPoint current_pos, std::uint8_t facing) noexcept
    {
        if (!IsInDevRoom() || !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::BattlePreview;
        ctx.battle_return_room_id = ctx.active_room_id;
        ctx.battle_return_position = current_pos;
        ctx.battle_return_facing = facing;
        ctx.target_room_id = ctx.active_room_id;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginReturnFromBattle() noexcept
    {
        if (phase != Phase::BattlePreview || !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        const bool to_sub_room = ctx.battle_return_room_id > kGrandHallID;
        next_phase = to_sub_room ? Phase::SubRoom : Phase::GrandHall;
        ctx.target_room_id = to_sub_room ? ctx.battle_return_room_id : kGrandHallID;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginExitToField() noexcept
    {
        if ((phase != Phase::GrandHall && phase != Phase::SubRoom &&
             phase != Phase::BattlePreview) ||
            !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::Inactive;
        ctx.target_room_id = kGrandHallID;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool CompleteTransition() noexcept
    {
        if (phase != Phase::Transitioning || next_phase == Phase::Transitioning)
        {
            return false;
        }
        const Phase dest = next_phase;
        if (!TransitionTo(dest))
        {
            return false;
        }
        switch (dest)
        {
        case Phase::Inactive:
            ctx = {};
            break;
        case Phase::GrandHall:
            ctx.active_room_id = kGrandHallID;
            ctx.return_wing = -1;
            ctx.preview_area = -1;
            break;
        case Phase::SubRoom:
            ctx.active_room_id = ctx.target_room_id;
            break;
        case Phase::BattlePreview:
            break;
        case Phase::Transitioning:
            return false;
        }
        return true;
    }

    constexpr bool RollbackPending(bool in_dev_area) noexcept
    {
        if (phase != Phase::Transitioning)
        {
            if (!in_dev_area && phase != Phase::Inactive)
            {
                Reset();
                return true;
            }
            return false;
        }
        if (!in_dev_area || prev_phase == Phase::Inactive || prev_phase == Phase::Transitioning)
        {
            Reset();
            return true;
        }
        phase = prev_phase;
        next_phase = prev_phase;
        ctx.target_room_id = ctx.active_room_id;
        return true;
    }

    [[nodiscard]] constexpr bool InvariantsHold() const noexcept
    {
        switch (phase)
        {
        case Phase::Inactive:
            return ctx.active_room_id == kGrandHallID && ctx.return_wing == -1;
        case Phase::GrandHall:
            return ctx.active_room_id == kGrandHallID && ctx.return_wing == -1;
        case Phase::SubRoom:
            return ctx.active_room_id > kGrandHallID;
        case Phase::BattlePreview:
            return ctx.battle_return_room_id >= kGrandHallID;
        case Phase::Transitioning:
            return next_phase != Phase::Transitioning && prev_phase != Phase::Transitioning;
        }
        return false;
    }
};

// Menu-only Dev Room lifecycle state machine replacing scattered boolean/int flags.
enum class DevRoomLifecyclePhase : std::uint8_t
{
    Disabled = 0,
    Idle,
    Entering,
    GrandHall,
    SubRoom,
    BattlePreview,
    Returning,
};

enum class MapBuildState : std::uint8_t
{
    Unbuilt = 0,
    Ready,
};

enum class BattlePreviewState : std::uint8_t
{
    Inactive = 0,
    WaitingForBattle,
    Active,
};

struct WorkbenchRequestState
{
    enum class Kind : std::uint8_t
    {
        None = 0,
        Open,
    };

    Kind kind = Kind::None;
    int room = -1;
    int tab = -1;

    constexpr void Request(int target_room, int target_tab = -1) noexcept
    {
        kind = Kind::Open;
        room = target_room;
        tab = target_tab;
    }

    constexpr int TakeRoom() noexcept
    {
        if (kind == Kind::None)
        {
            return -1;
        }
        const int out = room;
        room = -1;
        kind = Kind::None;
        return out;
    }

    constexpr int TakeTab() noexcept
    {
        const int out = tab;
        tab = -1;
        return out;
    }

    constexpr void Reset() noexcept
    {
        kind = Kind::None;
        room = -1;
        tab = -1;
    }
};

struct StationLatchState
{
    int active_key = -1;

    [[nodiscard]] constexpr bool Latch(int key) noexcept
    {
        if (active_key == key)
        {
            return false;
        }
        active_key = key;
        return true;
    }

    constexpr void Clear() noexcept { active_key = -1; }
};

struct EntryBlockerSnapshot
{
    bool captured = false;
    std::uint32_t game_flags_masked = 0U;
    std::uint32_t walk_flags_masked = 0U;
    std::uint8_t scroll_mode = 0U;
    std::uint8_t scroll_step = 0U;
    std::uint8_t scene_event_mode = 0U;
    std::uint16_t encounter_steps = 0U;
    std::uint16_t last_encounter_steps = 0U;

    constexpr void Capture(std::uint32_t game_flags, std::uint32_t walk_flags,
                           std::uint8_t in_scroll_mode, std::uint8_t in_scroll_step,
                           std::uint8_t in_scene_event_mode, std::uint16_t in_encounter_steps,
                           std::uint16_t in_last_encounter_steps) noexcept
    {
        captured = true;
        game_flags_masked = game_flags;
        walk_flags_masked = walk_flags;
        scroll_mode = in_scroll_mode;
        scroll_step = in_scroll_step;
        scene_event_mode = in_scene_event_mode;
        encounter_steps = in_encounter_steps;
        last_encounter_steps = in_last_encounter_steps;
    }

    constexpr void Clear() noexcept { *this = {}; }
};

enum class PendingActionKind : std::uint8_t
{
    None = 0,
    Warp,
    Encounter,
    Formation,
    Join,
    Remove,
    Return,
};

struct DevRoomStateMachine
{
    bool enabled = false;
    bool menu_transition_armed = false;
    PendingActionKind pending_kind = PendingActionKind::None;
    Fsm fsm{};
    MapBuildState map_state = MapBuildState::Unbuilt;
    BattlePreviewState battle_preview_state = BattlePreviewState::Inactive;
    int battle_preview_ticks = 0;
    WorkbenchRequestState workbench_request{};
    StationLatchState station_latch{};
    EntryBlockerSnapshot entry_blockers{};

    [[nodiscard]] constexpr bool IsMenuTransitionArmed() const noexcept
    {
        return menu_transition_armed;
    }

    constexpr void ArmMenuTransition() noexcept { menu_transition_armed = true; }

    constexpr void DisarmMenuTransition() noexcept { menu_transition_armed = false; }

    constexpr void SetPendingKind(PendingActionKind kind) noexcept { pending_kind = kind; }

    constexpr void ClearPendingKind() noexcept { pending_kind = PendingActionKind::None; }

    // Single authorization predicate shared by world-entry guards and area preparation.
    [[nodiscard]] constexpr bool IsEntryAuthorized() const noexcept
    {
        return menu_transition_armed || fsm.IsInDevRoom() || fsm.phase == Phase::Transitioning ||
               pending_kind == PendingActionKind::Return;
    }

    // Rolls back a timed-out queued transition, returning true if entry blockers must be restored.
    constexpr bool RollbackPending(bool in_dev_area) noexcept
    {
        const bool had_blockers = entry_blockers.captured;
        const bool was_transition =
            fsm.phase == Phase::Transitioning || pending_kind == PendingActionKind::Return ||
            pending_kind == PendingActionKind::Warp || menu_transition_armed;
        pending_kind = PendingActionKind::None;
        menu_transition_armed = false;
        (void)fsm.RollbackPending(in_dev_area);
        return had_blockers || (was_transition && !in_dev_area);
    }

    // Dev Room is strictly menu-only regardless of whether `enabled` / `developer_mode` is set.
    [[nodiscard]] constexpr bool CanEnterAreaFromWorld(int area_id) const noexcept
    {
        return area_id != kAreaID || menu_transition_armed;
    }

    [[nodiscard]] constexpr DevRoomLifecyclePhase LifecyclePhase() const noexcept
    {
        switch (fsm.phase)
        {
        case Phase::Inactive:
            return enabled ? DevRoomLifecyclePhase::Idle : DevRoomLifecyclePhase::Disabled;
        case Phase::Transitioning:
            return fsm.next_phase == Phase::Inactive ? DevRoomLifecyclePhase::Returning
                                                     : DevRoomLifecyclePhase::Entering;
        case Phase::GrandHall:
            return DevRoomLifecyclePhase::GrandHall;
        case Phase::SubRoom:
            return DevRoomLifecyclePhase::SubRoom;
        case Phase::BattlePreview:
            return DevRoomLifecyclePhase::BattlePreview;
        }
        return DevRoomLifecyclePhase::Disabled;
    }

    constexpr void SetEnabled(bool value) noexcept { enabled = value; }

    [[nodiscard]] constexpr bool CanTransitionTo(DevRoomLifecyclePhase target) const noexcept
    {
        const DevRoomLifecyclePhase current = LifecyclePhase();
        if (current == target)
        {
            return false;
        }
        switch (current)
        {
        case DevRoomLifecyclePhase::Disabled:
            return target == DevRoomLifecyclePhase::Idle;
        case DevRoomLifecyclePhase::Idle:
            return target == DevRoomLifecyclePhase::Disabled ||
                   target == DevRoomLifecyclePhase::Entering;
        case DevRoomLifecyclePhase::Entering:
            return target == DevRoomLifecyclePhase::GrandHall ||
                   target == DevRoomLifecyclePhase::SubRoom ||
                   target == DevRoomLifecyclePhase::BattlePreview ||
                   target == DevRoomLifecyclePhase::Idle;
        case DevRoomLifecyclePhase::GrandHall:
        case DevRoomLifecyclePhase::SubRoom:
        case DevRoomLifecyclePhase::BattlePreview:
            return target == DevRoomLifecyclePhase::Entering ||
                   target == DevRoomLifecyclePhase::Returning;
        case DevRoomLifecyclePhase::Returning:
            return target == DevRoomLifecyclePhase::Idle ||
                   target == DevRoomLifecyclePhase::Disabled;
        }
        return false;
    }

    constexpr bool TransitionTo(DevRoomLifecyclePhase target) noexcept
    {
        if (!CanTransitionTo(target))
        {
            return false;
        }
        if (target == DevRoomLifecyclePhase::Disabled)
        {
            enabled = false;
            ResetWorldRoom();
            return true;
        }
        if (target == DevRoomLifecyclePhase::Idle)
        {
            enabled = true;
            ResetWorldRoom();
            return true;
        }
        return true;
    }

    constexpr void BeginBattlePreviewWait() noexcept
    {
        battle_preview_state = BattlePreviewState::WaitingForBattle;
        battle_preview_ticks = 0;
    }

    constexpr void MarkBattlePreviewActive() noexcept
    {
        battle_preview_state = BattlePreviewState::Active;
    }

    constexpr void ResetWorldRoom() noexcept
    {
        fsm.Reset();
        menu_transition_armed = false;
        pending_kind = PendingActionKind::None;
        map_state = MapBuildState::Unbuilt;
        battle_preview_state = BattlePreviewState::Inactive;
        battle_preview_ticks = 0;
        station_latch.Clear();
        entry_blockers.Clear();
    }

    constexpr void ResetAll() noexcept
    {
        ResetWorldRoom();
        workbench_request.Reset();
    }
};

// ---- Safe field cell resolver and Dev Room bounds guard ----------------------

[[nodiscard]] constexpr int ClampInt(int value, int lo, int hi) noexcept
{
    return value < lo ? lo : (value > hi ? hi : value);
}

template <typename PassableFn>
[[nodiscard]] constexpr bool HasPassableNeighbor(int x, int y, int width, int height,
                                                 PassableFn&& passable_fn) noexcept
{
    constexpr std::array<GridPoint, 4> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (const GridPoint d : kDirs)
    {
        const int nx = x + d.x;
        const int ny = y + d.y;
        if (nx >= 0 && ny >= 0 && nx < width && ny < height && passable_fn(nx, ny))
        {
            return true;
        }
    }
    return false;
}

template <typename PassableFn, typename IsExitFn>
[[nodiscard]] GridPoint SearchSafeRing(int anchor_x, int anchor_y, int width, int height,
                                       bool require_non_exit, bool require_neighbor,
                                       PassableFn&& passable_fn, IsExitFn&& is_exit_fn) noexcept
{
    const int max_r = (width > height ? width : height);
    for (int r = 0; r <= max_r; ++r)
    {
        for (int dy = -r; dy <= r; ++dy)
        {
            const int y = anchor_y + dy;
            if (y < 0 || y >= height)
            {
                continue;
            }
            for (int dx = -r; dx <= r; ++dx)
            {
                if (r > 0 && (dx != -r && dx != r && dy != -r && dy != r))
                {
                    continue;
                }
                const int x = anchor_x + dx;
                if (x < 0 || x >= width || !passable_fn(x, y))
                {
                    continue;
                }
                if (require_non_exit && is_exit_fn(x, y))
                {
                    continue;
                }
                if (require_neighbor && !HasPassableNeighbor(x, y, width, height, passable_fn))
                {
                    continue;
                }
                return {x, y};
            }
        }
    }
    return {-1, -1};
}

template <typename PassableFn, typename IsExitFn>
[[nodiscard]] GridPoint ResolveSafeFieldCell(int target_x, int target_y, int width, int height,
                                             PassableFn&& passable_fn,
                                             IsExitFn&& is_exit_fn) noexcept
{
    if (width <= 0 || height <= 0)
    {
        return {0, 0};
    }
    const int lo_x = width > 2 ? 1 : 0;
    const int hi_x = width > 2 ? (width - 2) : (width - 1);
    const int lo_y = height > 2 ? 1 : 0;
    const int hi_y = height > 2 ? (height - 2) : (height - 1);
    const int anchor_x = ClampInt(target_x, lo_x, hi_x);
    const int anchor_y = ClampInt(target_y, lo_y, hi_y);
    const int center_x = width / 2;
    const int center_y = height / 2;

    if (const GridPoint p =
            SearchSafeRing(anchor_x, anchor_y, width, height, true, true, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p =
            SearchSafeRing(anchor_x, anchor_y, width, height, true, false, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p =
            SearchSafeRing(center_x, center_y, width, height, true, false, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p = SearchSafeRing(center_x, center_y, width, height, false, false,
                                           passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    return {anchor_x, anchor_y};
}

[[nodiscard]] constexpr GridPoint ClampToWalkableRoomCell(int room_id, int x, int y) noexcept
{
    if (room_id > kGrandHallID)
    {
        return {ClampInt(x, kSubRoomX0, kSubRoomX1 - 1), ClampInt(y, kSubRoomY0, kSubRoomY1 - 1)};
    }
    if (RoomAt(x, y) != nullptr)
    {
        return {x, y};
    }
    const auto is_walkable = [](int cx, int cy) noexcept { return RoomAt(cx, cy) != nullptr; };
    const auto is_exit = [](int, int) noexcept { return false; };
    return SearchSafeRing(ClampInt(x, 0, kMapWidth - 1), ClampInt(y, 0, kMapHeight - 1), kMapWidth,
                          kMapHeight, false, false, is_walkable, is_exit);
}

// ---- Interactive Sanctuary talking NPCs and curated test loadouts ------------

struct DevRoomNpcChoiceSpec
{
    const char* label = nullptr;
    runtime::DevRoomNpcAction action = runtime::DevRoomNpcAction::None;
    int param = 0;
};

struct DevRoomNpcSpec
{
    const char* id;
    const char* name;
    const char* role;
    const char* greeting;
    int room_id;
    int x;
    int y;
    std::uint8_t sheet_row;
    std::uint8_t clut;
    int workbench_room;
    int default_tab;
    std::array<DevRoomNpcChoiceSpec, runtime::kDevRoomMaxNpcChoices> choices;
    int choice_count;
};

inline constexpr int kNpcInteractRadius = 2;

inline constexpr std::array<DevRoomNpcSpec, 16> kSanctuaryNpcs = {{
    // Sanctuary Plaza (Central Hub)
    {"bunyan",
     "Guide Bunyan",
     "Sanctuary Host",
     "Welcome to the Developer Sanctuary! Step right back to your adventure whenever ready.",
     kGrandHallID,
     45,
     36,
     1U,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
         {"Restore Original Party", runtime::DevRoomNpcAction::RestorePartySnapshot, 0},
         {"Open Control Workbench", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Enter World Gate", runtime::DevRoomNpcAction::EnterWorldGate, 0},
     }},
     4},
    {"momo",
     "Quartermaster Momo",
     "Supplies & Support",
     "Need supplies for testing? I can patch up your party or fill your pockets in a snap!",
     kGrandHallID,
     55,
     36,
     2U,
     1U,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     {{
         {"Full Heal Party", runtime::DevRoomNpcAction::FullHeal, 0},
         {"Grant Max Zenny", runtime::DevRoomNpcAction::MaxZenny, 0},
         {"Unlock All Dragon Genes", runtime::DevRoomNpcAction::UnlockGenes, 0},
         {"Quick Test Kit", runtime::DevRoomNpcAction::QuickTestKit, 0},
     }},
     4},
    {"garr",
     "Arena Steward Garr",
     "Combat Guide",
     "The Boss Coliseum lies east, Barracks west, World Gate north, and Training south. Pick your "
     "wing!",
     kGrandHallID,
     55,
     43,
     3U,
     2U,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Visit Boss Coliseum", runtime::DevRoomNpcAction::EnterBossColiseum, 0},
         {"Visit Barracks & Armory", runtime::DevRoomNpcAction::EnterBarracks, 0},
         {"Visit Workshop & Stage", runtime::DevRoomNpcAction::EnterWorkshop, 0},
         {"Open Boss Catalog", runtime::DevRoomNpcAction::OpenWorkbench, 0},
     }},
     4},
    // Boss Coliseum (kRoomCombatLab)
    {"mini_boss_challenger",
     "Mini-Boss Challenger",
     "Arena Tiers",
     "Ready to warm up against mid-tier threats right here on the Coliseum floor?",
     kRoomCombatLab,
     40,
     38,
     4U,
     0U,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Open Mini-Boss List", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Full Heal Party", runtime::DevRoomNpcAction::FullHeal, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     4},
    {"major_boss_challenger",
     "Major Boss Challenger",
     "Story Bosses",
     "Pick any story boss to spar inside this arena with zero area-load detours.",
     kRoomCombatLab,
     46,
     38,
     5U,
     1U,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Open Boss Workbench", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Full Heal Party", runtime::DevRoomNpcAction::FullHeal, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     4},
    {"trialmaster",
     "Trialmaster",
     "SuperBosses & Squads",
     "Dare face superbosses or assemble custom enemy formations for balance stress tests?",
     kRoomCombatLab,
     54,
     38,
     6U,
     2U,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     {{
         {"Open Enemy Catalog", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Full Heal Party", runtime::DevRoomNpcAction::FullHeal, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     4},
    {"combat_referee",
     "Combat Referee",
     "Rules & Trials",
     "Check active scaling curves, Dragon Trials, and battle state between arena bouts.",
     kRoomCombatLab,
     60,
     38,
     7U,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Battle),
     {{
         {"Open Battle Controls", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Full Heal Party", runtime::DevRoomNpcAction::FullHeal, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     4},
    // Barracks & Armory (kRoomPartyArmoryLab)
    {"recruiter_rei",
     "Recruiter Rei",
     "Test Loadouts",
     "Swap in a test squad anytime. I keep a backup of your original save party!",
     kRoomPartyArmoryLab,
     42,
     38,
     8U,
     0U,
     4,
     static_cast<int>(runtime::DevRoomTab::Party),
     {{
         {"Endgame Heroes Lv 50", runtime::DevRoomNpcAction::ApplyLoadout, 2},
         {"Kaiser Master Lv 99", runtime::DevRoomNpcAction::ApplyLoadout, 3},
         {"Restore Original Party", runtime::DevRoomNpcAction::RestorePartySnapshot, 0},
         {"Open Party Editor", runtime::DevRoomNpcAction::OpenWorkbench, 0},
     }},
     4},
    {"armorer",
     "Armorer",
     "Gear & Shops",
     "Browse every weapon, piece of armor, item, and shop inventory in the catalog.",
     kRoomPartyArmoryLab,
     50,
     38,
     9U,
     1U,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     {{
         {"Open Items & Gear", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Grant Max Zenny", runtime::DevRoomNpcAction::MaxZenny, 0},
         {"Quick Test Kit", runtime::DevRoomNpcAction::QuickTestKit, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
     }},
     4},
    {"master_tutor",
     "Master Tutor",
     "Skills & Genes",
     "Need Dragon Genes, master lessons, or a fresh ability loadout for testing?",
     kRoomPartyArmoryLab,
     58,
     38,
     10U,
     2U,
     4,
     static_cast<int>(runtime::DevRoomTab::Masters),
     {{
         {"Open Masters & Skills", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Unlock All Dragon Genes", runtime::DevRoomNpcAction::UnlockGenes, 0},
         {"Status & Buff Lab Kit", runtime::DevRoomNpcAction::ApplyLoadout, 5},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
     }},
     4},
    // Workshop & Stage
    {"stage_director_sprites",
     "Stage Director",
     "Sprites & Visuals",
     "Inspect character sheets, animation rows, palettes, and camera framing here.",
     kRoomSpriteGallery,
     50,
     38,
     11U,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Sprites),
     {{
         {"Open Sprite Inspector", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
    {"stage_director_render",
     "Stage Director",
     "Camera & Visuals",
     "Compare lighting, camera angles, widescreen framing, and scene diagnostics.",
     kRoomRenderCameraLab,
     50,
     38,
     11U,
     1U,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Open Display Diagnostics", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
    {"sound_engineer",
     "Sound Engineer",
     "BGM & SFX Jukebox",
     "Audition background music tracks, sound cues, and reverb profiles live.",
     kRoomAudioReverbLab,
     50,
     38,
     12U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Open Audio Deck", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
    {"scribe",
     "Scribe",
     "Localization & Flags",
     "Verify localized strings, Unicode pixel fonts, and scenario progress flags.",
     kRoomLocalizationUILab,
     50,
     38,
     13U,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Flags),
     {{
         {"Open Flags & Text", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
    // World Gate
    {"cartographer",
     "Cartographer",
     "Safe Retail Warp",
     "Warp to any retail area while keeping your original return bookmark safely stored.",
     kRoomRetailPreview,
     50,
     38,
     14U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Areas),
     {{
         {"Open Area Explorer", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
    {"mod_steward",
     "Mod Steward",
     "Custom Rooms & Mods",
     "Inspect registered mod extensions, custom stations, and sandbox rooms here.",
     kRoomModderSandbox,
     50,
     38,
     15U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Extensions),
     {{
         {"Open Extensions List", runtime::DevRoomNpcAction::OpenWorkbench, 0},
         {"Return to Plaza", runtime::DevRoomNpcAction::ReturnToPlaza, 0},
         {"Safe Return to Game", runtime::DevRoomNpcAction::SafeReturn, 0},
     }},
     3},
}};

struct DevRoomTestLoadoutSpec
{
    const char* name;
    int level;
    int hp;
    int ap;
    bool unlock_genes;
    bool status_kit;
};

inline constexpr std::array<DevRoomTestLoadoutSpec, 6> kTestLoadouts = {{
    {"Early Story Trio Lv 15", 15, 160, 80, false, false},
    {"Mid-Game Squad Lv 35", 35, 360, 160, true, false},
    {"Endgame Heroes Lv 50", 50, 560, 260, true, false},
    {"Kaiser Master Lv 99", 99, 999, 500, true, false},
    {"Unlocked Legend Lv 255", 255, 999, 999, true, false},
    {"Status & Buff Lab", 50, 600, 400, true, true},
}};

[[nodiscard]] constexpr const DevRoomNpcSpec* FindNpcSpec(int index) noexcept
{
    if (index < 0 || static_cast<std::size_t>(index) >= kSanctuaryNpcs.size())
    {
        return nullptr;
    }
    return &kSanctuaryNpcs[static_cast<std::size_t>(index)];
}

[[nodiscard]] constexpr int FindNearbyNpc(int room_id, int px, int py,
                                          int radius = kNpcInteractRadius) noexcept
{
    int best = -1;
    int best_dist = (2 * radius * radius) + 1;
    for (std::size_t i = 0; i < kSanctuaryNpcs.size(); ++i)
    {
        const DevRoomNpcSpec& npc = kSanctuaryNpcs[i];
        if (npc.room_id != room_id)
        {
            continue;
        }
        const int dx = px - npc.x;
        const int dy = py - npc.y;
        const int dist_sq = (dx * dx) + (dy * dy);
        if (dx >= -radius && dx <= radius && dy >= -radius && dy <= radius && dist_sq < best_dist)
        {
            best = static_cast<int>(i);
            best_dist = dist_sq;
        }
    }
    return best;
}

} // namespace bof3::detail