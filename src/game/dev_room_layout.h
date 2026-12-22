#pragma once

#include "runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace game::dev_room_layout
{

using Phase = machine::DevRoomPhase;

// The unused retail area 190 slot provides a 100x80 placeholder map bundle.
inline constexpr int kAreaId = 190;
inline constexpr int kMapWidth = 100;
inline constexpr int kMapHeight = 80;
inline constexpr int kGrandHallId = machine::kDevRoomGrandHallId;
inline constexpr int kCustomRoomIdBase = machine::kDevRoomCustomIdBase;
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
inline constexpr std::uint16_t kTileMaxUsed = kTileSubRoomFloor;
inline constexpr std::uint16_t kTileFloor = kTileWingBase; // Hub floor tile.

// Stable built-in specialized content room identifiers.
inline constexpr int kRoomCombatLab = 1;
inline constexpr int kRoomSpellVfxLab = 2;
inline constexpr int kRoomPartyArmoryLab = 3;
inline constexpr int kRoomSpriteGallery = 4;
inline constexpr int kRoomRenderCameraLab = 5;
inline constexpr int kRoomAudioReverbLab = 6;
inline constexpr int kRoomLocalizationUiLab = 7;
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
    {kRoomLocalizationUiLab,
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
     static_cast<int>(machine::DevRoomTab::Bosses),
     kColorCombatRed,
     kSwatchCombat,
     false,
     {{
         {"combat_bosses", 38, 32, 2, static_cast<int>(machine::DevRoomTab::Bosses),
          "Boss Encounters", "Launch scripted bosses with room auto-return", kColorCombatAccent},
         {"combat_enemies", 50, 32, 2, static_cast<int>(machine::DevRoomTab::Enemies),
          "Enemy Catalog", "Inspect stats, drops, and formations", kColorCombatAccent},
         {"combat_live", 62, 32, 0, static_cast<int>(machine::DevRoomTab::Battle),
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
     static_cast<int>(machine::DevRoomTab::Abilities),
     kColorTrainingGreen,
     kSwatchTraining,
     false,
     {{
         {"vfx_abilities", 38, 32, 4, static_cast<int>(machine::DevRoomTab::Abilities),
          "Spells & Skills", "Browse, learn, and equip abilities and breaths",
          kColorTrainingAccent},
         {"vfx_masters", 50, 32, 4, static_cast<int>(machine::DevRoomTab::Masters),
          "Masters & Lessons", "Assign masters and grant skill lessons", kColorTrainingAccent},
         {"vfx_diag", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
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
     static_cast<int>(machine::DevRoomTab::Items),
     kColorArmoryAmber,
     kSwatchArmory,
     false,
     {{
         {"armory_party", 38, 32, 4, static_cast<int>(machine::DevRoomTab::Party), "Party & Genes",
          "Swap party, edit levels, unlock dragon genes", kColorArmoryAccent},
         {"armory_items", 50, 32, 3, static_cast<int>(machine::DevRoomTab::Items), "Items & Gear",
          "Grant or clear items, weapons, and armor", kColorArmoryAccent},
         {"armory_shops", 62, 32, 3, static_cast<int>(machine::DevRoomTab::Shops), "Shop Stocks",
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
     static_cast<int>(machine::DevRoomTab::Sprites),
     kColorControlBlue,
     kSwatchControl,
     false,
     {{
         {"gallery_sprites", 38, 32, 0, static_cast<int>(machine::DevRoomTab::Sprites),
          "Sprite Inspector", "Cycle sheet page, row, CLUT, mirror & facing", kColorControlAccent},
         {"gallery_actors", 50, 32, 0, static_cast<int>(machine::DevRoomTab::Actors),
          "Actors & NPCs", "Inspect, hide, summon, and interact with actors", kColorControlAccent},
         {"gallery_diag", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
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
     static_cast<int>(machine::DevRoomTab::Diagnostics),
     kColorVisualViolet,
     kSwatchVisual,
     false,
     {{
         {"render_camera", 38, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
          "Camera & Display", "Inspect camera coordinates, angle & aspect", kColorVisualAccent},
         {"render_flags", 50, 32, 0, static_cast<int>(machine::DevRoomTab::Flags),
          "World Occluders", "Toggle scene state and visual flags", kColorVisualAccent},
         {"render_sprites", 62, 32, 0, static_cast<int>(machine::DevRoomTab::Sprites),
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
     static_cast<int>(machine::DevRoomTab::Diagnostics),
     kColorAudioTeal,
     kSwatchAudio,
     false,
     {{
         {"audio_bgm", 38, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
          "BGM & SFX Deck", "Play, step, and stop BGM tracks live", kColorAudioAccent},
         {"audio_assets", 50, 32, 1, static_cast<int>(machine::DevRoomTab::Assets),
          "Audio Archives", "Browse scanned disc area archives", kColorAudioAccent},
         {"audio_diag", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
          "Reverb Console", "Hardware vs StudioHd diagnostics", kColorAudioTeal},
         {},
     }},
     3},
    {kRoomLocalizationUiLab,
     "ui",
     "Localization & UI Lab",
     "Text tables, game/pixel/modern fonts & skins",
     7,
     0,
     static_cast<int>(machine::DevRoomTab::Flags),
     kColorScenarioOchre,
     kSwatchScenario,
     false,
     {{
         {"ui_flags", 38, 32, 0, static_cast<int>(machine::DevRoomTab::Flags), "Text & Flags",
          "Inspect scenario text and puzzle flags", kColorScenarioAccent},
         {"ui_diag", 50, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics), "Font & Skins",
          "Verify UI font, HUD scaling & locale reload", kColorScenarioAccent},
         {"ui_assets", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Assets), "Locale Assets",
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
     static_cast<int>(machine::DevRoomTab::Extensions),
     kColorModderCyan,
     kSwatchModder,
     false,
     {{
         {"mods_registry", 38, 32, 1, static_cast<int>(machine::DevRoomTab::Extensions),
          "Extensions List", "Inspect registered mod rows & custom rooms", kColorModderAccent},
         {"mods_diag", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Diagnostics),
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
     static_cast<int>(machine::DevRoomTab::Areas),
     kColorWorldEmerald,
     kSwatchWorld,
     true,
     {{
         {"retail_areas", 38, 32, 1, static_cast<int>(machine::DevRoomTab::Areas),
          "Retail Area Warp", "Warp to any of 200 areas (keeps return bookmark)",
          kColorWorldAccent},
         {"retail_battles", 50, 32, 1, static_cast<int>(machine::DevRoomTab::Battles),
          "Local Formations", "Launch current area encounter formations", kColorWorldAccent},
         {"retail_assets", 62, 32, 1, static_cast<int>(machine::DevRoomTab::Assets),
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

[[nodiscard]] constexpr bool IsValidCustomRoomId(int room_id) noexcept
{
    return room_id >= kCustomRoomIdBase;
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
    int active_room_id = kGrandHallId;
    int target_room_id = kGrandHallId;
    int return_wing = -1;
    GridPoint return_position{kHubX, kHubY};
    std::uint8_t return_facing = kFacingEast;
    int return_field_area = -1;
    int return_field_x = 0;
    int return_field_y = 0;
    int return_field_z = 0;
    int battle_return_room_id = kGrandHallId;
    GridPoint battle_return_position{kHubX, kHubY};
    std::uint8_t battle_return_facing = kFacingEast;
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

    constexpr bool BeginEnterGrandHall(int field_area, int fx, int fy, int fz) noexcept
    {
        if (phase != Phase::Inactive || !TransitionTo(Phase::Transitioning))
        {
            return false;
        }
        next_phase = Phase::GrandHall;
        ctx.target_room_id = kGrandHallId;
        ctx.return_field_area = field_area;
        ctx.return_field_x = fx;
        ctx.return_field_y = fy;
        ctx.return_field_z = fz;
        ctx.return_pad_armed = false;
        return true;
    }

    constexpr bool BeginEnterSubRoom(int room_id, int wing_index, GridPoint return_pos,
                                     std::uint8_t return_facing) noexcept
    {
        if (room_id <= kGrandHallId || (phase != Phase::GrandHall && phase != Phase::SubRoom) ||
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
        ctx.target_room_id = kGrandHallId;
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
        const bool to_sub_room = ctx.battle_return_room_id > kGrandHallId;
        next_phase = to_sub_room ? Phase::SubRoom : Phase::GrandHall;
        ctx.target_room_id = to_sub_room ? ctx.battle_return_room_id : kGrandHallId;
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
        ctx.target_room_id = kGrandHallId;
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
            ctx.active_room_id = kGrandHallId;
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

    [[nodiscard]] constexpr bool InvariantsHold() const noexcept
    {
        switch (phase)
        {
        case Phase::Inactive:
            return ctx.active_room_id == kGrandHallId && ctx.return_wing == -1;
        case Phase::GrandHall:
            return ctx.active_room_id == kGrandHallId && ctx.return_wing == -1;
        case Phase::SubRoom:
            return ctx.active_room_id > kGrandHallId;
        case Phase::BattlePreview:
            return ctx.battle_return_room_id >= kGrandHallId;
        case Phase::Transitioning:
            return next_phase != Phase::Transitioning && prev_phase != Phase::Transitioning;
        }
        return false;
    }
};

} // namespace game::dev_room_layout