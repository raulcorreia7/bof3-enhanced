#include "runtime/dev_room.h"

#include "console/cdrom/disc.h"
#include "game/dev_room_layout.h"
#include "game/emi.h"
#include "game/inventory_edit.h"
#include "game/party_editor.h"
#include "game/record_name.h"

#include "base/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

extern "C"
{
#include "game/ability.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "area/area.h"
// area/map.h defines WorldMapPoint consumed while parsing engine data.h.
// NOLINTNEXTLINE(misc-include-cleaner)
#include "area/map.h"
#include "battle/records.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/game/00/data.h"
#include "engine/game/00/game_00.h"
#include "engine/input/pad/pad.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/exports.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/sound.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "scenario/flags.h"
#include "scenario/state.h"
#include "sys/actor.h"
}

#undef g_AreaLoads

namespace
{
using runtime::kDevRoomMasterSkillCount;

#include "dev_room_catalog.inc"

// ---- Shared service constants ------------------------------------------------

constexpr int kDevAreaSafeCellFraction = 0x8000;
constexpr int kDevAreaChangeEntry = 16;
constexpr std::uint32_t kDevFacingRight = 0U;
constexpr int kDevEncounterBlockBytes = 0x488;
constexpr int kDevEncounterEnemiesOffset = 0x48;
constexpr int kDevEncounterAreaCount = 8;
constexpr int kDevFormationSlots = 8;
constexpr int kDevPendingDeadlineTicks = 1800;
constexpr int kDevBattleUpdateStep = 2;
constexpr unsigned kDevZennyMax = 9999999U;
constexpr int kDevGenesMask = (1U << GENE_ID_COUNT) - 1U;
constexpr int kDevEnemyRecordSlots = 8;
constexpr int kDevBaseWorldAreas = 38;
constexpr int kDevLastWorld = 4;
constexpr int kDevPositionFixedShift = 16;
constexpr int kDevEmiPathCap = 64;
constexpr int kDevAbilityTypeMask = 0x3;
constexpr int kDevForcedFormationWeight = 16;
constexpr int kDevBonusDefenseIndex = 3;
constexpr int kDevBonusAgilityIndex = 4;
constexpr int kDevBonusIntelligenceIndex = 5;
constexpr int kDevFlagKindScenario = 0;
constexpr int kDevFlagKindEvent = 1;
constexpr int kDevFlagKindSearch = 2;
constexpr int kDevFlagKindChest = 3;
constexpr int kDevFlagKindGame = 4;
constexpr int kDevSpritePartPage = 0;
constexpr int kDevSpritePartRow = 1;
constexpr int kDevSpritePartClut = 2;
constexpr int kDevSpritePartPalette = 3;
constexpr int kDevSpritePartMirror = 4;
constexpr int kDevSpritePartDirection = 5;
constexpr int kDevSpritePageCount = 4;
constexpr int kDevSpriteRowCount = 31;
constexpr int kDevSpriteClutCount = 16;
constexpr int kDevSpriteDirectionCount = 4;
constexpr int kDevScenarioCount = SCENARIO_COUNT;
constexpr int kDevFlagBitsPerByte = 8;
constexpr int kDevScenarioFlagBits = SCENARIO_COUNT * SCENE_FLAG_ROW_BYTES * kDevFlagBitsPerByte;
constexpr int kDevEventFlagBits = SCENE_EVENT_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevSearchFlagBits = SEARCH_SPOT_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevChestFlagBits = CHEST_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevGameFlagBits = kDevFlagBitsPerByte;
constexpr u8 kDevAllFlagsSet = 0xFF;
namespace layout = bof3::detail;
constexpr int kDevRoomAreaID = layout::kAreaID;
constexpr int kDevWorldMapWidth = layout::kMapWidth;
constexpr int kDevWorldMapHeight = layout::kMapHeight;
constexpr int kDevWorldHubX = layout::kHubX;
constexpr int kDevWorldHubY = layout::kHubY;
constexpr int kDevWorldPadX0 = layout::kPadX0;
constexpr int kDevWorldPadX1 = layout::kPadX1;
constexpr int kDevWorldPadY0 = layout::kPadY0;
constexpr int kDevWorldPadY1 = layout::kPadY1;
constexpr u16 kDevWorldTileWall = layout::kTileWall;
constexpr u16 kDevWorldTileFloor = layout::kTileFloor;
constexpr u16 kDevWorldTileCorridor = layout::kTileCorridor;
constexpr u16 kDevWorldTilePad = layout::kTilePad;
constexpr u16 kDevWorldTileStation = layout::kTileStation;
constexpr std::size_t kDevAreaMapOffsetUnitBytes = 4U;
constexpr std::size_t kDevWorldMapArenaBytes = 0x13000U;
constexpr std::size_t kDevWorldCornerHeightOffset = 0x30U;
constexpr std::size_t kDevWorldCornerHeightStride = 4U;
constexpr std::size_t kDevStationResultCap = 192U;
constexpr int kDevMaxEnemyHp = 65535;
constexpr int kDevMaxBgmID = 255;
constexpr int kDevMaxEncounterSteps = 65535;
// Area 190 tile palette swatches (upper byte selects palette cell 0..15).
constexpr std::array<u32, 9> kDevWorldWingColors = {{
    layout::kSwatchControl, // Control Room (hub)
    layout::kSwatchWorld, // World Hall
    layout::kSwatchCombat, // Bestiary Hall
    layout::kSwatchArmory, // Inventory Hall
    layout::kSwatchTraining, // Training Hall
    layout::kSwatchVisual, // Visual Lab
    layout::kSwatchAudio, // Audio Lab
    layout::kSwatchScenario, // Scenario Lab
    layout::kSwatchModder, // Modder Wing
}};
constexpr std::uint32_t kDevWorldTileWallColor = layout::kSwatchWall;
constexpr std::uint32_t kDevWorldTileCorridorColor = layout::kSwatchCorridor;
constexpr std::uint32_t kDevWorldTilePadColor = layout::kSwatchPad;
constexpr std::uint32_t kDevWorldTileStationColor = layout::kSwatchStation;
constexpr std::uint32_t kDevWorldTileDoorwayColor = layout::kSwatchDoorway;
constexpr std::uint32_t kDevWorldTileReturnDoorColor = layout::kSwatchPad;
constexpr int kDevBattleStartGraceTicks = 120;
constexpr int kDevDoorwayLatchBase = 2000;
constexpr int kDevReturnDoorLatchKey = 2999;
constexpr int kDevCustomStationLatchBase = 3000;
/// Friendly scenario names for the flag/puzzle browser.
constexpr std::array<const char*, kDevScenarioCount> kDevScenarioNames = {
    "New Game",      "Cedar Woods", "McNeil Manor", "Wyndia",      "Momo Tower",
    "Contest",       "Rhapala",     "Angel Tower",  "Adult Dauna", "Hidden Factory",
    "Junk Town",     "Shisu",       "Black Ship",   "Dragnier",    "Desert of Death",
    "Myria Station", "Title",       "Ending",       "Unused 18",   "Unused 19",
};

struct ExtensionEntry
{
    runtime::DevRoomExtension value{};
    const runtime::DevRoomExtension* key = nullptr;
};

struct WorldExtensionEntry
{
    runtime::DevRoomWorldExtension value{};
    const runtime::DevRoomWorldExtension* key = nullptr;
};

struct CustomRoomEntry
{
    runtime::DevRoomCustomRoom value{};
    const runtime::DevRoomCustomRoom* key = nullptr;
};

struct CustomStationEntry
{
    runtime::DevRoomCustomStation value{};
    const runtime::DevRoomCustomStation* key = nullptr;
};

using WorldRoomStation = layout::StationSpec;

std::vector<ExtensionEntry> s_extensions;
std::vector<WorldExtensionEntry> s_world_extensions;
std::vector<CustomRoomEntry> s_custom_rooms;
std::vector<CustomStationEntry> s_custom_stations;
int s_open_request = -1;
int s_open_tab_request = -1;
bool s_dev_room_enabled = false;
int s_station_latched = -1;
bool s_world_room_map_ready = false;

struct WorldRoomEntrance
{
    bool installed = false;
    bool armed = false;
    int cx = 0;
    int cy = 0;
    int landing_x = 0;
    int landing_y = 0;
    u16 tile = 0;
    u16 original_tile = 0;
};

std::array<WorldRoomEntrance, AREA_COUNT> s_world_entrances{};

int DevRoomExtensionCount()
{
    return static_cast<int>(s_extensions.size());
}

bool DevRoomExtensionAt(int index, runtime::DevRoomExtension& out)
{
    if (index < 0 || std::cmp_greater_equal(index, s_extensions.size()))
    {
        return false;
    }
    out = s_extensions[static_cast<std::size_t>(index)].value;
    return true;
}

int DevRoomWorldExtensionCount()
{
    return static_cast<int>(s_world_extensions.size());
}

bool DevRoomWorldExtensionAt(int index, runtime::DevRoomWorldExtension& out)
{
    if (index < 0 || std::cmp_greater_equal(index, s_world_extensions.size()))
    {
        return false;
    }
    out = s_world_extensions[static_cast<std::size_t>(index)].value;
    return true;
}

int TakeDevRoomOpenRequest()
{
    const int request = s_open_request;
    s_open_request = -1;
    return request;
}

int TakeDevRoomOpenTabRequest()
{
    const int tab = s_open_tab_request;
    s_open_tab_request = -1;
    return tab;
}

void RestoreWorldMapEntranceTileIfNeeded();

void SetDevRoomEnabled(bool enabled)
{
    const bool was_enabled = s_dev_room_enabled;
    s_dev_room_enabled = enabled;
    if (was_enabled && !enabled)
    {
        RestoreWorldMapEntranceTileIfNeeded();
    }
}

// ---- Queued field/battle actions and explicit Dev Room FSM -------------------

enum class PendingKind : std::uint8_t
{
    None = 0,
    Warp,
    Encounter,
    Formation,
    Join,
    Remove,
    Return,
};

struct PendingAction
{
    PendingKind kind = PendingKind::None;
    int area = 0;
    int formation = 0;
    int encounter = 0;
    int character_id = 0;
    int return_x = 0;
    int return_y = 0;
    int return_z = 0;
    std::uint8_t return_facing = layout::kFacingEast;
    int saved_last_area_id = -1;
    int saved_last_x = 0;
    int saved_last_y = 0;
    std::uint8_t saved_last_cell_type = 0U;
    int ticks = 0;
};

struct DevRoomRuntime
{
    PendingAction pending;
    layout::Fsm fsm;
    bool battle_preview_started = false;
    int battle_preview_ticks = 0;
};

DevRoomRuntime s_runtime{};

void ResetWorldRoomState()
{
    s_runtime.fsm.Reset();
    s_runtime.battle_preview_started = false;
    s_runtime.battle_preview_ticks = 0;
    s_world_room_map_ready = false;
    s_station_latched = -1;
}

const runtime::DevRoomCustomRoom* FindCustomRoom(int room_id)
{
    if (!layout::IsValidCustomRoomID(room_id))
    {
        return nullptr;
    }
    const auto found = std::ranges::find_if(s_custom_rooms, [room_id](const CustomRoomEntry& entry)
                                            { return entry.value.id == room_id; });
    return found != s_custom_rooms.end() ? &found->value : nullptr;
}

bool RoomExists(int room_id)
{
    return layout::FindRoomSpec(room_id) != nullptr || FindCustomRoom(room_id) != nullptr;
}

layout::Phase ActiveMapPhase()
{
    if (s_runtime.fsm.phase == layout::Phase::Transitioning)
    {
        return s_runtime.fsm.next_phase;
    }
    return s_runtime.fsm.phase;
}

int ActiveMapRoomID()
{
    if (s_runtime.fsm.phase == layout::Phase::Transitioning)
    {
        return s_runtime.fsm.ctx.target_room_id;
    }
    return s_runtime.fsm.ctx.active_room_id;
}

// ---- Retail catalog and disc scan -------------------------------------------

struct CatalogEnemy
{
    int id = 0;
    int area = 0;
    int slot = 0;
    int formation = -1;
    int level = 0;
    int hp = 0;
    int ap = 0;
    int exp = 0;
    int zenny = 0;
    int power = 0;
    int defense = 0;
    int agility = 0;
    int intelligence = 0;
    char name[runtime::kDevRoomNameChars] = {};
    char drop_name[runtime::kDevRoomNameChars] = {};
};

std::vector<CatalogEnemy> s_disc_enemies;
bool s_disc_catalog_loaded = false;
psx::IDiscSource* s_disc = nullptr;

struct DevRoomPartySnapshot
{
    bool valid = false;
    Character characters[CHAR_INDEX_COUNT]{};
    decltype(SaveData::party) party{};
    u32 zenny = 0U;
    u32 found_genes = 0U;
};

DevRoomPartySnapshot s_party_snapshot{};
int s_spawned_npc_room = -1;
std::array<int, layout::kSanctuaryNpcs.size()> s_spawned_npc_actors = []
{
    std::array<int, layout::kSanctuaryNpcs.size()> arr{};
    arr.fill(-1);
    return arr;
}();

struct CatalogAsset
{
    int area = 0;
    int size = 0;
    int entries = 0;
    int enemies = 0;
    char path[runtime::kDevRoomNameMax] = {};
};

std::vector<CatalogAsset> s_disc_assets;
char s_disc_serial[runtime::kDevRoomNameChars] = {};
char s_disc_text[runtime::kDevRoomNameMax] = {};

std::vector<CatalogEnemy> s_live_enemies;
int s_live_enemy_area = -2;
bool s_live_enemies_ready = false;

void CopyText(char* dst, std::size_t cap, const char* src)
{
    if (dst == nullptr || cap == 0U)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    std::size_t len = 0U;
    while (len + 1U < cap && src[len] != '\0')
    {
        dst[len] = src[len];
        ++len;
    }
    dst[len] = '\0';
}

bool ValidItemCategory(int category)
{
    return category >= ITEM_CATEGORY_ITEM && category <= ITEM_CATEGORY_VITAL;
}

int ItemCategoryLimit(int category)
{
    static const int s_limits[] = {ITEM_COUNT, WEAPON_COUNT, ARMOR_COUNT, ACCESSORY_COUNT,
                                   VITAL_ITEM_COUNT};
    if (!ValidItemCategory(category))
    {
        return 0;
    }
    return s_limits[category];
}

bool ValidItemRecord(int category, int id)
{
    if (!ValidItemCategory(category) || id <= 0)
    {
        return false;
    }
    return id < ItemCategoryLimit(category);
}

void DecodeItemName(int category, int id, char* out, std::size_t cap)
{
    if (out == nullptr || cap == 0U)
    {
        return;
    }
    out[0] = '\0';
    if (!ValidItemRecord(category, id))
    {
        return;
    }
    const u8* record = Item_GetRecord(category, id);
    if (record == nullptr)
    {
        return;
    }
    bof3::DecodeRecordName(record, ITEM_NAME_LENGTH, out, cap);
}

void DecodeEnemyName(const Enemy& enemy, char* out, std::size_t cap)
{
    bof3::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, out, cap);
}

// ---- Field placement and world-room map --------------------------------------

bool FieldDataLoaded()
{
    return g_GameMode == GAME_MODE_FIELD && g_AreaMapBundle.width != 0 &&
           g_AreaMapBundle.height != 0;
}

void SetPartyFixedPosition(s32 center_x, s32 center_y, s32 center_z);

bool FieldIdle()
{
    return g_GameMode == GAME_MODE_FIELD && g_GameRequest == GAME_REQUEST_IDLE &&
           (g_Game.walk_flags & AREA_WALK_TRANSITION) == 0;
}

constexpr int kAreaCellType90 = 0x90;
constexpr int kAreaCellTypeD0 = 0xD0;
constexpr int kAreaCellTypeE0 = 0xE0;

bool IsRetailWalkableCellType(int code_type) noexcept
{
    return code_type == AREA_CELL_OPEN || code_type == AREA_CELL_WALKABLE_60 ||
           code_type == kAreaCellType90 || code_type == kAreaCellTypeD0 ||
           code_type == kAreaCellTypeE0;
}

bool IsInstalledWorldEntranceCell(int area, int x, int y) noexcept
{
    if (area < 0 || area >= AREA_COUNT)
    {
        return false;
    }
    const WorldRoomEntrance& entrance = s_world_entrances[static_cast<std::size_t>(area)];
    return entrance.installed && entrance.cx == x && entrance.cy == y;
}

bool SafeCellPassable(int x, int y, int width, int height)
{
    if (x < 0 || y < 0 || x >= width || y >= height)
    {
        return false;
    }
    const int code = Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK;
    if (!IsRetailWalkableCellType(code) ||
        IsInstalledWorldEntranceCell(static_cast<int>(g_GameAreaId), x, y))
    {
        return false;
    }
    return Area_CellIsBlocked((u16)x, (u16)y) == 0;
}

void PlacePartyOnSafeCell()
{
    const int width = g_AreaMapBundle.width;
    const int height = g_AreaMapBundle.height;
    if (width <= 0 || height <= 0)
    {
        core::Log::Warn("dev", "no map data loaded in area {}", (int)g_GameAreaId);
        return;
    }
    const int target_x = width / 2;
    const int target_y = height / 2;
    const auto passable = [width, height](int x, int y) noexcept
    { return SafeCellPassable(x, y, width, height); };
    const auto is_exit = [](int x, int y) noexcept
    { return (Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK) == AREA_CELL_EXIT; };
    const layout::GridPoint safe =
        layout::ResolveSafeFieldCell(target_x, target_y, width, height, passable, is_exit);
    const s32 center_x = (safe.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (safe.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 height_value = Area_HeightRead(center_x, center_y);
    SetPartyFixedPosition(center_x, center_y,
                          static_cast<s32>(height_value) * (1 << kDevPositionFixedShift));
}

bool InWorldRoomRect(int x, int y, int x0, int y0, int x1, int y1)
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

bool WorldPadContains(int x, int y)
{
    return layout::ReturnPadContains(x, y);
}

void SetPartyFixedPosition(s32 center_x, s32 center_y, s32 center_z)
{
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& pos = g_Game.members[slot].pos;
        pos.x.fixed = center_x;
        pos.y.fixed = center_y;
        pos.z.fixed = center_z;
    }
    g_AreaScrollTargetX = center_x;
    g_AreaScrollTargetY = center_y;
}

void ForceFieldPartyState()
{
    // Area 190 has no actor scripts or camera scripts; enter as normal field play.
    g_AreaDrawFlags = AREA_DRAW_ALL_FLAGS;
    g_AreaDrawMode = GFX_LAYER_FIELD_SCENE;
    g_AreaScrollMode = 0U;
    g_AreaScrollStep = 0U;
    g_Game.gather.active = 0U;
    g_Game.flags &= ~(GAME_FLAG_SCRIPT_ACTIVE | GAME_FLAG_MENU_LOCK | GAME_FLAG_SCROLL_LOCK);
    g_AreaWalkFlags &= ~(AREA_WALK_ENTRY_ACTIVE | AREA_WALK_ENTRY_PENDING | AREA_WALK_TRANSITION |
                         AREA_WALK_ACCEPT_LOCK);
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& member = g_Game.members[slot];
        member.header.flags &= ~ACTOR_FLAG_HIDDEN;
        member.header.mode = 1;
        member.header.step = 0;
        member.draw_layer = static_cast<s8>(g_AreaDrawMode);
    }
}

void PlacePartyAtFixedCell(int x, int y)
{
    const s32 center_x = (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 height = Area_HeightRead(center_x, center_y);
    SetPartyFixedPosition(center_x, center_y,
                          static_cast<s32>(height) * (1 << kDevPositionFixedShift));
}

void ClearWorldRoomGrid(u8* codes, u16* grid, int cells)
{
    for (int i = 0; i < cells; ++i)
    {
        codes[i] = (u8)AREA_CELL_SOLID;
        grid[i] = 0;
    }
}

void PaintWorldRoomTiles(u32* tiles)
{
    tiles[kDevWorldTileWall] = kDevWorldTileWallColor; // light steel panel walls
    tiles[kDevWorldTileCorridor] = kDevWorldTileCorridorColor; // medium steel corridor grid
    tiles[kDevWorldTilePad] = kDevWorldTilePadColor; // pale return pad
    tiles[kDevWorldTileStation] = kDevWorldTileStationColor; // amber station pads
    tiles[layout::kTileDoorway] = kDevWorldTileDoorwayColor; // doorway threshold tiles
    tiles[layout::kTileReturnDoorway] = kDevWorldTileReturnDoorColor; // silver return doorway
    tiles[layout::kTileCarpet] = layout::kSwatchArmory;
    tiles[layout::kTileWalkway] = layout::kSwatchCorridor;
    tiles[layout::kTileColumn] = layout::kSwatchWall;
    tiles[layout::kTileArena] = layout::kSwatchCombat;
    u32 sub_color = kDevWorldWingColors[0];
    if (const layout::RoomSpec* spec = layout::FindRoomSpec(ActiveMapRoomID()); spec != nullptr)
    {
        sub_color = spec->tile_color;
    }
    else if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(ActiveMapRoomID());
             custom != nullptr)
    {
        sub_color = custom->tile_color;
    }
    tiles[layout::kTileSubRoomFloor] = sub_color;
    for (std::size_t i = 0; i < kDevWorldWingColors.size(); ++i)
    {
        tiles[layout::kTileWingBase + i] = kDevWorldWingColors[i];
    }
}

layout::GridPoint ResolveWorldStationCoords(const runtime::DevRoomWorldStation& row, int& auto_slot)
{
    if (row.x >= 0 && row.y >= 0)
    {
        return {row.x, row.y};
    }
    return layout::ResolveModderSlot(auto_slot++);
}

void MarkStationCell(const u8* codes, u16* grid, int x, int y)
{
    if (!layout::InRect(x, y, 0, 0, kDevWorldMapWidth, kDevWorldMapHeight))
    {
        return;
    }
    const int index = (y * kDevWorldMapWidth) + x;
    if (codes[index] == (u8)AREA_CELL_OPEN)
    {
        grid[index] = kDevWorldTileStation;
    }
}

void MarkExtensionStationCells(const u8* codes, u16* grid,
                               const runtime::DevRoomWorldExtension& provider, int& auto_slot)
{
    if (provider.count == nullptr || provider.station == nullptr)
    {
        return;
    }
    const int count = std::max(0, provider.count(provider.context));
    for (int index = 0; index < count; ++index)
    {
        runtime::DevRoomWorldStation row{};
        if (provider.station(provider.context, index, row))
        {
            const layout::GridPoint pt = ResolveWorldStationCoords(row, auto_slot);
            MarkStationCell(codes, grid, pt.x, pt.y);
        }
    }
}

void FillWorldRoomLayout(u8* codes, u16* grid)
{
    for (int y = 0; y < kDevWorldMapHeight; ++y)
    {
        for (int x = 0; x < kDevWorldMapWidth; ++x)
        {
            const layout::RoomRect* room = layout::RoomAt(x, y);
            if (room == nullptr)
            {
                continue;
            }
            const int index = (y * kDevWorldMapWidth) + x;
            codes[index] = (u8)AREA_CELL_OPEN;
            grid[index] = room->tile;
        }
    }
}

void MarkPad3x3(const u8* codes, u16* grid, int cx, int cy, u16 tile)
{
    for (int dy = -layout::kStationPadHalfExtent; dy <= layout::kStationPadHalfExtent; ++dy)
    {
        for (int dx = -layout::kStationPadHalfExtent; dx <= layout::kStationPadHalfExtent; ++dx)
        {
            const int x = cx + dx;
            const int y = cy + dy;
            if (!layout::InRect(x, y, 0, 0, kDevWorldMapWidth, kDevWorldMapHeight))
            {
                continue;
            }
            const int index = (y * kDevWorldMapWidth) + x;
            if (codes[index] == (u8)AREA_CELL_OPEN)
            {
                grid[index] = tile;
            }
        }
    }
}

void MarkStationPad(const u8* codes, u16* grid, const WorldRoomStation& station)
{
    MarkPad3x3(codes, grid, station.x, station.y, kDevWorldTileStation);
}

layout::GridPoint ResolveCustomStationCoords(const runtime::DevRoomCustomStation& row,
                                             int& auto_slot, bool is_sub_room)
{
    if (row.x >= 0 && row.y >= 0 && row.x < kDevWorldMapWidth && row.y < kDevWorldMapHeight)
    {
        return {row.x, row.y};
    }
    return is_sub_room ? layout::ResolveSubRoomModderSlot(auto_slot++)
                       : layout::ResolveModderSlot(auto_slot++);
}

void MarkGrandHallCustomStations(const u8* codes, u16* grid, int& auto_slot)
{
    for (const CustomStationEntry& entry : s_custom_stations)
    {
        if (entry.value.room_id == layout::kGrandHallID)
        {
            const layout::GridPoint pt = ResolveCustomStationCoords(entry.value, auto_slot, false);
            MarkStationCell(codes, grid, pt.x, pt.y);
        }
    }
}

void MarkGrandHallExtensions(const u8* codes, u16* grid, int& auto_slot)
{
    for (int i = 0; i < DevRoomWorldExtensionCount(); ++i)
    {
        runtime::DevRoomWorldExtension provider{};
        if (DevRoomWorldExtensionAt(i, provider))
        {
            MarkExtensionStationCells(codes, grid, provider, auto_slot);
        }
    }
}

void PaintArchitecturalFloor(const u8* codes, u16* grid, int x0, int y0, int x1, int y1, u16 tile)
{
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            if (!layout::InRect(x, y, 0, 0, kDevWorldMapWidth, kDevWorldMapHeight))
            {
                continue;
            }
            const int idx = (y * kDevWorldMapWidth) + x;
            if (codes[idx] == (u8)AREA_CELL_OPEN)
            {
                grid[idx] = tile;
            }
        }
    }
}

struct FloorRect
{
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

constexpr FloorRect kPlazaWalkwayVert{49, 26, 52, 54};
constexpr FloorRect kPlazaWalkwayHoriz{34, 39, 66, 42};
constexpr FloorRect kPlazaCarpet{46, 37, 55, 44};
constexpr std::array<layout::GridPoint, 4> kPlazaColumns = {
    {{43, 35}, {56, 35}, {43, 44}, {56, 44}}};
constexpr FloorRect kSubRoomArena{38, 35, 62, 48};
constexpr FloorRect kSubRoomWalkway{48, 36, 52, 50};
constexpr FloorRect kSubRoomCarpet{40, 36, 60, 42};
constexpr unsigned kFacingCount = 4U;
constexpr int kMaxEnemyLevel = 255;

void PaintArchitecturalRect(const u8* codes, u16* grid, FloorRect rect, u16 tile)
{
    PaintArchitecturalFloor(codes, grid, rect.x0, rect.y0, rect.x1, rect.y1, tile);
}

void FillGrandHallCells(u8* codes, u16* grid)
{
    FillWorldRoomLayout(codes, grid);
    // Cozy Sanctuary Plaza walkways and courtyard carpet.
    PaintArchitecturalRect(codes, grid, kPlazaWalkwayVert, layout::kTileWalkway);
    PaintArchitecturalRect(codes, grid, kPlazaWalkwayHoriz, layout::kTileWalkway);
    PaintArchitecturalRect(codes, grid, kPlazaCarpet, layout::kTileCarpet);
    for (const layout::GridPoint col : kPlazaColumns)
    {
        PaintArchitecturalFloor(codes, grid, col.x, col.y, col.x + 1, col.y + 1,
                                layout::kTileColumn);
    }
    for (int y = kDevWorldPadY0; y < kDevWorldPadY1; ++y)
    {
        for (int x = kDevWorldPadX0; x < kDevWorldPadX1; ++x)
        {
            grid[(y * kDevWorldMapWidth) + x] = kDevWorldTilePad;
        }
    }
    for (const WorldRoomStation& station : layout::kBuiltInStations)
    {
        MarkStationPad(codes, grid, station);
    }
    for (const layout::DoorwaySpec& doorway : layout::kGrandHallDoorways)
    {
        const int idx = (doorway.pos.y * kDevWorldMapWidth) + doorway.pos.x;
        if (codes[idx] == (u8)AREA_CELL_OPEN)
        {
            grid[idx] = layout::kTileDoorway;
        }
    }
    int auto_slot = 0;
    MarkGrandHallExtensions(codes, grid, auto_slot);
    MarkGrandHallCustomStations(codes, grid, auto_slot);
}

void FillSubRoomCells(int room_id, u8* codes, u16* grid)
{
    for (int y = layout::kSubRoomY0; y < layout::kSubRoomY1; ++y)
    {
        for (int x = layout::kSubRoomX0; x < layout::kSubRoomX1; ++x)
        {
            const int idx = (y * kDevWorldMapWidth) + x;
            codes[idx] = (u8)AREA_CELL_OPEN;
            grid[idx] = layout::kTileSubRoomFloor;
        }
    }
    MarkPad3x3(codes, grid, layout::kSubRoomReturnX, layout::kSubRoomReturnY,
               layout::kTileReturnDoorway);
    if (room_id == layout::kRoomCombatLab)
    {
        PaintArchitecturalRect(codes, grid, kSubRoomArena, layout::kTileArena);
    }
    else
    {
        PaintArchitecturalRect(codes, grid, kSubRoomWalkway, layout::kTileWalkway);
        PaintArchitecturalRect(codes, grid, kSubRoomCarpet, layout::kTileCarpet);
    }
    for (const layout::GridPoint col :
         std::array<layout::GridPoint, 4>{{{layout::kSubRoomX0 + 2, layout::kSubRoomY0 + 2},
                                           {layout::kSubRoomX1 - 3, layout::kSubRoomY0 + 2},
                                           {layout::kSubRoomX0 + 2, layout::kSubRoomY1 - 3},
                                           {layout::kSubRoomX1 - 3, layout::kSubRoomY1 - 3}}})
    {
        PaintArchitecturalFloor(codes, grid, col.x, col.y, col.x + 1, col.y + 1,
                                layout::kTileColumn);
    }
    if (const layout::RoomSpec* spec = layout::FindRoomSpec(room_id); spec != nullptr)
    {
        for (int i = 0; i < spec->station_count; ++i)
        {
            const layout::RoomStationSpec& st = spec->stations[static_cast<std::size_t>(i)];
            MarkPad3x3(codes, grid, st.x, st.y, kDevWorldTileStation);
        }
    }
    int auto_slot = 0;
    for (const CustomStationEntry& entry : s_custom_stations)
    {
        if (entry.value.room_id == room_id)
        {
            const layout::GridPoint pt = ResolveCustomStationCoords(entry.value, auto_slot, true);
            MarkPad3x3(codes, grid, pt.x, pt.y, kDevWorldTileStation);
        }
    }
}

void FillWorldRoomCells(u8* codes, u16* grid)
{
    if (ActiveMapPhase() == layout::Phase::SubRoom && ActiveMapRoomID() > layout::kGrandHallID)
    {
        FillSubRoomCells(ActiveMapRoomID(), codes, grid);
        return;
    }
    FillGrandHallCells(codes, grid);
}

bool WorldRoomCellHasOpenNeighbor(const u8* codes, int x, int y)
{
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int nx = x + dx;
            const int ny = y + dy;
            if (InWorldRoomRect(nx, ny, 0, 0, kDevWorldMapWidth, kDevWorldMapHeight) &&
                codes[(ny * kDevWorldMapWidth) + nx] == (u8)AREA_CELL_OPEN)
            {
                return true;
            }
        }
    }
    return false;
}

void OutlineWorldRoomWalls(const u8* codes, u16* grid)
{
    for (int y = 0; y < kDevWorldMapHeight; ++y)
    {
        for (int x = 0; x < kDevWorldMapWidth; ++x)
        {
            const int index = (y * kDevWorldMapWidth) + x;
            if (codes[index] != (u8)AREA_CELL_OPEN && WorldRoomCellHasOpenNeighbor(codes, x, y))
            {
                grid[index] = kDevWorldTileWall;
            }
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool InExitRecordCell(const AreaLoad* load, int x, int y)
{
    if (load == nullptr || load->exits == nullptr)
    {
        return false;
    }
    const auto* links = reinterpret_cast<const GameLocale*>(load->exits);
    const int count = static_cast<int>(load->last_exit) + 1;
    for (int i = 0; i < count; ++i)
    {
        const GameLocale& link = links[i];
        const int span = std::max(1, static_cast<int>(link.span));
        for (int j = 0; j < span; ++j)
        {
            const int cx = static_cast<int>(link.cx) + (link.mode == 0 ? j : 0);
            const int cy = static_cast<int>(link.cy) + (link.mode == 0 ? 0 : j);
            if (cx == x && cy == y)
            {
                return true;
            }
        }
    }
    return false;
}

struct MapCellView
{
    int width;
    int height;
    u8* codes;
    u16* grid;

    [[nodiscard]] bool InMap(int x, int y) const
    {
        return x >= 0 && y >= 0 && x < width && y < height;
    }

    [[nodiscard]] unsigned TypeAt(int x, int y) const
    {
        return static_cast<unsigned>(codes[(y * width) + x] & AREA_CELL_TYPE_MASK);
    }

    [[nodiscard]] bool OpenAt(int x, int y) const
    {
        if (!InMap(x, y))
        {
            return false;
        }
        const unsigned type = TypeAt(x, y);
        return type == AREA_CELL_OPEN || type == AREA_CELL_WALKABLE_60;
    }
};

struct PortalPair
{
    int portal_x = 0;
    int portal_y = 0;
    int landing_x = 0;
    int landing_y = 0;
};

u16 FindPortalGridTile(const MapCellView& map, int party_x, int party_y)
{
    for (int y = 0; y < map.height; ++y)
    {
        for (int x = 0; x < map.width; ++x)
        {
            if (map.TypeAt(x, y) == AREA_CELL_EXIT)
            {
                return map.grid[(y * map.width) + x];
            }
        }
    }
    return map.InMap(party_x, party_y) ? map.grid[(party_y * map.width) + party_x] : 0;
}

bool FindLandingAdjacentTo(const MapCellView& map, const AreaLoad* load, int px, int py,
                           int avoid_x, int avoid_y, int& landing_x, int& landing_y)
{
    static constexpr std::array<std::array<int, 2>, 4> kDirs = {{
        {1, 0},
        {-1, 0},
        {0, 1},
        {0, -1},
    }};
    for (const auto& dir : kDirs)
    {
        const int lx = px + dir[0];
        const int ly = py + dir[1];
        if (!map.OpenAt(lx, ly) || InExitRecordCell(load, lx, ly) ||
            (lx == avoid_x && ly == avoid_y))
        {
            continue;
        }
        landing_x = lx;
        landing_y = ly;
        return true;
    }
    return false;
}

bool IsValidPortalCandidate(const MapCellView& map, const AreaLoad* load, int px, int py,
                            int avoid_x, int avoid_y)
{
    return map.OpenAt(px, py) && !InExitRecordCell(load, px, py) &&
           map.TypeAt(px, py) != AREA_CELL_THRESHOLD && map.TypeAt(px, py) != AREA_CELL_EXIT &&
           (px != avoid_x || py != avoid_y);
}

bool FindPortalPairAtRadius(const MapCellView& map, const AreaLoad* load, int anchor_x,
                            int anchor_y, int avoid_portal_x, int avoid_portal_y, int radius,
                            PortalPair& out)
{
    for (int dy = -radius; dy <= radius; ++dy)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
            {
                continue;
            }
            const int px = anchor_x + dx;
            const int py = anchor_y + dy;
            if (IsValidPortalCandidate(map, load, px, py, avoid_portal_x, avoid_portal_y) &&
                FindLandingAdjacentTo(map, load, px, py, anchor_x, anchor_y, out.landing_x,
                                      out.landing_y))
            {
                out.portal_x = px;
                out.portal_y = py;
                return true;
            }
        }
    }
    return false;
}

bool FindPortalPairAround(const MapCellView& map, const AreaLoad* load, int anchor_x, int anchor_y,
                          int avoid_portal_x, int avoid_portal_y, PortalPair& out)
{
    // Prefer an off-path walkable cell at radius 2 before falling back to radius 1.
    constexpr int kPreferredRadius = 2;
    return FindPortalPairAtRadius(map, load, anchor_x, anchor_y, avoid_portal_x, avoid_portal_y,
                                  kPreferredRadius, out) ||
           FindPortalPairAtRadius(map, load, anchor_x, anchor_y, avoid_portal_x, avoid_portal_y, 1,
                                  out);
}

bool UpdateBestExitLinkPortal(const MapCellView& map, const AreaLoad* load, const GameLocale& link,
                              int party_x, int party_y, int& best_dist, PortalPair& best)
{
    bool found = false;
    const int span = std::max(1, static_cast<int>(link.span));
    for (int j = 0; j < span; ++j)
    {
        const int exit_x = static_cast<int>(link.cx) + (link.mode == 0 ? j : 0);
        const int exit_y = static_cast<int>(link.cy) + (link.mode == 0 ? 0 : j);
        if (!map.InMap(exit_x, exit_y) || map.TypeAt(exit_x, exit_y) != AREA_CELL_THRESHOLD)
        {
            continue;
        }
        PortalPair candidate{};
        if (!FindPortalPairAround(map, load, exit_x, exit_y, party_x, party_y, candidate))
        {
            continue;
        }
        const int dist =
            std::abs(candidate.portal_x - party_x) + std::abs(candidate.portal_y - party_y);
        if (dist < best_dist)
        {
            best_dist = dist;
            best = candidate;
            found = true;
        }
    }
    return found;
}

bool FindNearestExitPortalPair(const MapCellView& map, const AreaLoad* load, int party_x,
                               int party_y, PortalPair& best)
{
    const int exit_count = load->exits != nullptr ? static_cast<int>(load->last_exit) + 1 : 0;
    const auto* links = reinterpret_cast<const GameLocale*>(load->exits);
    bool found = false;
    int best_dist = std::numeric_limits<int>::max();
    for (int i = 0; i < exit_count; ++i)
    {
        if (UpdateBestExitLinkPortal(map, load, links[i], party_x, party_y, best_dist, best))
        {
            found = true;
        }
    }
    return found;
}

bool IsWorldMapEntranceArea(int area, AreaLoad*& load_out)
{
    if (!s_dev_room_enabled || g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT ||
        area == kDevRoomAreaID)
    {
        return false;
    }
    AreaLoad* const load = g_AreaLoads[area];
    if (load == nullptr || (load->flags & AREA_LOAD_FLAG_WORLD_MAP) == 0U ||
        g_AreaMapBundle.width <= 2 || g_AreaMapBundle.height <= 2 ||
        g_AreaMap.cell_codes == nullptr)
    {
        return false;
    }
    load_out = load;
    return true;
}

MapCellView CurrentAreaMapView() noexcept
{
    return MapCellView{
        .width = g_AreaMapBundle.width,
        .height = g_AreaMapBundle.height,
        .codes = g_AreaMap.cell_codes,
        .grid = reinterpret_cast<u16*>(
            reinterpret_cast<u8*>(&g_AreaMapBundle) +
            (static_cast<std::size_t>(g_AreaMapBundle.grid_offset) * kDevAreaMapOffsetUnitBytes)),
    };
}

void RestoreWorldMapEntranceTileIfNeeded()
{
    const int area = static_cast<int>(g_GameAreaId);
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT || area == kDevRoomAreaID ||
        g_AreaMapBundle.width <= 2 || g_AreaMapBundle.height <= 2 ||
        g_AreaMap.cell_codes == nullptr)
    {
        return;
    }
    WorldRoomEntrance& entrance = s_world_entrances[static_cast<std::size_t>(area)];
    if (!entrance.installed)
    {
        return;
    }
    const MapCellView map = CurrentAreaMapView();
    if (map.InMap(entrance.cx, entrance.cy))
    {
        const int index = (entrance.cy * map.width) + entrance.cx;
        if (map.grid[index] != entrance.original_tile)
        {
            map.grid[index] = entrance.original_tile;
            Area_CellRefreshGrid();
        }
    }
    entrance.armed = false;
}

void RestoreInstalledEntrance(const MapCellView& map, const WorldRoomEntrance& entrance)
{
    if (!map.InMap(entrance.cx, entrance.cy))
    {
        return;
    }
    const int index = (entrance.cy * map.width) + entrance.cx;
    if (map.grid[index] != entrance.tile)
    {
        map.grid[index] = entrance.tile;
        Area_CellRefreshGrid();
    }
}

bool CanPlaceWorldEntranceAt(const MapCellView& map, const AreaLoad* load, int x, int y)
{
    return map.InMap(x, y) && map.OpenAt(x, y) && !InExitRecordCell(load, x, y) &&
           map.TypeAt(x, y) != AREA_CELL_THRESHOLD && map.TypeAt(x, y) != AREA_CELL_EXIT;
}

void EnsureWorldMapEntrance()
{
    const int area = static_cast<int>(g_GameAreaId);
    AreaLoad* load = nullptr;
    if (!IsWorldMapEntranceArea(area, load))
    {
        return;
    }
    const MapCellView map = CurrentAreaMapView();
    WorldRoomEntrance& entrance = s_world_entrances[static_cast<std::size_t>(area)];
    if (entrance.installed)
    {
        RestoreInstalledEntrance(map, entrance);
        return;
    }
    const int party_x = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int party_y = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    const u16 portal_grid = FindPortalGridTile(map, party_x, party_y);
    PortalPair pair{};
    if (!FindPortalPairAround(map, load, party_x, party_y, party_x, party_y, pair) &&
        !FindNearestExitPortalPair(map, load, party_x, party_y, pair))
    {
        return;
    }
    if (!CanPlaceWorldEntranceAt(map, load, pair.portal_x, pair.portal_y))
    {
        return;
    }
    const int portal_index = (pair.portal_y * map.width) + pair.portal_x;
    const u16 orig_tile = map.grid[portal_index];
    // Never overwrite map.codes: AREA_CELL_THRESHOLD blocks camping and suppresses encounters.
    map.grid[portal_index] = portal_grid;
    Area_CellRefreshGrid();
    entrance = {.installed = true,
                .armed = true,
                .cx = pair.portal_x,
                .cy = pair.portal_y,
                .landing_x = pair.landing_x,
                .landing_y = pair.landing_y,
                .tile = portal_grid,
                .original_tile = orig_tile};
    core::Log::Info(
        "dev", "Dev Room entrance on area {} at cell ({},{}) landing ({},{}); party ({},{})", area,
        pair.portal_x, pair.portal_y, pair.landing_x, pair.landing_y, party_x, party_y);
}

void TriggerWorldExtensionStation(const runtime::DevRoomWorldStation& row)
{
    if (row.invoke == nullptr)
    {
        s_open_request = row.room;
        return;
    }
    char result[kDevStationResultCap] = {};
    const bool ok = row.invoke(row.context, result, sizeof(result));
    const char* detail = ok ? "ok" : "failed";
    if (ok && result[0] != '\0')
    {
        detail = result;
    }
    core::Log::Info("dev", "Dev Room station {} {}", row.id != nullptr ? row.id : "?", detail);
}

int FindProviderWorldStation(const runtime::DevRoomWorldExtension& provider, int px, int py,
                             int& auto_slot, runtime::DevRoomWorldStation& out)
{
    if (provider.count == nullptr || provider.station == nullptr)
    {
        return -1;
    }
    const int count = std::max(0, provider.count(provider.context));
    for (int index = 0; index < count; ++index)
    {
        runtime::DevRoomWorldStation row{};
        if (!provider.station(provider.context, index, row))
        {
            continue;
        }
        const layout::GridPoint pt = ResolveWorldStationCoords(row, auto_slot);
        if (pt.x == px && pt.y == py)
        {
            row.x = pt.x;
            row.y = pt.y;
            out = row;
            return index;
        }
    }
    return -1;
}

bool TryEnterWorldExtensionStation(int px, int py)
{
    int auto_slot = 0;
    for (int i = 0; i < DevRoomWorldExtensionCount(); ++i)
    {
        runtime::DevRoomWorldExtension provider{};
        if (!DevRoomWorldExtensionAt(i, provider))
        {
            continue;
        }
        runtime::DevRoomWorldStation row{};
        const int index = FindProviderWorldStation(provider, px, py, auto_slot, row);
        if (index < 0)
        {
            continue;
        }
        const int key = 1000 + ((i * 256) + index);
        if (s_station_latched != key)
        {
            s_station_latched = key;
            TriggerWorldExtensionStation(row);
        }
        return true;
    }
    return false;
}

bool PrepareWorldRoomMap();

void SetPartyFacing(std::uint8_t facing)
{
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        g_Game.members[slot].facing = static_cast<u8>(facing);
    }
}

void ClearSpawnedDevRoomNpcs()
{
    for (int& slot : s_spawned_npc_actors)
    {
        if (slot >= 0 && slot < ACTOR_COUNT)
        {
            g_Actors[slot].header.flags &= static_cast<u8>(~ACTOR_FLAG_IN_USE);
            g_Actors[slot].header.flags |= ACTOR_FLAG_HIDDEN;
        }
        slot = -1;
    }
    s_spawned_npc_room = -1;
}

constexpr u8 FacingToActorDirection(std::uint8_t facing) noexcept
{
    return static_cast<u8>((facing % kFacingCount) + 1U);
}

void SpawnNpcActor(std::size_t npc_index, int slot, const layout::DevRoomNpcSpec& spec)
{
    Actor& actor = g_Actors[slot];
    std::memset(&actor, 0, sizeof(actor));
    actor.header.flags = static_cast<u8>(ACTOR_FLAG_IN_USE);
    actor.header.mode = 1;
    actor.sheet_page = 0U;
    actor.sheet_row = spec.sheet_row;
    actor.clut_select = spec.clut;
    actor.draw_layer = static_cast<u8>(GFX_LAYER_FIELD_SCENE);
    actor.direction = FacingToActorDirection(layout::kFacingSouth);
    const s32 cx = (spec.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 cy = (spec.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 hz = Area_HeightRead(cx, cy);
    actor.pos.x.fixed = cx;
    actor.pos.y.fixed = cy;
    actor.pos.z.fixed = static_cast<s32>(hz) * (1 << kDevPositionFixedShift);
    s_spawned_npc_actors[npc_index] = slot;
}

void UpdateNpcFacing(int slot, const layout::DevRoomNpcSpec& spec, int px, int py)
{
    const int dx = px - spec.x;
    const int dy = py - spec.y;
    if (dx < -layout::kNpcInteractRadius || dx > layout::kNpcInteractRadius ||
        dy < -layout::kNpcInteractRadius || dy > layout::kNpcInteractRadius)
    {
        return;
    }
    std::uint8_t facing = layout::kFacingSouth;
    if (std::abs(dx) >= std::abs(dy))
    {
        facing = dx >= 0 ? layout::kFacingEast : layout::kFacingWest;
    }
    else
    {
        facing = dy >= 0 ? layout::kFacingSouth : layout::kFacingNorth;
    }
    g_Actors[slot].direction = FacingToActorDirection(facing);
}

void SpawnRoomNpcs(int room_id)
{
    ClearSpawnedDevRoomNpcs();
    s_spawned_npc_room = room_id;
    int next_actor = 0;
    for (std::size_t i = 0; i < layout::kSanctuaryNpcs.size() && next_actor < ACTOR_COUNT; ++i)
    {
        const layout::DevRoomNpcSpec& spec = layout::kSanctuaryNpcs[i];
        if (spec.room_id == room_id)
        {
            SpawnNpcActor(i, next_actor++, spec);
        }
    }
}

void SyncDevRoomNpcs(int room_id)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return;
    }
    if (s_spawned_npc_room != room_id)
    {
        SpawnRoomNpcs(room_id);
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    for (std::size_t i = 0; i < layout::kSanctuaryNpcs.size(); ++i)
    {
        const int slot = s_spawned_npc_actors[i];
        if (slot >= 0 && slot < ACTOR_COUNT)
        {
            UpdateNpcFacing(slot, layout::kSanctuaryNpcs[i], px, py);
        }
    }
}

void EnforceDevRoomBounds()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        !s_world_room_map_ready || s_runtime.pending.kind != PendingKind::None)
    {
        return;
    }
    const int room_id = s_runtime.fsm.ctx.active_room_id;
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& pos = g_Game.members[slot].pos;
        const int cx = pos.x.fixed >> kDevPositionFixedShift;
        const int cy = pos.y.fixed >> kDevPositionFixedShift;
        const layout::GridPoint clamped = layout::ClampToWalkableRoomCell(room_id, cx, cy);
        if (clamped.x != cx || clamped.y != cy)
        {
            const s32 fx = (clamped.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s32 fy = (clamped.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s16 hz = Area_HeightRead(fx, fy);
            pos.x.fixed = fx;
            pos.y.fixed = fy;
            pos.z.fixed = static_cast<s32>(hz) * (1 << kDevPositionFixedShift);
            if (slot == 0)
            {
                g_AreaScrollTargetX = fx;
                g_AreaScrollTargetY = fy;
            }
        }
    }
}

bool RebuildActiveWorldRoomMap(int x, int y, std::uint8_t facing)
{
    if (!PrepareWorldRoomMap())
    {
        return false;
    }
    ForceFieldPartyState();
    const int active_room = ActiveMapRoomID();
    const layout::GridPoint safe = layout::ClampToWalkableRoomCell(active_room, x, y);
    PlacePartyAtFixedCell(safe.x, safe.y);
    SetPartyFacing(facing);
    Area_InitMapRenderer();
    SyncDevRoomNpcs(active_room);
    s_station_latched = -1;
    return true;
}

bool EnterSubRoomInPlace(int room_id, int wing_index, layout::GridPoint return_pos,
                         std::uint8_t return_facing)
{
    if (!RoomExists(room_id) || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return false;
    }
    if (!s_runtime.fsm.BeginEnterSubRoom(room_id, wing_index, return_pos, return_facing))
    {
        return false;
    }
    if (!RebuildActiveWorldRoomMap(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY,
                                   layout::kFacingNorth))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!s_runtime.fsm.CompleteTransition())
    {
        ResetWorldRoomState();
        return false;
    }
    if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id);
        custom != nullptr && custom->on_enter != nullptr)
    {
        char result[kDevStationResultCap] = {};
        (void)custom->on_enter(custom->context, result, sizeof(result));
    }
    core::Log::Info("dev", "Entered Dev Room content room {} (wing {})", room_id, wing_index);
    return true;
}

bool ReturnToHallInPlace()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        s_runtime.fsm.phase != layout::Phase::SubRoom)
    {
        return false;
    }
    const layout::GridPoint ret_pos = s_runtime.fsm.ctx.return_position;
    const std::uint8_t ret_facing = s_runtime.fsm.ctx.return_facing;
    if (!s_runtime.fsm.BeginReturnToHall())
    {
        return false;
    }
    if (!RebuildActiveWorldRoomMap(ret_pos.x, ret_pos.y, ret_facing))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!s_runtime.fsm.CompleteTransition())
    {
        ResetWorldRoomState();
        return false;
    }
    core::Log::Info("dev", "Returned to Dev Room Grand Hall ({},{})", ret_pos.x, ret_pos.y);
    return true;
}

void TriggerCustomStation(const runtime::DevRoomCustomStation& row)
{
    if (row.invoke == nullptr)
    {
        s_open_request = row.workbench_room;
        s_open_tab_request = row.default_tab;
        return;
    }
    char result[kDevStationResultCap] = {};
    const bool ok = row.invoke(row.context, result, sizeof(result));
    const char* detail = ok ? "ok" : "failed";
    if (ok && result[0] != '\0')
    {
        detail = result;
    }
    core::Log::Info("dev", "Dev Room custom station {} {}", row.id != nullptr ? row.id : "?",
                    detail);
}

bool TryEnterCustomStation(int room_id, int px, int py)
{
    const bool is_sub = room_id > layout::kGrandHallID;
    int auto_slot = 0;
    for (std::size_t i = 0; i < s_custom_stations.size(); ++i)
    {
        const runtime::DevRoomCustomStation& row = s_custom_stations[i].value;
        if (row.room_id != room_id)
        {
            continue;
        }
        const layout::GridPoint pt = ResolveCustomStationCoords(row, auto_slot, is_sub);
        const bool hit = is_sub ? (std::abs(px - pt.x) <= layout::kStationPadHalfExtent &&
                                   std::abs(py - pt.y) <= layout::kStationPadHalfExtent)
                                : (px == pt.x && py == pt.y);
        if (!hit)
        {
            continue;
        }
        const int key = kDevCustomStationLatchBase + static_cast<int>(i);
        if (s_station_latched != key)
        {
            s_station_latched = key;
            TriggerCustomStation(row);
        }
        return true;
    }
    return false;
}

bool TryEnterGrandHallDoorway(int px, int py)
{
    for (std::size_t i = 0; i < layout::kGrandHallDoorways.size(); ++i)
    {
        const layout::DoorwaySpec& doorway = layout::kGrandHallDoorways[i];
        if (!layout::DoorwayContains(doorway, px, py))
        {
            continue;
        }
        const int latch_key = kDevDoorwayLatchBase + static_cast<int>(i);
        if (s_station_latched != latch_key)
        {
            s_station_latched = latch_key;
            (void)EnterSubRoomInPlace(doorway.target_room_id, doorway.home_wing, doorway.return_pos,
                                      doorway.return_facing);
        }
        return true;
    }
    return false;
}

void UpdateGrandHallDoorwaysAndStations(int px, int py)
{
    if (TryEnterGrandHallDoorway(px, py))
    {
        return;
    }
    if (layout::FindNearbyNpc(layout::kGrandHallID, px, py) >= 0)
    {
        s_station_latched = -1;
        return;
    }
    for (std::size_t idx = 0; idx < layout::kBuiltInStations.size(); ++idx)
    {
        const WorldRoomStation& station = layout::kBuiltInStations[idx];
        if (!layout::StationPadContains(station, px, py))
        {
            continue;
        }
        const int latch_key = static_cast<int>(idx);
        if (s_station_latched != latch_key)
        {
            s_station_latched = latch_key;
            s_open_request = station.room;
            s_open_tab_request = -1;
            core::Log::Info("dev", "Dev Room station entered: {} (room {})", station.id,
                            station.room);
        }
        return;
    }
    if (!TryEnterWorldExtensionStation(px, py) &&
        !TryEnterCustomStation(layout::kGrandHallID, px, py))
    {
        s_station_latched = -1;
    }
}

bool TryEnterSubRoomBuiltInStation(int room_id, int px, int py)
{
    const layout::RoomSpec* spec = layout::FindRoomSpec(room_id);
    if (spec == nullptr)
    {
        return false;
    }
    for (int i = 0; i < spec->station_count; ++i)
    {
        const layout::RoomStationSpec& st = spec->stations[static_cast<std::size_t>(i)];
        if (!layout::RoomStationPadContains(st, px, py))
        {
            continue;
        }
        const int latch_key = kDevDoorwayLatchBase + 100 + i;
        if (s_station_latched != latch_key)
        {
            s_station_latched = latch_key;
            s_open_request = st.workbench_room;
            s_open_tab_request = st.default_tab;
            core::Log::Info("dev", "Dev Room sub-room station entered: {} (tab {})", st.id,
                            st.default_tab);
        }
        return true;
    }
    return false;
}

void UpdateSubRoomDoorwaysAndStations(int px, int py)
{
    if (layout::SubRoomReturnDoorwayContains(px, py))
    {
        if (s_station_latched != kDevReturnDoorLatchKey)
        {
            s_station_latched = kDevReturnDoorLatchKey;
            (void)ReturnToHallInPlace();
        }
        return;
    }
    const int room_id = s_runtime.fsm.ctx.active_room_id;
    if (layout::FindNearbyNpc(room_id, px, py) >= 0)
    {
        s_station_latched = -1;
        return;
    }
    if (!TryEnterSubRoomBuiltInStation(room_id, px, py) && !TryEnterCustomStation(room_id, px, py))
    {
        s_station_latched = -1;
    }
}

void UpdateWorldRoomStations()
{
    if (!s_dev_room_enabled || g_GameMode != GAME_MODE_FIELD || g_GameAreaId != kDevRoomAreaID ||
        !s_world_room_map_ready)
    {
        return;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    if (s_runtime.fsm.phase == layout::Phase::SubRoom)
    {
        UpdateSubRoomDoorwaysAndStations(px, py);
    }
    else if (s_runtime.fsm.phase == layout::Phase::GrandHall)
    {
        UpdateGrandHallDoorwaysAndStations(px, py);
    }
}

bool ClearWorldRoomHeights(u8* base, int cells)
{
    const std::size_t height_offset =
        static_cast<std::size_t>(g_AreaMapBundle.height_offset) * kDevAreaMapOffsetUnitBytes;
    if (height_offset + static_cast<std::size_t>(cells) > kDevWorldMapArenaBytes)
    {
        return false;
    }
    std::memset(base + height_offset, 0, static_cast<std::size_t>(cells));
    return true;
}

// The retail area 190 slot is unused. Its 100x80 empty map bundle is repurposed
// at runtime as a walkable plus-shaped Dev Room with five halls around a hub.
// NOLINTNEXTLINE(readability-function-size)
bool PrepareWorldRoomMap()
{
    if (g_AreaMapBundle.width != kDevWorldMapWidth || g_AreaMapBundle.height != kDevWorldMapHeight)
    {
        return false;
    }
    u8* const base = reinterpret_cast<u8*>(&g_AreaMapBundle);
    if (base == nullptr)
    {
        return false;
    }
    const int cells = kDevWorldMapWidth * kDevWorldMapHeight;
    const std::size_t grid_offset =
        static_cast<std::size_t>(g_AreaMapBundle.grid_offset) * kDevAreaMapOffsetUnitBytes;
    const std::size_t code_offset =
        static_cast<std::size_t>(g_AreaMapBundle.byte_code_offset) * kDevAreaMapOffsetUnitBytes;
    if (grid_offset + static_cast<std::size_t>(cells) * sizeof(u16) > kDevWorldMapArenaBytes ||
        code_offset + static_cast<std::size_t>(cells) > kDevWorldMapArenaBytes)
    {
        return false;
    }
    auto* grid = reinterpret_cast<u16*>(base + grid_offset);
    u8* codes = g_AreaMap.cell_codes;
    if (codes == nullptr)
    {
        codes = base + code_offset;
        g_AreaMap.cell_codes = codes;
    }
    // The unused area 190 bundle is a placeholder: clear stale corner heights,
    // floor codes and tile indices before painting the den floor.
    std::memset(base + kDevWorldCornerHeightOffset, 0,
                static_cast<std::size_t>(cells) * kDevWorldCornerHeightStride);
    ClearWorldRoomGrid(codes, grid, cells);

    const std::size_t tile_offset =
        grid_offset + (((static_cast<std::size_t>(cells) + 1U) / 2U) * sizeof(u32));
    if (tile_offset + ((static_cast<std::size_t>(layout::kTileMaxUsed) + 1U) * sizeof(u32)) >
        kDevWorldMapArenaBytes)
    {
        return false;
    }
    auto* tiles = reinterpret_cast<u32*>(base + tile_offset);
    PaintWorldRoomTiles(tiles);
    FillWorldRoomCells(codes, grid);
    OutlineWorldRoomWalls(codes, grid);
    // The stub bundle ends at the height table offset; zero the cell heights so
    // the engine's height sampler sees a flat floor instead of adjacent RAM.
    if (!ClearWorldRoomHeights(base, cells))
    {
        return false;
    }
    s_world_room_map_ready = true;
    return true;
}

void SaveLastFieldContextIfRetail()
{
    if (std::cmp_not_equal(g_GameLastAreaId, kDevRoomAreaID) && g_GameLastAreaId < AREA_COUNT)
    {
        s_runtime.fsm.ctx.saved_last_area_id = static_cast<int>(g_GameLastAreaId);
        s_runtime.fsm.ctx.saved_last_x = static_cast<int>(g_GameLastX);
        s_runtime.fsm.ctx.saved_last_y = static_cast<int>(g_GameLastY);
        s_runtime.fsm.ctx.saved_last_cell_type = static_cast<std::uint8_t>(g_GameLastCellType);
    }
}

void ResolveAreaChangeEntry(int area, u32& target_x, u32& target_y, u8& target_facing)
{
    target_x = static_cast<u32>(kDevAreaChangeEntry) << kDevPositionFixedShift;
    target_y = static_cast<u32>(kDevAreaChangeEntry) << kDevPositionFixedShift;
    target_facing = static_cast<u8>(kDevFacingRight);
    if (area == kDevRoomAreaID)
    {
        const bool returning_from_battle = s_runtime.fsm.phase == layout::Phase::Transitioning &&
                                           s_runtime.fsm.prev_phase == layout::Phase::BattlePreview;
        const layout::GridPoint spawn = returning_from_battle
                                            ? s_runtime.fsm.ctx.battle_return_position
                                            : layout::GridPoint{kDevWorldHubX, kDevWorldHubY};
        target_x = static_cast<u32>(spawn.x) << kDevPositionFixedShift;
        target_y = static_cast<u32>(spawn.y) << kDevPositionFixedShift;
        target_facing = static_cast<u8>(
            returning_from_battle ? s_runtime.fsm.ctx.battle_return_facing : layout::kFacingEast);
        return;
    }
    if (s_runtime.pending.kind == PendingKind::Return &&
        (s_runtime.pending.return_x != 0 || s_runtime.pending.return_y != 0))
    {
        target_x = static_cast<u32>(s_runtime.pending.return_x);
        target_y = static_cast<u32>(s_runtime.pending.return_y);
        target_facing = static_cast<u8>(s_runtime.pending.return_facing);
    }
}

void PrepareAreaChange(int area)
{
    if (area == kDevRoomAreaID && std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID))
    {
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(
                (int)g_GameAreaId, g_Game.members[0].pos.x.fixed, g_Game.members[0].pos.y.fixed,
                g_Game.members[0].pos.z.fixed, static_cast<std::uint8_t>(g_Game.members[0].facing));
            SaveLastFieldContextIfRetail();
        }
        // Area 190 ships no camera scripts; never carry a scroll script in.
        g_AreaScrollMode = 0U;
        g_AreaScrollStep = 0U;
    }
    u32 target_x = 0U;
    u32 target_y = 0U;
    u8 target_facing = 0U;
    ResolveAreaChangeEntry(area, target_x, target_y, target_facing);
    Game_RequestAreaChange((u16)area, target_x, target_y, target_facing);
}

void EnterPreparedArea(int area, bool apply_safe_cell)
{
    if (area != kDevRoomAreaID)
    {
        if (apply_safe_cell)
        {
            PlacePartyOnSafeCell();
            Area_InitMapRenderer();
        }
        return;
    }
    const bool returning_from_battle = s_runtime.fsm.phase == layout::Phase::Transitioning &&
                                       s_runtime.fsm.prev_phase == layout::Phase::BattlePreview;
    const layout::GridPoint spawn = returning_from_battle
                                        ? s_runtime.fsm.ctx.battle_return_position
                                        : layout::GridPoint{kDevWorldHubX, kDevWorldHubY};
    const std::uint8_t facing =
        returning_from_battle ? s_runtime.fsm.ctx.battle_return_facing : layout::kFacingEast;
    if (RebuildActiveWorldRoomMap(spawn.x, spawn.y, facing))
    {
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(-1, 0, 0, 0);
        }
        if (s_runtime.fsm.phase == layout::Phase::Transitioning)
        {
            (void)s_runtime.fsm.CompleteTransition();
        }
        s_runtime.battle_preview_started = false;
        s_runtime.battle_preview_ticks = 0;
        return;
    }
    core::Log::Warn("dev", "world room bundle unavailable in area {}", area);
    ResetWorldRoomState();
}

bool StepAreaWarp(int area, bool apply_safe_cell = true)
{
    if (std::cmp_not_equal(g_GameAreaId, area))
    {
        if (FieldIdle())
        {
            PrepareAreaChange(area);
        }
        return false;
    }
    if (!FieldIdle())
    {
        return false;
    }
    EnterPreparedArea(area, apply_safe_cell);
    return true;
}

void ClearPending()
{
    s_runtime.pending = {};
}

void QueuePending(PendingKind kind, int area, int formation, int encounter, int character_id)
{
    s_runtime.pending = {};
    s_runtime.pending.kind = kind;
    s_runtime.pending.area = area;
    s_runtime.pending.formation = formation;
    s_runtime.pending.encounter = encounter;
    s_runtime.pending.character_id = character_id;
    s_runtime.pending.ticks = 0;
}

bool QueueWarp(int area)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT)
    {
        return false;
    }
    QueuePending(PendingKind::Warp, area, 0, 0, 0);
    return true;
}

bool EnterWorldRoom()
{
    if (g_GameMode != GAME_MODE_FIELD || s_runtime.pending.kind != PendingKind::None)
    {
        core::Log::Warn("dev", "Cannot enter Dev Room hall outside idle field (mode {})",
                        static_cast<int>(g_GameMode));
        return false;
    }
    if (std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID) &&
        s_runtime.fsm.phase != layout::Phase::Inactive)
    {
        ResetWorldRoomState();
    }
    return QueueWarp(kDevRoomAreaID);
}

bool ExitWorldRoom()
{
    if (g_GameMode != GAME_MODE_FIELD || s_runtime.pending.kind != PendingKind::None ||
        std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID) || !s_runtime.fsm.IsInDevRoom())
    {
        return false;
    }
    int return_area = s_runtime.fsm.ctx.return_field_area;
    if (return_area < 0 || return_area >= AREA_COUNT || return_area == kDevRoomAreaID)
    {
        return_area = s_runtime.fsm.ctx.saved_last_area_id;
    }
    if (return_area < 0 || return_area >= AREA_COUNT || return_area == kDevRoomAreaID)
    {
        return false;
    }
    QueuePending(PendingKind::Return, return_area, 0, 0, 0);
    s_runtime.pending.return_x = s_runtime.fsm.ctx.return_field_x;
    s_runtime.pending.return_y = s_runtime.fsm.ctx.return_field_y;
    s_runtime.pending.return_z = s_runtime.fsm.ctx.return_field_z;
    s_runtime.pending.return_facing = s_runtime.fsm.ctx.return_field_facing;
    s_runtime.pending.saved_last_area_id = s_runtime.fsm.ctx.saved_last_area_id;
    s_runtime.pending.saved_last_x = s_runtime.fsm.ctx.saved_last_x;
    s_runtime.pending.saved_last_y = s_runtime.fsm.ctx.saved_last_y;
    s_runtime.pending.saved_last_cell_type = s_runtime.fsm.ctx.saved_last_cell_type;
    s_world_entrances[static_cast<std::size_t>(return_area)].armed = false;
    ClearSpawnedDevRoomNpcs();
    (void)s_runtime.fsm.BeginExitToField();
    return true;
}

void BookmarkBattlePreviewIfInDevRoom()
{
    if (!s_runtime.fsm.IsInDevRoom())
    {
        return;
    }
    const layout::GridPoint cur{g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift,
                                g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift};
    const auto facing = static_cast<std::uint8_t>(g_Game.members[0].facing);
    if (s_runtime.fsm.BeginBattlePreview(cur, facing) && s_runtime.fsm.CompleteTransition())
    {
        s_runtime.battle_preview_started = false;
        s_runtime.battle_preview_ticks = 0;
    }
}

// ---- Queued action validation and direct state edits -------------------------

const DevScriptedCatalog* ScriptedCatalogEntry(int encounter)
{
    if (encounter <= 0 || encounter >= BATTLE_ENC_COUNT)
    {
        return nullptr;
    }
    for (const DevScriptedCatalog& row : kDevScriptedEncounters)
    {
        if (row.id == encounter)
        {
            return &row;
        }
    }
    return nullptr;
}

const bof3::EmiTocEntry* FindEncounterBlockEntry(const std::vector<bof3::EmiTocEntry>& toc,
                                                 std::size_t archive_size);

std::optional<std::vector<std::uint8_t>> LoadAreaArchive(int area,
                                                         std::vector<bof3::EmiTocEntry>& toc)
{
    if (s_disc == nullptr || area < 0 || area >= AREA_COUNT)
    {
        return std::nullopt;
    }
    const int world = std::min(area / kDevBaseWorldAreas, kDevLastWorld);
    char path[kDevEmiPathCap] = {};
    std::snprintf(path, sizeof(path), "BIN/WORLD%02d/AREA%03d.EMI", world, area);
    std::optional<std::vector<std::uint8_t>> archive = s_disc->ReadFile(path);
    if (!archive || !bof3::ParseEmiToc(*archive, toc))
    {
        return std::nullopt;
    }
    return archive;
}

bool LoadEncounterBlockIntoRam(int area)
{
    std::vector<bof3::EmiTocEntry> toc;
    const auto archive = LoadAreaArchive(area, toc);
    if (!archive)
    {
        return false;
    }
    const bof3::EmiTocEntry* block = FindEncounterBlockEntry(toc, archive->size());
    if (block == nullptr)
    {
        return false;
    }
    const u8* src = archive->data() + block->data_offset;
    std::memcpy(ENCOUNTER_FORMATIONS, src,
                static_cast<std::size_t>(kDevFormationSlots) * sizeof(EncounterFormation));
    std::memcpy(ENCOUNTER_ENEMIES, src + kDevEncounterEnemiesOffset,
                static_cast<std::size_t>(kDevEnemyRecordSlots) * sizeof(Enemy));
    return true;
}

bool LaunchInArenaEncounter(int encounter, int area)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return false;
    }
    if (!LoadEncounterBlockIntoRam(area))
    {
        return false;
    }
    BookmarkBattlePreviewIfInDevRoom();
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, encounter);
    Game_BattleStartScripted(static_cast<u8>(encounter));
    return true;
}

bool QueueEncounter(int encounter)
{
    if (g_GameMode != GAME_MODE_FIELD || encounter <= 0 || encounter >= BATTLE_ENC_COUNT)
    {
        return false;
    }
    const DevScriptedCatalog* row = ScriptedCatalogEntry(encounter);
    if (row == nullptr)
    {
        return false;
    }
    if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID) &&
        LaunchInArenaEncounter(encounter, row->area))
    {
        return true;
    }
    BookmarkBattlePreviewIfInDevRoom();
    QueuePending(PendingKind::Encounter, row->area, 0, encounter, 0);
    return true;
}

bool QueueFormation(int area, int formation)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT || formation < 0 ||
        formation >= kDevFormationSlots)
    {
        return false;
    }
    BookmarkBattlePreviewIfInDevRoom();
    QueuePending(PendingKind::Formation, area, formation, 0, 0);
    return true;
}

int CharacterIDForIndex(int index)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return -1;
    }
    return (int)g_SaveData.characters[index].character_id;
}

bool QueueCharacter(int index, PendingKind kind)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    const int id = CharacterIDForIndex(index);
    if (id == CHAR_ID_BLANK)
    {
        return false;
    }
    QueuePending(kind, 0, 0, 0, id);
    return true;
}

void SyncCharacterMirror(int index)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return;
    }
    const Character* src = &g_SaveData.characters[index];
    for (int slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
    {
        if (std::cmp_less(slot, g_Game.party_size) &&
            g_Game.members[slot].character_index == (u8)index)
        {
            g_Game.members[slot].chr = *src;
        }
    }
}

void DecodeCharacterName(const Character& chr, char* out, std::size_t cap)
{
    bof3::DecodeRecordName(chr.name, CHARACTER_NAME_LENGTH, out, cap);
}

const std::vector<CatalogEnemy>& EnemyCatalog();

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void RebuildLiveEnemies(int area)
{
    s_live_enemies.clear();
    if (area < 0 || !FieldDataLoaded())
    {
        return;
    }
    for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
    {
        const Enemy& enemy = ENCOUNTER_ENEMIES[slot];
        CatalogEnemy row{};
        DecodeEnemyName(enemy, row.name, sizeof(row.name));
        if (row.name[0] == '\0')
        {
            continue;
        }
        row.id = (int)enemy.enemy_id.value;
        row.area = area;
        row.slot = slot;
        row.formation = -1;
        for (int f = 0; f < kDevFormationSlots; ++f)
        {
            for (int s = 0; s < ENCOUNTER_ENEMY_COUNT; ++s)
            {
                if (ENCOUNTER_FORMATIONS[f].enemies[s] == (u8)slot)
                {
                    row.formation = f;
                    break;
                }
            }
            if (row.formation >= 0)
            {
                break;
            }
        }
        row.level = (int)enemy.level;
        row.hp = (int)enemy.hp;
        row.ap = (int)enemy.ap;
        row.exp = (int)enemy.exp;
        row.zenny = (int)enemy.zenny;
        row.power = (int)enemy.power;
        row.defense = (int)enemy.defense;
        row.agility = (int)enemy.agility;
        row.intelligence = (int)enemy.intelligence;
        const s32 drop = (s32)enemy.drops[0].item;
        if (drop != 0)
        {
            const int category = drop >> 8;
            const int id = drop & 0xFF;
            DecodeItemName(category, id, row.drop_name, sizeof(row.drop_name));
        }
        s_live_enemies.push_back(row);
    }
}

const std::vector<CatalogEnemy>& EnemyCatalog()
{
    if (!s_disc_enemies.empty())
    {
        return s_disc_enemies;
    }
    const int area = FieldDataLoaded() ? (int)g_GameAreaId : -1;
    if (!s_live_enemies_ready || s_live_enemy_area != area)
    {
        s_live_enemies_ready = true;
        s_live_enemy_area = area;
        RebuildLiveEnemies(area);
    }
    return s_live_enemies;
}

const CatalogEnemy* CurrentCatalogEnemy(int index)
{
    const std::vector<CatalogEnemy>& list = EnemyCatalog();
    if (index < 0 || std::cmp_greater_equal(index, list.size()))
    {
        return nullptr;
    }
    return &list[(std::size_t)index];
}

const bof3::EmiTocEntry* FindEncounterBlockEntry(const std::vector<bof3::EmiTocEntry>& toc,
                                                 std::size_t archive_size)
{
    constexpr std::uint32_t kEncounterAddress = 0x800E4000U;
    for (const bof3::EmiTocEntry& entry : toc)
    {
        if (entry.type == 0 && entry.load_arg == kEncounterAddress &&
            entry.size >= (std::uint32_t)kDevEncounterBlockBytes &&
            std::cmp_less_equal(entry.data_offset + entry.size, archive_size))
        {
            return &entry;
        }
    }
    return nullptr;
}

int FindEnemyFormation(const EncounterFormation* formations, int slot)
{
    for (int f = 0; f < kDevFormationSlots; ++f)
    {
        for (const u8 enemy_index : formations[f].enemies)
        {
            if (enemy_index == (u8)slot)
            {
                return f;
            }
        }
    }
    return -1;
}

bool IsDuplicateCatalogEnemy(const CatalogEnemy& row)
{
    return std::ranges::any_of(s_disc_enemies,
                               [&row](const CatalogEnemy& existing)
                               {
                                   return existing.id == row.id &&
                                          std::strcmp(existing.name, row.name) == 0 &&
                                          existing.level == row.level && existing.hp == row.hp &&
                                          existing.power == row.power &&
                                          existing.defense == row.defense;
                               });
}

void CollectAreaEnemies(int area, const u8* block, CatalogAsset& asset)
{
    const auto* formations = reinterpret_cast<const EncounterFormation*>(block);
    const auto* enemies = reinterpret_cast<const Enemy*>(block + kDevEncounterEnemiesOffset);
    for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
    {
        const Enemy& enemy = enemies[slot];
        CatalogEnemy row{};
        DecodeEnemyName(enemy, row.name, sizeof(row.name));
        if (row.name[0] == '\0')
        {
            continue;
        }
        ++asset.enemies;
        row.id = (int)enemy.enemy_id.value;
        row.area = area;
        row.slot = slot;
        row.formation = FindEnemyFormation(formations, slot);
        row.level = (int)enemy.level;
        row.hp = (int)enemy.hp;
        row.ap = (int)enemy.ap;
        row.exp = (int)enemy.exp;
        row.zenny = (int)enemy.zenny;
        row.power = (int)enemy.power;
        row.defense = (int)enemy.defense;
        row.agility = (int)enemy.agility;
        row.intelligence = (int)enemy.intelligence;
        const s32 drop = (s32)enemy.drops[0].item;
        if (drop != 0)
        {
            constexpr int kDropCategoryShift = 8;
            constexpr int kDropIDMask = 0xFF;
            DecodeItemName(drop >> kDropCategoryShift, drop & kDropIDMask, row.drop_name,
                           sizeof(row.drop_name));
        }
        if (!IsDuplicateCatalogEnemy(row))
        {
            s_disc_enemies.push_back(row);
        }
    }
}

void LoadDiscCatalog(psx::IDiscSource* disc)
{
    s_disc = disc;
    if (disc == nullptr || s_disc_catalog_loaded)
    {
        return;
    }
    s_disc_catalog_loaded = true;
    s_disc_enemies.clear();
    s_disc_assets.clear();
    const std::string serial(disc->DataSerial());
    const std::string disc_text = disc->Describe();
    CopyText(s_disc_serial, sizeof(s_disc_serial), serial.c_str());
    CopyText(s_disc_text, sizeof(s_disc_text), disc_text.c_str());
    for (int area = 0; area < AREA_COUNT; ++area)
    {
        const int world = std::min(area / kDevBaseWorldAreas, kDevLastWorld);
        char path[kDevEmiPathCap] = {};
        std::snprintf(path, sizeof(path), "BIN/WORLD%02d/AREA%03d.EMI", world, area);
        const std::optional<std::vector<std::uint8_t>> archive = disc->ReadFile(path);
        if (!archive)
        {
            continue;
        }
        std::vector<bof3::EmiTocEntry> toc;
        if (!bof3::ParseEmiToc(*archive, toc))
        {
            continue;
        }
        CatalogAsset asset{};
        asset.area = area;
        asset.size = (int)archive->size();
        asset.entries = (int)toc.size();
        CopyText(asset.path, sizeof(asset.path), path);
        if (const bof3::EmiTocEntry* block_entry = FindEncounterBlockEntry(toc, archive->size());
            block_entry != nullptr)
        {
            CollectAreaEnemies(area, archive->data() + block_entry->data_offset, asset);
        }
        s_disc_assets.push_back(asset);
    }
}

int DevRoomAreaCount()
{
    return AREA_COUNT;
}

bool DevRoomArea(int index, runtime::DevRoomArea& out)
{
    if (index < 0 || index >= AREA_COUNT)
    {
        return false;
    }
    out = {};
    out.id = index;
    CopyText(out.name, sizeof(out.name), kDevAreaNames[index]);
    return true;
}

int DevRoomScriptedCount()
{
    return BATTLE_ENC_COUNT;
}

bool DevRoomScripted(int id, runtime::DevRoomEncounter& out)
{
    const DevScriptedCatalog* row = ScriptedCatalogEntry(id);
    if (row == nullptr)
    {
        return false;
    }
    out = {};
    out.id = id;
    out.area = row->area;
    out.boss_slot = (int)s_BattleEncounters[id].boss_slot;
    CopyText(out.name, sizeof(out.name), row->label);
    return true;
}

int DevRoomFormationCount()
{
    return FieldDataLoaded() ? kDevFormationSlots : 0;
}

bool DevRoomFormation(int index, runtime::DevRoomFormation& out)
{
    if (index < 0 || index >= kDevFormationSlots || !FieldDataLoaded())
    {
        return false;
    }
    out = {};
    out.index = index;
    out.weight = (int)ENCOUNTER_FORMATIONS[index].weight;
    out.count = 0;
    for (int slot = 0; slot < ENCOUNTER_ENEMY_COUNT; ++slot)
    {
        const u8 enemy_index = ENCOUNTER_FORMATIONS[index].enemies[slot];
        if (enemy_index < kDevEnemyRecordSlots)
        {
            DecodeEnemyName(ENCOUNTER_ENEMIES[enemy_index], out.enemies[slot],
                            sizeof(out.enemies[slot]));
            if (out.enemies[slot][0] != '\0')
            {
                ++out.count;
                continue;
            }
        }
        CopyText(out.enemies[slot], sizeof(out.enemies[slot]), "(empty)");
    }
    return true;
}

int DevRoomItemCount(int category)
{
    return ItemCategoryLimit(category);
}

bool DevRoomItem(int category, int id, runtime::DevRoomItem& out)
{
    if (!ValidItemRecord(category, id))
    {
        return false;
    }
    out = {};
    out.category = category;
    out.id = id;
    int count = InventoryEdit(category, id, -1);
    count = std::max(count, 0);
    out.count = count;
    DecodeItemName(category, id, out.name, sizeof(out.name));
    return true;
}

int DevRoomAbilityCount()
{
    return ABILITY_COUNT;
}

bool DevRoomAbility(int id, runtime::DevRoomAbility& out)
{
    if (id <= 0 || id >= ABILITY_COUNT)
    {
        return false;
    }
    out = {};
    out.id = id;
    const volatile Ability& ability = g_Abilities[id];
    out.type = (int)(ability.type & (u8)kDevAbilityTypeMask);
    out.element = (int)ability.element;
    out.cost = (int)ability.cost;
    out.power = (int)ability.power;
    bof3::DecodeRecordName(const_cast<const u8*>(&ability.name[0]), ABILITY_NAME_LENGTH, out.name,
                           sizeof(out.name));
    return true;
}

int DevRoomCharacterCount()
{
    return CHAR_INDEX_COUNT;
}

bool DevRoomCharacter(int index, runtime::DevRoomCharacter& out)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    out = {};
    const Character& chr = g_SaveData.characters[index];
    out.index = index;
    out.id = (int)chr.character_id;
    out.level = (int)chr.level;
    out.hp = (int)chr.hp;
    out.max_hp = (int)chr.stats.max_hp;
    out.ap = (int)chr.ap;
    out.max_ap = (int)chr.stats.max_ap;
    out.active = false;
    for (int slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
    {
        if (std::cmp_less(slot, g_Game.party_size) &&
            g_Game.members[slot].character_index == (u8)index)
        {
            out.active = true;
            break;
        }
    }
    DecodeCharacterName(chr, out.name, sizeof(out.name));
    return true;
}

bool DevRoomBattleState(runtime::DevRoomBattleState& out)
{
    out = {};
    out.area = (int)g_GameAreaId;
    const bool live = g_GameMode == GAME_MODE_BATTLE &&
                      g_GameEntrySubstate <= kDevBattleUpdateStep &&
                      g_Battle.phase.mode <= BATTLE_MODE_RESULT;
    if (!live)
    {
        return true;
    }
    out.active = true;
    out.encounter = (int)g_Battle.encounter;
    out.round = (int)g_Battle.round;
    out.party_count = (int)g_Battle.party_count;
    out.enemy_count = (int)g_Battle.enemy_count;
    return true;
}

int DevRoomBattleSlots(runtime::DevRoomBattleSlot* out, int capacity)
{
    if (out == nullptr || capacity <= 0)
    {
        return 0;
    }
    int count = 0;
    const int party_count = std::min((int)g_Battle.party_count, BATTLE_PARTY_CHARACTERS_COUNT);
    for (int slot = 0; slot < party_count && count < capacity; ++slot)
    {
        const Character& chr = g_Game.members[slot].chr;
        runtime::DevRoomBattleSlot& row = out[count++];
        row = {};
        row.slot = slot;
        row.party = true;
        row.hp = (int)chr.hp;
        row.max_hp = (int)chr.stats.max_hp;
        row.ap = (int)chr.ap;
        row.max_ap = (int)chr.stats.max_ap;
        DecodeCharacterName(chr, row.name, sizeof(row.name));
    }
    const int enemy_count = std::min((int)g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
    for (int i = 0; i < enemy_count && count < capacity; ++i)
    {
        const EnemyBattler& enemy = g_BattleEnemyBattlers[i];
        runtime::DevRoomBattleSlot& row = out[count++];
        row = {};
        row.slot = BATTLE_PARTY_CHARACTERS_COUNT + i;
        row.party = false;
        row.hp = (int)enemy.hp;
        row.max_hp = (int)enemy.stats.max_hp;
        row.ap = (int)enemy.ap;
        row.max_ap = (int)enemy.stats.max_ap;
        bof3::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, row.name, sizeof(row.name));
    }
    return count;
}

bool DevRoomWarpArea(int area)
{
    return QueueWarp(area);
}

bool DevRoomFightFormation(int area, int formation)
{
    return QueueFormation(area, formation);
}

bool DevRoomFightEncounter(int encounter)
{
    return QueueEncounter(encounter);
}

bool DevRoomGiveItem(int category, int item, int count)
{
    if (!ValidItemRecord(category, item))
    {
        return false;
    }
    return InventoryEdit(category, item, count) >= 0;
}

bool DevRoomGiveAllItems()
{
    for (int category = ITEM_CATEGORY_ITEM; category <= ITEM_CATEGORY_VITAL; ++category)
    {
        const int limit = ItemCategoryLimit(category);
        for (int id = 1; id < limit; ++id)
        {
            const int count = category == ITEM_CATEGORY_VITAL ? 1 : 255;
            if (InventoryEdit(category, id, count) < 0)
            {
                return false;
            }
        }
    }
    return true;
}

bool LearnAbilityFor(int character_index, int ability_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || ability_id <= 0 ||
        ability_id >= ABILITY_COUNT)
    {
        return false;
    }
    u8* list = Char_GetAbilities((u8)character_index, (u8)ability_id, 0);
    if (list == nullptr)
    {
        return false;
    }
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        if (list[i] == (u8)ability_id)
        {
            return true;
        }
    }
    s32 added = Char_AbilityAdd(ability_id, character_index, 0, 0);
    if (added == 0)
    {
        added = Char_AbilityAdd(ability_id, character_index, 1, 0);
    }
    if (added == 0)
    {
        return false;
    }
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomLearnAbility(int character_index, int ability_id)
{
    return LearnAbilityFor(character_index, ability_id);
}

bool DevRoomEquipAbility(int character_index, int ability_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || ability_id <= 0 ||
        ability_id >= ABILITY_COUNT)
    {
        return false;
    }
    u8* list = Char_GetAbilities((u8)character_index, (u8)ability_id, 0);
    if (list == nullptr)
    {
        return false;
    }
    list[0] = (u8)ability_id;
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomClearAbilities(int character_index)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    std::memset(&g_SaveData.characters[character_index].abilities, 0,
                sizeof(g_SaveData.characters[character_index].abilities));
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomClearSkillNote()
{
    std::memset(g_SaveData.ability_stock, 0, sizeof(g_SaveData.ability_stock));
    return true;
}

bool DevRoomSetLevel(int character_index, int level)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    return PartyEditorSetLevel(character_index, level) != 0;
}

bool DevRoomJoinCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Join);
}

bool DevRoomRemoveCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Remove);
}

bool DevRoomHealParty()
{
    for (auto& chr : g_SaveData.characters)
    {
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    for (auto& member : g_Game.members)
    {
        Character& chr = member.chr;
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

bool DevRoomRefillPartyAp()
{
    for (auto& chr : g_SaveData.characters)
    {
        if (chr.stats.max_hp > 0)
        {
            chr.ap = chr.stats.max_ap;
        }
    }
    for (auto& member : g_Game.members)
    {
        Character& chr = member.chr;
        if (chr.stats.max_hp > 0)
        {
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

bool DevRoomMaxZenny()
{
    PartyEditorWriteZenny(kDevZennyMax);
    return true;
}

bool DevRoomUnlockGenes()
{
    g_SaveData.found_genes = (u32)kDevGenesMask;
    return true;
}

bool DevRoomSetEnemyHp(int enemy_slot, int hp)
{
    if (enemy_slot < 0 || std::cmp_greater_equal(enemy_slot, g_Battle.enemy_count) ||
        enemy_slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return false;
    }
    EnemyBattler& enemy = g_BattleEnemyBattlers[enemy_slot];
    hp = std::clamp(hp, 0, kDevMaxEnemyHp);
    enemy.hp = (u16)hp;
    return true;
}

bool DevRoomWarpAreaAt(int area, int x, int y)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT || x < 0 || y < 0)
    {
        return false;
    }
    QueuePending(PendingKind::Return, area, 0, 0, 0);
    s_runtime.pending.return_x = (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    s_runtime.pending.return_y = (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    s_runtime.pending.return_z = g_Game.members[0].pos.z.fixed;
    return true;
}

bool DevRoomSetBgm(int bgm_id)
{
    if (bgm_id < 0 || bgm_id > kDevMaxBgmID)
    {
        return false;
    }
    if (bgm_id == BGM_NONE) // NOLINT(misc-include-cleaner)
    {
        if (g_SaveData.snd_bgm_id != BGM_NONE) // NOLINT(misc-include-cleaner)
        {
            SND_BGMFadeOut(g_SaveData.snd_bgm_id, 0, // NOLINT(misc-include-cleaner)
                           BGM_CUE_SHAPE_DEFAULT); // NOLINT(misc-include-cleaner)
            g_SaveData.snd_bgm_id = BGM_NONE; // NOLINT(misc-include-cleaner)
        }
        return true;
    }
    SND_BGMPlay(bgm_id, BGM_CUE_LEVEL_DEFAULT, // NOLINT(misc-include-cleaner)
                BGM_CUE_SHAPE_DEFAULT); // NOLINT(misc-include-cleaner)
    return true;
}

bool DevRoomSetEncounterSteps(int steps)
{
    if (steps < 0)
    {
        return false;
    }
    g_ScenarioState.last_encounter_steps = static_cast<u16>(std::min(steps, kDevMaxEncounterSteps));
    return true;
}

bool DevRoomSetPartyStats(int character_index, int hp, int ap)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    Character& chr = g_SaveData.characters[character_index];
    if (hp >= 0)
    {
        chr.hp = static_cast<u16>(std::clamp(hp, 0, static_cast<int>(chr.stats.max_hp)));
    }
    if (ap >= 0)
    {
        chr.ap = static_cast<u16>(std::clamp(ap, 0, static_cast<int>(chr.stats.max_ap)));
    }
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomSetZenny(int amount)
{
    if (amount < 0)
    {
        return false;
    }
    PartyEditorWriteZenny(std::min(static_cast<unsigned>(amount), kDevZennyMax));
    return true;
}

bool DevRoomSetBattleAllEnemiesHp(int hp)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.enemy_count <= 0)
    {
        return false;
    }
    const u16 clamped = static_cast<u16>(std::clamp(hp, 0, kDevMaxEnemyHp));
    const int count = std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        g_BattleEnemyBattlers[slot].hp = clamped;
    }
    return true;
}

bool DevRoomSetBattlePartyFull()
{
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return false;
    }
    const int count = std::clamp(static_cast<int>(g_Game.party_size), 1, PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        Character& chr = g_Game.members[slot].chr;
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

int DevRoomHallStationCount()
{
    return static_cast<int>(layout::kBuiltInStations.size());
}

bool DevRoomHallStation(int index, runtime::DevRoomWorldStation& out)
{
    if (index < 0 || std::cmp_greater_equal(index, layout::kBuiltInStations.size()))
    {
        return false;
    }
    const auto& src = layout::kBuiltInStations[static_cast<std::size_t>(index)];
    out = {};
    out.id = src.id;
    out.room = src.room;
    out.x = src.x;
    out.y = src.y;
    out.label = src.label;
    out.detail = src.detail;
    return true;
}

void RecordNearbyHUDStation(runtime::DevRoomHUDSnapshot& out, const runtime::DevRoomHUDStation& dst,
                            int px, int py, int& best_dist_sq)
{
    const int dx = dst.x - px;
    const int dy = dst.y - py;
    const int dist_sq = (dx * dx) + (dy * dy);
    if (std::abs(dx) <= 2 && std::abs(dy) <= 2 && dist_sq < best_dist_sq)
    {
        best_dist_sq = dist_sq;
        out.nearby_station_index = out.station_count;
        CopyText(out.nearby_label, sizeof(out.nearby_label), dst.label);
        CopyText(out.nearby_detail, sizeof(out.nearby_detail), dst.detail);
    }
}

void AppendProviderHUDStations(const runtime::DevRoomWorldExtension& provider,
                               runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq,
                               int& auto_slot)
{
    const int count = std::max(0, provider.count(provider.context));
    for (int index = 0; index < count && out.station_count < runtime::kDevRoomMaxHUDStations;
         ++index)
    {
        runtime::DevRoomWorldStation row{};
        if (!provider.station(provider.context, index, row))
        {
            continue;
        }
        const layout::GridPoint pt = ResolveWorldStationCoords(row, auto_slot);
        runtime::DevRoomHUDStation& dst = out.stations[out.station_count];
        dst.x = pt.x;
        dst.y = pt.y;
        dst.room = row.room;
        dst.is_modder = true;
        CopyText(dst.label, sizeof(dst.label), row.label != nullptr ? row.label : "Mod Station");
        CopyText(dst.detail, sizeof(dst.detail),
                 row.detail != nullptr ? row.detail : "Modder Wing extension");
        RecordNearbyHUDStation(out, dst, px, py, best_dist_sq);
        ++out.station_count;
    }
}

void AppendExtensionHUDStations(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    int auto_slot = 0;
    for (int i = 0;
         i < DevRoomWorldExtensionCount() && out.station_count < runtime::kDevRoomMaxHUDStations;
         ++i)
    {
        runtime::DevRoomWorldExtension provider{};
        if (!DevRoomWorldExtensionAt(i, provider) || provider.count == nullptr ||
            provider.station == nullptr)
        {
            continue;
        }
        AppendProviderHUDStations(provider, out, px, py, best_dist_sq, auto_slot);
    }
}

void RecordNearbyHUDPrompt(runtime::DevRoomHUDSnapshot& out, int px, int py, int tx, int ty,
                           const char* label, const char* detail, int station_index,
                           int& best_dist_sq)
{
    const int dx = tx - px;
    const int dy = ty - py;
    const int dist_sq = (dx * dx) + (dy * dy);
    if (std::abs(dx) <= 2 && std::abs(dy) <= 2 && dist_sq < best_dist_sq)
    {
        best_dist_sq = dist_sq;
        out.nearby_station_index = station_index;
        CopyText(out.nearby_label, sizeof(out.nearby_label), label);
        CopyText(out.nearby_detail, sizeof(out.nearby_detail), detail);
    }
}

void AppendGrandHallDoorways(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    for (const layout::DoorwaySpec& dw : layout::kGrandHallDoorways)
    {
        if (out.doorway_count >= runtime::kDevRoomMaxHUDDoorways)
        {
            break;
        }
        runtime::DevRoomHUDDoorway& dst = out.doorways[out.doorway_count++];
        dst.x = dw.pos.x;
        dst.y = dw.pos.y;
        dst.target_room_id = dw.target_room_id;
        dst.accent_rgba = dw.accent_rgba;
        dst.is_return = false;
        dst.is_retail_preview = dw.is_retail_preview;
        CopyText(dst.label, sizeof(dst.label), dw.label);
        const char* detail = dw.is_retail_preview ? "Step in for retail warp preview"
                                                  : "Step in to enter content room";
        RecordNearbyHUDPrompt(out, px, py, dw.pos.x, dw.pos.y, dw.label, detail, -1, best_dist_sq);
    }
}

void AppendGrandHallStations(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    for (const auto& src : layout::kBuiltInStations)
    {
        if (out.station_count >= runtime::kDevRoomMaxHUDStations)
        {
            break;
        }
        runtime::DevRoomHUDStation& dst = out.stations[out.station_count];
        dst.x = src.x;
        dst.y = src.y;
        dst.room = src.room;
        dst.is_modder = false;
        CopyText(dst.label, sizeof(dst.label), src.label);
        CopyText(dst.detail, sizeof(dst.detail), src.detail);
        RecordNearbyHUDStation(out, dst, px, py, best_dist_sq);
        ++out.station_count;
    }
}

void FillGrandHallHUDSnapshot(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    out.return_pad_x = (kDevWorldPadX0 + kDevWorldPadX1) / 2;
    out.return_pad_y = (kDevWorldPadY0 + kDevWorldPadY1) / 2;
    out.has_return_doorway = false;
    CopyText(out.room_name, sizeof(out.room_name), "Grand Hall");
    CopyText(out.room_subtitle, sizeof(out.room_subtitle), "3x3 hub with walk-in content rooms");
    if (const layout::RoomRect* room = layout::RoomAt(px, py); room != nullptr)
    {
        out.active_wing = room->wing_index;
        CopyText(out.wing_name, sizeof(out.wing_name), room->name);
        out.wing_color = room->minimap_rgba;
    }
    else
    {
        CopyText(out.wing_name, sizeof(out.wing_name), "Dev Room");
        out.wing_color = layout::kColorControlAccent;
    }
    AppendGrandHallStations(out, px, py, best_dist_sq);
    AppendExtensionHUDStations(out, px, py, best_dist_sq);
    AppendGrandHallDoorways(out, px, py, best_dist_sq);
    if (out.nearby_station_index < 0 && out.nearby_label[0] == '\0' &&
        layout::ReturnPadContains(px, py))
    {
        CopyText(out.nearby_label, sizeof(out.nearby_label), "Return Pad");
        CopyText(out.nearby_detail, sizeof(out.nearby_detail), "Press R to return to the field");
    }
}

void AppendSubRoomBuiltInStations(runtime::DevRoomHUDSnapshot& out, const layout::RoomSpec& spec,
                                  int px, int py, int& best_dist_sq)
{
    for (int i = 0; i < spec.station_count && out.station_count < runtime::kDevRoomMaxHUDStations;
         ++i)
    {
        const layout::RoomStationSpec& st = spec.stations[static_cast<std::size_t>(i)];
        runtime::DevRoomHUDStation& dst = out.stations[out.station_count];
        dst.x = st.x;
        dst.y = st.y;
        dst.room = st.workbench_room;
        dst.is_modder = false;
        CopyText(dst.label, sizeof(dst.label), st.label);
        CopyText(dst.detail, sizeof(dst.detail), st.detail);
        RecordNearbyHUDStation(out, dst, px, py, best_dist_sq);
        ++out.station_count;
    }
}

void AppendSubRoomCustomStations(runtime::DevRoomHUDSnapshot& out, int room_id, int px, int py,
                                 int& best_dist_sq)
{
    int auto_slot = 0;
    for (const CustomStationEntry& entry : s_custom_stations)
    {
        if (entry.value.room_id != room_id || out.station_count >= runtime::kDevRoomMaxHUDStations)
        {
            continue;
        }
        const layout::GridPoint pt = ResolveCustomStationCoords(entry.value, auto_slot, true);
        runtime::DevRoomHUDStation& dst = out.stations[out.station_count];
        dst.x = pt.x;
        dst.y = pt.y;
        dst.room = entry.value.workbench_room;
        dst.is_modder = true;
        CopyText(dst.label, sizeof(dst.label),
                 entry.value.label != nullptr ? entry.value.label : "Custom Station");
        CopyText(dst.detail, sizeof(dst.detail),
                 entry.value.detail != nullptr ? entry.value.detail : "Modder station");
        RecordNearbyHUDStation(out, dst, px, py, best_dist_sq);
        ++out.station_count;
    }
}

void FillSubRoomHUDSnapshot(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    const int room_id = s_runtime.fsm.ctx.active_room_id;
    out.active_room_id = room_id;
    out.return_wing = s_runtime.fsm.ctx.return_wing;
    out.has_return_doorway = true;
    out.return_doorway_x = layout::kSubRoomReturnX;
    out.return_doorway_y = layout::kSubRoomReturnY;
    out.return_pad_x = layout::kSubRoomReturnX;
    out.return_pad_y = layout::kSubRoomReturnY;
    if (const layout::RoomSpec* spec = layout::FindRoomSpec(room_id); spec != nullptr)
    {
        out.active_wing = spec->home_wing;
        out.wing_color = spec->accent_rgba;
        CopyText(out.wing_name, sizeof(out.wing_name), spec->name);
        CopyText(out.room_name, sizeof(out.room_name), spec->name);
        CopyText(out.room_subtitle, sizeof(out.room_subtitle), spec->subtitle);
        AppendSubRoomBuiltInStations(out, *spec, px, py, best_dist_sq);
    }
    else if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id); custom != nullptr)
    {
        out.active_wing = custom->home_wing;
        out.wing_color = custom->accent_rgba;
        CopyText(out.wing_name, sizeof(out.wing_name), custom->name);
        CopyText(out.room_name, sizeof(out.room_name), custom->name);
        CopyText(out.room_subtitle, sizeof(out.room_subtitle),
                 custom->subtitle != nullptr ? custom->subtitle : "Custom modder content room");
    }
    AppendSubRoomCustomStations(out, room_id, px, py, best_dist_sq);
    if (out.doorway_count < runtime::kDevRoomMaxHUDDoorways)
    {
        runtime::DevRoomHUDDoorway& ret = out.doorways[out.doorway_count++];
        ret.x = layout::kSubRoomReturnX;
        ret.y = layout::kSubRoomReturnY;
        ret.target_room_id = layout::kGrandHallID;
        ret.accent_rgba = layout::kColorReturnBeacon;
        ret.is_return = true;
        CopyText(ret.label, sizeof(ret.label), "Return to Grand Hall");
    }
    RecordNearbyHUDPrompt(out, px, py, layout::kSubRoomReturnX, layout::kSubRoomReturnY,
                          "Return Doorway", "Step on pad to return to Grand Hall", -1,
                          best_dist_sq);
}

bool DevRoomHUDSnapshotQuery(runtime::DevRoomHUDSnapshot& out)
{
    constexpr int kDevHUDMaxDistSq = 1000;
    out = runtime::DevRoomHUDSnapshot{};
    if (!s_dev_room_enabled || g_GameMode != GAME_MODE_FIELD || g_GameAreaId != kDevRoomAreaID)
    {
        return false;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    out.in_dev_room = true;
    out.phase = s_runtime.fsm.phase;
    out.player_x = px;
    out.player_y = py;
    int best_dist_sq = kDevHUDMaxDistSq;
    if (s_runtime.fsm.phase == layout::Phase::SubRoom)
    {
        FillSubRoomHUDSnapshot(out, px, py, best_dist_sq);
    }
    else
    {
        FillGrandHallHUDSnapshot(out, px, py, best_dist_sq);
    }
    const int room_id = s_runtime.fsm.phase == layout::Phase::SubRoom
                            ? s_runtime.fsm.ctx.active_room_id
                            : layout::kGrandHallID;
    const int nearby_npc = layout::FindNearbyNpc(room_id, px, py);
    if (nearby_npc >= 0)
    {
        const layout::DevRoomNpcSpec& npc =
            layout::kSanctuaryNpcs[static_cast<std::size_t>(nearby_npc)];
        out.has_nearby_npc = true;
        out.nearby_npc_index = nearby_npc;
        CopyText(out.nearby_npc_name, sizeof(out.nearby_npc_name), npc.name);
        CopyText(out.nearby_npc_role, sizeof(out.nearby_npc_role), npc.role);
    }
    return true;
}

runtime::DevRoomPhase DevRoomPhaseQuery()
{
    return s_runtime.fsm.phase;
}

int DevRoomActiveRoomIDQuery()
{
    return s_runtime.fsm.ctx.active_room_id;
}

int DevRoomRoomCountQuery()
{
    return static_cast<int>(layout::kContentRooms.size() + s_custom_rooms.size());
}

bool DevRoomRoomInfoQuery(int index, runtime::DevRoomCustomRoom& out)
{
    if (index < 0)
    {
        return false;
    }
    const auto idx = static_cast<std::size_t>(index);
    if (idx < layout::kContentRooms.size())
    {
        const layout::RoomSpec& spec = layout::kContentRooms[idx];
        out = {};
        out.id = spec.id;
        out.name = spec.name;
        out.subtitle = spec.subtitle;
        out.home_wing = spec.home_wing;
        out.workbench_room = spec.workbench_room;
        out.default_tab = spec.default_tab;
        out.accent_rgba = spec.accent_rgba;
        out.tile_color = spec.tile_color;
        return true;
    }
    const std::size_t custom_idx = idx - layout::kContentRooms.size();
    if (custom_idx < s_custom_rooms.size())
    {
        out = s_custom_rooms[custom_idx].value;
        return true;
    }
    return false;
}

bool DevRoomEnterRoom(int room_id)
{
    if (room_id == layout::kGrandHallID)
    {
        return ReturnToHallInPlace();
    }
    if (!RoomExists(room_id))
    {
        return false;
    }
    constexpr int kDevModderWingIndex = 8;
    int home_wing = kDevModderWingIndex;
    layout::GridPoint ret_pos{layout::kHubX, layout::kHubY};
    std::uint8_t ret_facing = layout::kFacingEast;
    if (const layout::DoorwaySpec* dw = layout::FindDoorwayForRoom(room_id); dw != nullptr)
    {
        home_wing = dw->home_wing;
        ret_pos = dw->return_pos;
        ret_facing = dw->return_facing;
    }
    else if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id); custom != nullptr)
    {
        home_wing = custom->home_wing;
        if (const layout::DoorwaySpec* wing_dw = layout::FindDoorwayForWing(home_wing);
            wing_dw != nullptr)
        {
            ret_pos = wing_dw->return_pos;
            ret_facing = wing_dw->return_facing;
        }
    }
    return EnterSubRoomInPlace(room_id, home_wing, ret_pos, ret_facing);
}

bool DevRoomReturnToHall()
{
    return ReturnToHallInPlace();
}

void DevRoomReset()
{
    ClearPending();
    ClearSpawnedDevRoomNpcs();
    ResetWorldRoomState();
    s_disc = nullptr;
    s_party_snapshot = {};
    s_open_request = -1;
    s_open_tab_request = -1;
    s_station_latched = -1;
    s_world_room_map_ready = false;
    for (WorldRoomEntrance& entrance : s_world_entrances)
    {
        entrance = {};
    }
    runtime::DevRoomClearExtensions();
    runtime::DevRoomClearWorldExtensions();
    runtime::DevRoomClearCustomRooms();
    runtime::DevRoomClearCustomStations();
}

void DevRoomLoadCatalog(psx::IDiscSource* disc)
{
    LoadDiscCatalog(disc);
}

int DevRoomEnemyCount()
{
    return (int)EnemyCatalog().size();
}

bool DevRoomEnemy(int index, runtime::DevRoomEnemy& out)
{
    const CatalogEnemy* row = CurrentCatalogEnemy(index);
    if (row == nullptr)
    {
        return false;
    }
    out = {};
    out.id = row->id;
    out.area = row->area;
    out.slot = row->slot;
    out.formation = row->formation;
    out.level = row->level;
    out.hp = row->hp;
    out.ap = row->ap;
    out.exp = row->exp;
    out.zenny = row->zenny;
    out.power = row->power;
    out.defense = row->defense;
    out.agility = row->agility;
    out.intelligence = row->intelligence;
    CopyText(out.name, sizeof(out.name), row->name);
    CopyText(out.drop_name, sizeof(out.drop_name), row->drop_name);
    return true;
}

int DevRoomShopCount()
{
    return SHOP_COUNT;
}

bool DevRoomShop(int index, runtime::DevRoomShop& out)
{
    if (index < 0 || index >= SHOP_COUNT)
    {
        return false;
    }
    out = {};
    out.id = index;
    out.item_count = std::min((int)g_GameShopStock[index].item_count, SHOP_STOCK_MAX);
    CopyText(out.name, sizeof(out.name), kDevShopNames[index]);
    return true;
}

int DevRoomShopStock(int shop, runtime::DevRoomShopItem* out, int capacity)
{
    if (shop < 0 || shop >= SHOP_COUNT || out == nullptr || capacity <= 0)
    {
        return -1;
    }
    const ShopStock& stock = g_GameShopStock[shop];
    const int count = std::min((int)stock.item_count, SHOP_STOCK_MAX);
    int filled = 0;
    for (int i = 0; i < count && filled < capacity; ++i)
    {
        const ShopStockItem& item = stock.slots[i];
        const int category = (int)item.item_type;
        const int id = (int)item.item_index;
        if (!ValidItemRecord(category, id))
        {
            continue;
        }
        runtime::DevRoomShopItem& row = out[filled++];
        row = {};
        row.category = category;
        row.id = id;
        DecodeItemName(category, id, row.name, sizeof(row.name));
    }
    return filled;
}

bool DevRoomGiveShopStock(int shop)
{
    if (shop < 0 || shop >= SHOP_COUNT)
    {
        return false;
    }
    const ShopStock& stock = g_GameShopStock[shop];
    const int count = std::min((int)stock.item_count, SHOP_STOCK_MAX);
    for (int i = 0; i < count; ++i)
    {
        const ShopStockItem& item = stock.slots[i];
        const int category = (int)item.item_type;
        const int id = (int)item.item_index;
        if (!ValidItemRecord(category, id))
        {
            continue;
        }
        const int amount = category == ITEM_CATEGORY_VITAL ? 1 : ITEM_STACK_MAX;
        if (InventoryEdit(category, id, amount) < 0)
        {
            return false;
        }
    }
    return true;
}

int DevRoomMasterCount()
{
    return MASTER_COUNT;
}

bool DevRoomMaster(int index, runtime::DevRoomMaster& out)
{
    if (index < 0 || index >= MASTER_COUNT)
    {
        return false;
    }
    out = {};
    const DevMasterCatalog& row = kDevMasters[index];
    out.id = index;
    out.hp_bonus = row.bonus[0];
    out.ap_bonus = row.bonus[1];
    out.power_bonus = row.bonus[2];
    out.defense_bonus = row.bonus[kDevBonusDefenseIndex];
    out.agility_bonus = row.bonus[kDevBonusAgilityIndex];
    out.intelligence_bonus = row.bonus[kDevBonusIntelligenceIndex];
    out.skill_count = 0;
    for (int i = 0; i < kDevRoomMasterSkillCount; ++i)
    {
        out.skill_level[i] = row.skill_level[i];
        out.skill_ability[i] = row.skill_ability[i];
        if (row.skill_ability[i] > 0 && row.skill_ability[i] < ABILITY_COUNT)
        {
            ++out.skill_count;
        }
    }
    CopyText(out.name, sizeof(out.name), row.name);
    return true;
}

bool DevRoomSetMaster(int character_index, int master_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || master_id < 0 ||
        master_id >= MASTER_COUNT)
    {
        return false;
    }
    PartyEditorSnapshot snapshot{};
    if (PartyEditorRead(character_index, &snapshot) == 0)
    {
        return false;
    }
    PartyEditorEdit edit{};
    edit.base_hp = snapshot.base_hp;
    edit.base_ap = snapshot.base_ap;
    edit.base_power = snapshot.base_power;
    edit.base_defense = snapshot.base_defense;
    edit.base_agility = snapshot.base_agility;
    edit.base_intelligence = snapshot.base_intelligence;
    edit.master_id = master_id;
    edit.master_level = snapshot.level;
    return PartyEditorWrite(character_index, &edit) != 0;
}

bool DevRoomLearnMasterSkills(int character_index, int master_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || master_id < 0 ||
        master_id >= MASTER_COUNT)
    {
        return false;
    }
    const DevMasterCatalog& row = kDevMasters[master_id];
    // NOLINTNEXTLINE(modernize-loop-convert)
    for (int i = 0; i < kDevRoomMasterSkillCount; ++i)
    {
        const int ability = row.skill_ability[i];
        if (ability > 0 && ability < ABILITY_COUNT && !LearnAbilityFor(character_index, ability))
        {
            return false;
        }
    }
    return true;
}

int DevRoomZenny()
{
    return (int)PartyEditorReadZenny();
}

int WrapCycle(int value, int delta, int count)
{
    if (count <= 0)
    {
        return value;
    }
    return ((value + delta) % count + count) % count;
}

// ---- Actors, sprite debug, flags, assets and diagnostics ---------------------

int DevRoomActorCount()
{
    return ACTOR_COUNT + PARTY_ACTOR_COUNT;
}

Actor* DevRoomActorAt(int index)
{
    if (index < 0 || index >= ACTOR_COUNT + PARTY_ACTOR_COUNT)
    {
        return nullptr;
    }
    return &g_Actors[index];
}

bool DevRoomActor(int index, runtime::DevRoomActor& out)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    out = {};
    out.index = index;
    out.party = index >= ACTOR_COUNT;
    out.in_use = (actor->header.flags & ACTOR_FLAG_IN_USE) != 0;
    out.hidden = (actor->header.flags & ACTOR_FLAG_HIDDEN) != 0;
    out.flags = (int)actor->header.flags;
    out.active_flags = (int)actor->active_flags;
    out.interaction_flags = (int)actor->interaction_flags;
    out.option_flags = (int)actor->option_flags;
    out.mode = (int)actor->header.mode;
    out.direction = (int)actor->direction;
    out.sheet_page = (int)actor->sheet_page;
    out.sheet_row = (int)actor->sheet_row;
    out.clut = (int)actor->clut_select;
    out.palette_mode = (int)actor->palette_8bit;
    out.mirror = (int)actor->mirror;
    out.x = (int)actor->pos.x.part.integer;
    out.y = (int)actor->pos.y.part.integer;
    out.z = (int)actor->pos.z.part.integer;
    out.script_section = (int)actor->script_section;
    out.script_index = (int)actor->script_index;
    out.script_record = (int)actor->script_record;
    out.callback_index = (int)actor->callback_index;
    out.message_id = (int)actor->message_id;
    out.action_index = (int)actor->action_index;
    if (out.party)
    {
        const int slot = index - ACTOR_COUNT;
        const Character& chr = g_Game.members[slot].chr;
        DecodeCharacterName(chr, out.name, sizeof(out.name));
        if (out.name[0] == '\0')
        {
            CopyText(out.name, sizeof(out.name), std::format("Party {}", slot + 1).c_str());
        }
    }
    else
    {
        CopyText(out.name, sizeof(out.name), std::format("Actor {:02}", index).c_str());
    }
    return true;
}

bool DevRoomWarpPartyToActor(int index)
{
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return false;
    }
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    if (index < ACTOR_COUNT && !(actor->header.flags & ACTOR_FLAG_IN_USE))
    {
        return false;
    }
    SetPartyFixedPosition(actor->pos.x.fixed, actor->pos.y.fixed, actor->pos.z.fixed);
    Area_InitMapRenderer();
    return true;
}

bool DevRoomBringActorToParty(int index)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= ACTOR_COUNT)
    {
        return false;
    }
    Actor& actor = g_Actors[index];
    if ((actor.header.flags & ACTOR_FLAG_IN_USE) == 0)
    {
        return false;
    }
    const WorldPos& leader = g_Game.members[0].pos;
    actor.pos.x.fixed = leader.x.fixed;
    actor.pos.y.fixed = leader.y.fixed;
    actor.pos.z.fixed = leader.z.fixed;
    return true;
}

bool DevRoomTriggerActorInteraction(int index)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= ACTOR_COUNT)
    {
        return false;
    }
    Actor& actor = g_Actors[index];
    if ((actor.header.flags & ACTOR_FLAG_IN_USE) == 0)
    {
        return false;
    }
    actor.interaction_flags |= ACTOR_INTERACTION_PENDING;
    return true;
}

bool DevRoomSetActorHidden(int index, bool hidden)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    if (hidden)
    {
        actor->header.flags |= ACTOR_FLAG_HIDDEN;
    }
    else
    {
        actor->header.flags &= (u8)~ACTOR_FLAG_HIDDEN;
    }
    return true;
}

bool DevRoomCycleActorSprite(int index, int part, int delta)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr || delta == 0)
    {
        return false;
    }
    switch (part)
    {
    case kDevSpritePartPage:
        actor->sheet_page = (u8)WrapCycle((int)actor->sheet_page, delta, kDevSpritePageCount);
        return true;
    case kDevSpritePartRow:
        actor->sheet_row = (u8)WrapCycle((int)actor->sheet_row, delta, kDevSpriteRowCount);
        return true;
    case kDevSpritePartClut:
        actor->clut_select = (u8)WrapCycle((int)actor->clut_select, delta, kDevSpriteClutCount);
        return true;
    case kDevSpritePartPalette:
        actor->palette_8bit = (u8)WrapCycle((int)actor->palette_8bit, delta, 2);
        return true;
    case kDevSpritePartMirror:
        actor->mirror = (u8)WrapCycle((int)actor->mirror, delta, 2);
        return true;
    case kDevSpritePartDirection:
        actor->direction =
            (u8)(WrapCycle((int)actor->direction - 1, delta, kDevSpriteDirectionCount) + 1);
        return true;
    default:
        return false;
    }
}

struct FlagSlot
{
    int kind = 0;
    int group = 0;
    int bit = 0;
    int byte_bit = 0;
    u8* byte = nullptr;
};

void SetFlagByteSlot(int kind, int index, u8* bytes, FlagSlot& out)
{
    out.kind = kind;
    out.bit = index;
    out.byte_bit = index % kDevFlagBitsPerByte;
    out.byte = &bytes[index / kDevFlagBitsPerByte];
}

bool ResolveFlagSlot(int index, FlagSlot& out)
{
    if (index < 0)
    {
        return false;
    }
    out = {};
    if (index < kDevScenarioFlagBits)
    {
        constexpr int kBitsPerScenario = SCENE_FLAG_ROW_BYTES * kDevFlagBitsPerByte;
        out.group = index / kBitsPerScenario;
        SetFlagByteSlot(kDevFlagKindScenario, index % kBitsPerScenario,
                        g_SaveData.scene_flag_rows[out.group], out);
        return true;
    }
    index -= kDevScenarioFlagBits;
    if (index < kDevEventFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindEvent, index, g_SaveData.scene_event_flags, out);
        return true;
    }
    index -= kDevEventFlagBits;
    if (index < kDevSearchFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindSearch, index, g_SaveData.search_spot_flags, out);
        return true;
    }
    index -= kDevSearchFlagBits;
    if (index < kDevChestFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindChest, index, g_SaveData.chest_flags, out);
        return true;
    }
    index -= kDevChestFlagBits;
    if (index < kDevGameFlagBits)
    {
        out.kind = kDevFlagKindGame;
        out.bit = index;
        out.byte_bit = index;
        out.byte = &g_SaveData.game_flags;
        return true;
    }
    return false;
}

void FillFlagInfo(const FlagSlot& slot, runtime::DevRoomFlag& out)
{
    out.kind = slot.kind;
    out.group = slot.group;
    out.bit = slot.bit;
    out.value = ((*slot.byte >> slot.byte_bit) & 1U) != 0U;
    switch (slot.kind)
    {
    case kDevFlagKindScenario:
        CopyText(out.group_name, sizeof(out.group_name),
                 std::format("S{:02} {}", slot.group, kDevScenarioNames[slot.group]).c_str());
        CopyText(
            out.label, sizeof(out.label),
            std::format("S{:02} {} · flag {}", slot.group, kDevScenarioNames[slot.group], slot.bit)
                .c_str());
        break;
    case kDevFlagKindEvent:
        CopyText(out.group_name, sizeof(out.group_name), "Scene events");
        CopyText(out.label, sizeof(out.label), std::format("Event flag {}", slot.bit).c_str());
        break;
    case kDevFlagKindSearch:
        CopyText(out.group_name, sizeof(out.group_name), "Search spots");
        CopyText(out.label, sizeof(out.label), std::format("Search spot {}", slot.bit).c_str());
        break;
    case kDevFlagKindChest:
        CopyText(out.group_name, sizeof(out.group_name), "Chests");
        CopyText(out.label, sizeof(out.label), std::format("Chest {}", slot.bit).c_str());
        break;
    default:
        CopyText(out.group_name, sizeof(out.group_name), "Game flags");
        CopyText(out.label, sizeof(out.label), std::format("Game flag {}", slot.bit).c_str());
        break;
    }
}

int DevRoomFlagCount()
{
    return kDevScenarioFlagBits + kDevEventFlagBits + kDevSearchFlagBits + kDevChestFlagBits +
           kDevGameFlagBits;
}

bool DevRoomFlag(int index, runtime::DevRoomFlag& out)
{
    FlagSlot slot{};
    if (!ResolveFlagSlot(index, slot))
    {
        return false;
    }
    out = {};
    FillFlagInfo(slot, out);
    return true;
}

bool DevRoomSetFlag(int index, bool value)
{
    FlagSlot slot{};
    if (!ResolveFlagSlot(index, slot))
    {
        return false;
    }
    const u8 mask = (u8)(1U << slot.byte_bit);
    if (value)
    {
        *slot.byte |= mask;
    }
    else
    {
        *slot.byte &= (u8)~mask;
    }
    return true;
}

bool DevRoomScenarioState(runtime::DevRoomScenarioState& out)
{
    out = {};
    out.scenario_id = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.scenario_id));
    out.flags = (int)g_ScenarioState.flags_01;
    out.mode = (int)g_ScenarioState.mode;
    out.step = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.step));
    out.sub_step = (int)g_ScenarioState.sub_step;
    out.timer = (int)g_ScenarioState.timer;
    out.last_encounter_steps = (int)g_ScenarioState.last_encounter_steps;
    return true;
}

bool DevRoomResetScenarioStep()
{
    g_ScenarioState.step = 0;
    g_ScenarioState.sub_step = 0;
    g_ScenarioState.mode = 0;
    g_ScenarioState.timer = 0;
    return true;
}

bool DevRoomSetAllChests(bool opened)
{
    std::memset(g_SaveData.chest_flags, opened ? kDevAllFlagsSet : 0,
                sizeof(g_SaveData.chest_flags));
    return true;
}

bool DevRoomSetAllSearchSpots(bool found)
{
    std::memset(g_SaveData.search_spot_flags, found ? kDevAllFlagsSet : 0,
                sizeof(g_SaveData.search_spot_flags));
    return true;
}

int DevRoomAssetCount()
{
    return (int)s_disc_assets.size();
}

bool DevRoomAsset(int index, runtime::DevRoomAsset& out)
{
    if (index < 0 || std::cmp_greater_equal(index, s_disc_assets.size()))
    {
        return false;
    }
    const CatalogAsset& row = s_disc_assets[(std::size_t)index];
    out = {};
    out.area = row.area;
    out.size = row.size;
    out.entries = row.entries;
    out.enemies = row.enemies;
    CopyText(out.path, sizeof(out.path), row.path);
    return true;
}

bool DevRoomDiagnostics(runtime::DevRoomDiagnostics& out)
{
    out = {};
    out.field = g_GameMode == GAME_MODE_FIELD;
    out.in_world_room = (int)g_GameAreaId == kDevRoomAreaID;
    out.area = (int)g_GameAreaId;
    out.mode = (int)g_GameMode;
    out.request = (int)g_GameRequest;
    out.scenario = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.scenario_id));
    out.step = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.step));
    out.sub_step = (int)g_ScenarioState.sub_step;
    out.map_width = (int)g_AreaMapBundle.width;
    out.map_height = (int)g_AreaMapBundle.height;
    out.actors_active = 0;
    for (int i = 0; i < ACTOR_COUNT; ++i)
    {
        if ((g_Actors[i].header.flags & ACTOR_FLAG_IN_USE) != 0)
        {
            ++out.actors_active;
        }
    }
    out.party_size = (int)g_Game.party_size;
    out.encounter_steps = (int)g_EncounterSteps;
    out.camera_x = (int)g_AreaCamera.x;
    out.camera_y = (int)g_AreaCamera.y;
    out.camera_angle_y = (int)g_AreaCamera.angle.vy;
    out.scroll_x = (int)g_AreaCamera.scroll_x.fixed;
    out.scroll_y = (int)g_AreaCamera.scroll_y.fixed;
    out.bgm = (int)g_SaveData.snd_bgm_id;
    CopyText(out.disc_serial, sizeof(out.disc_serial), s_disc_serial);
    CopyText(out.disc_text, sizeof(out.disc_text), s_disc_text);
    return true;
}

} // namespace

// ---- Public service table and frame tick -------------------------------------

namespace runtime
{

namespace
{
template <typename Entry, typename Key>
void EraseRegistered(std::vector<Entry>& entries, const Key* key)
{
    std::erase_if(entries,
                  [key](const Entry& entry)
                  {
                      return entry.key == key || (key != nullptr && key->name != nullptr &&
                                                  entry.value.name != nullptr &&
                                                  std::strcmp(entry.value.name, key->name) == 0);
                  });
}

template <typename Entry, typename Value>
bool RegisterEntry(std::vector<Entry>& entries, const Value* extension)
{
    const auto found =
        std::ranges::find_if(entries, [extension](const Entry& entry)
                             { return std::strcmp(entry.value.name, extension->name) == 0; });
    if (found != entries.end())
    {
        found->value = *extension;
        found->key = extension;
        return true;
    }
    entries.push_back(Entry{*extension, extension});
    return true;
}
} // namespace

bool DevRoomRegisterExtension(const DevRoomExtension* extension)
{
    if (extension == nullptr || extension->name == nullptr || extension->name[0] == '\0' ||
        extension->count == nullptr || extension->record == nullptr)
    {
        return false;
    }
    return RegisterEntry(s_extensions, extension);
}

void DevRoomUnregisterExtension(const DevRoomExtension* extension)
{
    if (extension != nullptr)
    {
        EraseRegistered(s_extensions, extension);
    }
}

void DevRoomClearExtensions()
{
    s_extensions.clear();
}

bool DevRoomRegisterWorldExtension(const DevRoomWorldExtension* extension)
{
    if (extension == nullptr || extension->name == nullptr || extension->name[0] == '\0' ||
        extension->count == nullptr || extension->station == nullptr)
    {
        return false;
    }
    return RegisterEntry(s_world_extensions, extension);
}

void DevRoomUnregisterWorldExtension(const DevRoomWorldExtension* extension)
{
    if (extension != nullptr)
    {
        EraseRegistered(s_world_extensions, extension);
    }
}

void DevRoomClearWorldExtensions()
{
    s_world_extensions.clear();
}

bool DevRoomRegisterCustomRoom(const DevRoomCustomRoom* room)
{
    if (room == nullptr || !layout::IsValidCustomRoomID(room->id) || room->name == nullptr ||
        room->name[0] == '\0')
    {
        return false;
    }
    const auto found = std::ranges::find_if(s_custom_rooms, [room](const CustomRoomEntry& entry)
                                            { return entry.value.id == room->id; });
    if (found != s_custom_rooms.end())
    {
        found->value = *room;
        found->key = room;
        return true;
    }
    s_custom_rooms.push_back(CustomRoomEntry{*room, room});
    return true;
}

void DevRoomUnregisterCustomRoom(const DevRoomCustomRoom* room)
{
    if (room == nullptr)
    {
        return;
    }
    std::erase_if(s_custom_rooms, [room](const CustomRoomEntry& entry)
                  { return entry.key == room || entry.value.id == room->id; });
}

void DevRoomClearCustomRooms()
{
    s_custom_rooms.clear();
}

bool DevRoomRegisterStation(const DevRoomCustomStation* station)
{
    if (station == nullptr || station->id == nullptr || station->id[0] == '\0' ||
        station->room_id < 0 || station->label == nullptr || station->label[0] == '\0')
    {
        return false;
    }
    const auto found =
        std::ranges::find_if(s_custom_stations,
                             [station](const CustomStationEntry& entry)
                             {
                                 return entry.value.room_id == station->room_id &&
                                        entry.value.id != nullptr &&
                                        std::strcmp(entry.value.id, station->id) == 0;
                             });
    if (found != s_custom_stations.end())
    {
        found->value = *station;
        found->key = station;
        return true;
    }
    s_custom_stations.push_back(CustomStationEntry{*station, station});
    return true;
}

void DevRoomUnregisterStation(const DevRoomCustomStation* station)
{
    if (station == nullptr)
    {
        return;
    }
    std::erase_if(s_custom_stations,
                  [station](const CustomStationEntry& entry)
                  {
                      return entry.key == station ||
                             (entry.value.room_id == station->room_id &&
                              entry.value.id != nullptr && station->id != nullptr &&
                              std::strcmp(entry.value.id, station->id) == 0);
                  });
}

void DevRoomClearCustomStations()
{
    s_custom_stations.clear();
}

} // namespace runtime

namespace bof3
{

namespace
{
void BindDiscoveryServices(runtime::DevRoom& services)
{
    services.area_count = &DevRoomAreaCount;
    services.area = &DevRoomArea;
    services.scripted_count = &DevRoomScriptedCount;
    services.scripted = &DevRoomScripted;
    services.formation_count = &DevRoomFormationCount;
    services.formation = &DevRoomFormation;
    services.item_count = &DevRoomItemCount;
    services.item = &DevRoomItem;
    services.ability_count = &DevRoomAbilityCount;
    services.ability = &DevRoomAbility;
    services.character_count = &DevRoomCharacterCount;
    services.character = &DevRoomCharacter;
    services.battle_state = &DevRoomBattleState;
    services.battle_slots = &DevRoomBattleSlots;
}

void BindEditServices(runtime::DevRoom& services)
{
    services.warp_area = &DevRoomWarpArea;
    services.fight_formation = &DevRoomFightFormation;
    services.fight_encounter = &DevRoomFightEncounter;
    services.give_item = &DevRoomGiveItem;
    services.give_all_items = &DevRoomGiveAllItems;
    services.learn_ability = &DevRoomLearnAbility;
    services.equip_ability = &DevRoomEquipAbility;
    services.clear_abilities = &DevRoomClearAbilities;
    services.clear_skill_note = &DevRoomClearSkillNote;
    services.set_level = &DevRoomSetLevel;
    services.join_character = &DevRoomJoinCharacter;
    services.remove_character = &DevRoomRemoveCharacter;
    services.heal_party = &DevRoomHealParty;
    services.max_zenny = &DevRoomMaxZenny;
    services.unlock_genes = &DevRoomUnlockGenes;
    services.set_enemy_hp = &DevRoomSetEnemyHp;
    services.refill_party_ap = &DevRoomRefillPartyAp;
    services.reset = &DevRoomReset;
    services.load_catalog = &DevRoomLoadCatalog;
}

void BindCatalogServices(runtime::DevRoom& services)
{
    services.enemy_count = &DevRoomEnemyCount;
    services.enemy = &DevRoomEnemy;
    services.shop_count = &DevRoomShopCount;
    services.shop = &DevRoomShop;
    services.shop_stock = &DevRoomShopStock;
    services.give_shop_stock = &DevRoomGiveShopStock;
    services.master_count = &DevRoomMasterCount;
    services.master = &DevRoomMaster;
    services.set_master = &DevRoomSetMaster;
    services.learn_master_skills = &DevRoomLearnMasterSkills;
    services.zenny = &DevRoomZenny;
}

void BindActorServices(runtime::DevRoom& services)
{
    services.extension_count = &DevRoomExtensionCount;
    services.extension = &DevRoomExtensionAt;
    services.actor_count = &DevRoomActorCount;
    services.actor = &DevRoomActor;
    services.warp_party_to_actor = &DevRoomWarpPartyToActor;
    services.bring_actor_to_party = &DevRoomBringActorToParty;
    services.trigger_actor_interaction = &DevRoomTriggerActorInteraction;
    services.set_actor_hidden = &DevRoomSetActorHidden;
    services.cycle_actor_sprite = &DevRoomCycleActorSprite;
}

void EnsurePartySnapshot()
{
    if (s_party_snapshot.valid)
    {
        return;
    }
    std::memcpy(s_party_snapshot.characters, g_SaveData.characters, sizeof(g_SaveData.characters));
    s_party_snapshot.party = g_SaveData.party;
    s_party_snapshot.zenny = g_SaveData.zenny;
    s_party_snapshot.found_genes = g_SaveData.found_genes;
    s_party_snapshot.valid = true;
}

bool DevRoomHasPartySnapshot()
{
    return s_party_snapshot.valid;
}

bool DevRoomRestorePartySnapshot()
{
    if (!s_party_snapshot.valid)
    {
        return false;
    }
    std::memcpy(g_SaveData.characters, s_party_snapshot.characters, sizeof(g_SaveData.characters));
    g_SaveData.party = s_party_snapshot.party;
    g_SaveData.zenny = s_party_snapshot.zenny;
    g_SaveData.found_genes = s_party_snapshot.found_genes;
    for (int i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        SyncCharacterMirror(i);
    }
    s_party_snapshot.valid = false;
    return true;
}

void GrantQuickTestKit()
{
    constexpr int kQuickKitItemCount = 10;
    constexpr int kQuickKitStack = 99;
    for (int id = 1; id <= kQuickKitItemCount; ++id)
    {
        if (ValidItemRecord(ITEM_CATEGORY_ITEM, id))
        {
            (void)InventoryEdit(ITEM_CATEGORY_ITEM, id, kQuickKitStack);
        }
    }
    (void)DevRoomHealParty();
}

bool DevRoomApplyTestLoadout(int loadout_index)
{
    if (loadout_index < 0 || std::cmp_greater_equal(loadout_index, layout::kTestLoadouts.size()))
    {
        return false;
    }
    EnsurePartySnapshot();
    const layout::DevRoomTestLoadoutSpec& spec =
        layout::kTestLoadouts[static_cast<std::size_t>(loadout_index)];
    for (int i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        if (g_SaveData.characters[i].character_id != CHAR_ID_BLANK)
        {
            (void)DevRoomSetLevel(i, spec.level);
        }
    }
    if (spec.unlock_genes)
    {
        (void)DevRoomUnlockGenes();
    }
    if (spec.status_kit)
    {
        GrantQuickTestKit();
    }
    (void)DevRoomHealParty();
    return true;
}

bool LoadEnemyRecordFromArea(const CatalogEnemy& cat, Enemy& out)
{
    std::vector<bof3::EmiTocEntry> toc;
    const auto archive = LoadAreaArchive(cat.area, toc);
    if (!archive)
    {
        return false;
    }
    const bof3::EmiTocEntry* block = FindEncounterBlockEntry(toc, archive->size());
    if (block == nullptr || cat.slot < 0 || cat.slot >= kDevEnemyRecordSlots)
    {
        return false;
    }
    const u8* enemies_src = archive->data() + block->data_offset + kDevEncounterEnemiesOffset;
    std::memcpy(&out, enemies_src + (static_cast<std::size_t>(cat.slot) * sizeof(Enemy)),
                sizeof(Enemy));
    return true;
}

void ApplyCustomEnemyOverrides(Enemy& enemy, int level_override, int hp_override)
{
    if (level_override > 0)
    {
        enemy.level = static_cast<u8>(std::clamp(level_override, 1, kMaxEnemyLevel));
    }
    if (hp_override > 0)
    {
        enemy.hp = static_cast<u16>(std::clamp(hp_override, 1, kDevMaxEnemyHp));
    }
}

int StageCustomSquad(const int* catalog_enemy_indices, int count, int level_override,
                     int hp_override, std::array<Enemy, ENCOUNTER_ENEMY_COUNT>& staged,
                     int& base_area)
{
    const int capped = std::min(count, ENCOUNTER_ENEMY_COUNT);
    int built_slots = 0;
    base_area = -1;
    for (int i = 0; i < capped; ++i)
    {
        const CatalogEnemy* cat = CurrentCatalogEnemy(catalog_enemy_indices[i]);
        if (cat == nullptr || !LoadEnemyRecordFromArea(*cat, staged[built_slots]))
        {
            continue;
        }
        ApplyCustomEnemyOverrides(staged[built_slots], level_override, hp_override);
        if (base_area < 0)
        {
            base_area = cat->area;
        }
        ++built_slots;
    }
    return built_slots;
}

bool BuildAndLaunchFormation0(const std::array<Enemy, ENCOUNTER_ENEMY_COUNT>& staged,
                              int built_slots)
{
    for (int i = 0; i < built_slots; ++i)
    {
        ENCOUNTER_ENEMIES[i] = staged[i];
    }
    constexpr u8 kEmptyFormationSlot = std::numeric_limits<u8>::max();
    std::memset(ENCOUNTER_FORMATIONS[0].enemies, kEmptyFormationSlot,
                sizeof(ENCOUNTER_FORMATIONS[0].enemies));
    for (int i = 0; i < built_slots; ++i)
    {
        ENCOUNTER_FORMATIONS[0].enemies[i] = static_cast<u8>(i);
    }
    std::array<u8, kDevFormationSlots> saved_weights{};
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        saved_weights[i] = ENCOUNTER_FORMATIONS[i].weight;
        ENCOUNTER_FORMATIONS[i].weight = static_cast<u8>(i == 0 ? kDevForcedFormationWeight : 0);
    }
    const s32 built = Area_EncounterBuild(4, 0);
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        ENCOUNTER_FORMATIONS[i].weight = saved_weights[i];
    }
    if (built == 0)
    {
        return false;
    }
    BookmarkBattlePreviewIfInDevRoom();
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, 0);
    Game_BattleStartScripted(0);
    return true;
}

bool DevRoomFightCustomSquad(const int* catalog_enemy_indices, int count, int level_override,
                             int hp_override)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        catalog_enemy_indices == nullptr || count <= 0)
    {
        return false;
    }
    std::array<Enemy, ENCOUNTER_ENEMY_COUNT> staged{};
    int base_area = -1;
    const int built_slots = StageCustomSquad(catalog_enemy_indices, count, level_override,
                                             hp_override, staged, base_area);
    if (built_slots == 0 || !LoadEncounterBlockIntoRam(base_area))
    {
        return false;
    }
    return BuildAndLaunchFormation0(staged, built_slots);
}

bool DevRoomReturnToSavedField()
{
    return ExitWorldRoom();
}

bool DevRoomNearbyNpcDialog(runtime::DevRoomNpcDialog& out)
{
    out = {};
    if (!s_dev_room_enabled || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return false;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    const int room_id = s_runtime.fsm.phase == layout::Phase::SubRoom
                            ? s_runtime.fsm.ctx.active_room_id
                            : layout::kGrandHallID;
    const int npc_index = layout::FindNearbyNpc(room_id, px, py);
    const layout::DevRoomNpcSpec* spec = layout::FindNpcSpec(npc_index);
    if (spec == nullptr)
    {
        return false;
    }
    out.active = true;
    out.npc_index = npc_index;
    CopyText(out.name, sizeof(out.name), spec->name);
    CopyText(out.role, sizeof(out.role), spec->role);
    CopyText(out.greeting, sizeof(out.greeting), spec->greeting);
    out.choice_count = std::min(spec->choice_count, runtime::kDevRoomMaxNpcChoices);
    for (int i = 0; i < out.choice_count; ++i)
    {
        const auto& choice = spec->choices[static_cast<std::size_t>(i)];
        CopyText(out.choice_labels[i], sizeof(out.choice_labels[i]), choice.label);
        out.choice_actions[i] = static_cast<int>(choice.action);
        out.choice_params[i] = choice.param;
    }
    return true;
}

bool ExecuteNpcRoomAction(runtime::DevRoomNpcAction action, char* result, std::size_t cap)
{
    switch (action)
    {
    case runtime::DevRoomNpcAction::EnterBossColiseum:
        CopyText(result, cap, "Entering Boss Coliseum");
        return DevRoomEnterRoom(layout::kRoomCombatLab);
    case runtime::DevRoomNpcAction::EnterBarracks:
        CopyText(result, cap, "Entering Barracks & Armory");
        return DevRoomEnterRoom(layout::kRoomPartyArmoryLab);
    case runtime::DevRoomNpcAction::EnterWorkshop:
        CopyText(result, cap, "Entering Workshop & Stage");
        return DevRoomEnterRoom(layout::kRoomSpriteGallery);
    case runtime::DevRoomNpcAction::EnterWorldGate:
        CopyText(result, cap, "Entering World Gate");
        return DevRoomEnterRoom(layout::kRoomRetailPreview);
    case runtime::DevRoomNpcAction::ReturnToPlaza:
        CopyText(result, cap, "Returning to Sanctuary Plaza");
        return DevRoomReturnToHall();
    default:
        return false;
    }
}

bool ExecuteNpcUtilityAction(runtime::DevRoomNpcAction action, int param,
                             const layout::DevRoomNpcSpec& spec, char* result, std::size_t cap)
{
    switch (action)
    {
    case runtime::DevRoomNpcAction::SafeReturn:
    {
        const bool ok = DevRoomReturnToSavedField();
        CopyText(result, cap, ok ? "Returning to saved field" : "No saved field bookmark");
        return ok;
    }
    case runtime::DevRoomNpcAction::RestorePartySnapshot:
    {
        const bool ok = DevRoomRestorePartySnapshot();
        CopyText(result, cap, ok ? "Original party restored" : "No party snapshot saved");
        return ok;
    }
    case runtime::DevRoomNpcAction::FullHeal:
        CopyText(result, cap, "Party HP and AP restored");
        return DevRoomHealParty();
    case runtime::DevRoomNpcAction::MaxZenny:
        CopyText(result, cap, "Zenny maxed");
        return DevRoomMaxZenny();
    case runtime::DevRoomNpcAction::UnlockGenes:
        CopyText(result, cap, "All Dragon Genes unlocked");
        return DevRoomUnlockGenes();
    case runtime::DevRoomNpcAction::QuickTestKit:
        GrantQuickTestKit();
        CopyText(result, cap, "Quick test kit granted");
        return true;
    case runtime::DevRoomNpcAction::ApplyLoadout:
    {
        const bool ok = DevRoomApplyTestLoadout(param);
        CopyText(result, cap, ok ? "Test loadout applied" : "Invalid loadout");
        return ok;
    }
    case runtime::DevRoomNpcAction::OpenWorkbench:
        s_open_request = spec.workbench_room;
        s_open_tab_request = spec.default_tab;
        CopyText(result, cap, "Opening workbench");
        return true;
    default:
        return ExecuteNpcRoomAction(action, result, cap);
    }
}

bool DevRoomInvokeNpcChoice(int npc_index, int choice_index, char* result, std::size_t result_cap)
{
    const layout::DevRoomNpcSpec* spec = layout::FindNpcSpec(npc_index);
    if (spec == nullptr || choice_index < 0 || choice_index >= spec->choice_count)
    {
        CopyText(result, result_cap, "Invalid NPC choice");
        return false;
    }
    const auto& choice = spec->choices[static_cast<std::size_t>(choice_index)];
    return ExecuteNpcUtilityAction(choice.action, choice.param, *spec, result, result_cap);
}

void BindStateServices(runtime::DevRoom& services)
{
    services.flag_count = &DevRoomFlagCount;
    services.flag = &DevRoomFlag;
    services.set_flag = &DevRoomSetFlag;
    services.scenario_state = &DevRoomScenarioState;
    services.reset_scenario_step = &DevRoomResetScenarioStep;
    services.set_all_chests = &DevRoomSetAllChests;
    services.set_all_search_spots = &DevRoomSetAllSearchSpots;
    services.asset_count = &DevRoomAssetCount;
    services.asset = &DevRoomAsset;
    services.diagnostics = &DevRoomDiagnostics;
    services.enter_world_room = &EnterWorldRoom;
    services.exit_world_room = &ExitWorldRoom;
    services.world_extension_count = &DevRoomWorldExtensionCount;
    services.world_extension = &DevRoomWorldExtensionAt;
    services.take_open_request = &TakeDevRoomOpenRequest;
    services.set_enabled = &SetDevRoomEnabled;
    services.register_extension = &runtime::DevRoomRegisterExtension;
    services.unregister_extension = &runtime::DevRoomUnregisterExtension;
    services.register_world_extension = &runtime::DevRoomRegisterWorldExtension;
    services.unregister_world_extension = &runtime::DevRoomUnregisterWorldExtension;
    services.warp_area_at = &DevRoomWarpAreaAt;
    services.set_bgm = &DevRoomSetBgm;
    services.set_encounter_steps = &DevRoomSetEncounterSteps;
    services.set_party_stats = &DevRoomSetPartyStats;
    services.set_zenny = &DevRoomSetZenny;
    services.set_battle_all_enemies_hp = &DevRoomSetBattleAllEnemiesHp;
    services.set_battle_party_full = &DevRoomSetBattlePartyFull;
    services.hall_station_count = &DevRoomHallStationCount;
    services.hall_station = &DevRoomHallStation;
    services.hud_snapshot = &DevRoomHUDSnapshotQuery;
    services.phase = &DevRoomPhaseQuery;
    services.active_room_id = &DevRoomActiveRoomIDQuery;
    services.room_count = &DevRoomRoomCountQuery;
    services.room_info = &DevRoomRoomInfoQuery;
    services.enter_room = &DevRoomEnterRoom;
    services.return_to_hall = &DevRoomReturnToHall;
    services.take_open_tab_request = &TakeDevRoomOpenTabRequest;
    services.register_custom_room = &runtime::DevRoomRegisterCustomRoom;
    services.unregister_custom_room = &runtime::DevRoomUnregisterCustomRoom;
    services.register_station = &runtime::DevRoomRegisterStation;
    services.unregister_station = &runtime::DevRoomUnregisterStation;
    services.nearby_npc_dialog = &DevRoomNearbyNpcDialog;
    services.invoke_npc_choice = &DevRoomInvokeNpcChoice;
    services.apply_test_loadout = &DevRoomApplyTestLoadout;
    services.restore_party_snapshot = &DevRoomRestorePartySnapshot;
    services.has_party_snapshot = &DevRoomHasPartySnapshot;
    services.fight_custom_squad = &DevRoomFightCustomSquad;
    services.return_to_saved_field = &DevRoomReturnToSavedField;
}
} // namespace

runtime::DevRoom DevRoomServices()
{
    runtime::DevRoom services{};
    BindDiscoveryServices(services);
    BindEditServices(services);
    BindCatalogServices(services);
    BindActorServices(services);
    BindStateServices(services);
    return services;
}

void TickWorldRoomInit()
{
    if (s_runtime.pending.kind != PendingKind::None ||
        s_runtime.fsm.phase == layout::Phase::BattlePreview || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) || !FieldIdle() ||
        g_AreaMapBundle.width != kDevWorldMapWidth ||
        g_AreaMapBundle.height != kDevWorldMapHeight || g_AreaMap.cell_codes == nullptr ||
        g_AreaMap.cell_codes[(kDevWorldHubY * kDevWorldMapWidth) + kDevWorldHubX] ==
            (u8)AREA_CELL_OPEN)
    {
        return;
    }
    if (PrepareWorldRoomMap())
    {
        ForceFieldPartyState();
        PlacePartyAtFixedCell(kDevWorldHubX, kDevWorldHubY);
        Area_InitMapRenderer();
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(-1, 0, 0, 0);
        }
        if (s_runtime.fsm.phase == layout::Phase::Transitioning)
        {
            (void)s_runtime.fsm.CompleteTransition();
        }
    }
}

void TickWorldRoomEntrance()
{
    if (g_GameMode != GAME_MODE_FIELD || g_GameAreaId == kDevRoomAreaID || !FieldIdle())
    {
        return;
    }
    if (!s_dev_room_enabled)
    {
        RestoreWorldMapEntranceTileIfNeeded();
        return;
    }
    EnsureWorldMapEntrance();
    const int area = static_cast<int>(g_GameAreaId);
    if (s_runtime.pending.kind != PendingKind::None || area < 0 || area >= AREA_COUNT ||
        s_runtime.fsm.phase != layout::Phase::Inactive)
    {
        return;
    }
    WorldRoomEntrance& entrance = s_world_entrances[static_cast<std::size_t>(area)];
    if (!entrance.installed)
    {
        return;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    const bool on_portal = (px == entrance.cx && py == entrance.cy);
    if (!on_portal)
    {
        entrance.armed = true;
        return;
    }
    const bool enter_pressed = (g_PadStates[0].pressed & g_InputMasks[WORLD_INPUT_ENTER]) != 0U;
    if (entrance.armed && enter_pressed)
    {
        const int rx = g_Game.members[0].pos.x.fixed;
        const int ry = g_Game.members[0].pos.y.fixed;
        (void)s_runtime.fsm.BeginEnterGrandHall(
            area, rx, ry, g_Game.members[0].pos.z.fixed,
            static_cast<std::uint8_t>(g_Game.members[0].facing));
        SaveLastFieldContextIfRetail();
        QueuePending(PendingKind::Warp, kDevRoomAreaID, 0, 0, 0);
        core::Log::Info("dev", "Entering Dev Room from area {} portal ({},{})", area, entrance.cx,
                        entrance.cy);
    }
}

void TickWorldRoomReturnPad()
{
    if (s_runtime.pending.kind != PendingKind::None || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) || !FieldIdle() ||
        s_runtime.fsm.phase != layout::Phase::GrandHall)
    {
        return;
    }
    const int cell_x = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int cell_y = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    const bool on_pad = WorldPadContains(cell_x, cell_y);
    if (!s_runtime.fsm.ctx.return_pad_armed && !on_pad)
    {
        s_runtime.fsm.ctx.return_pad_armed = true;
    }
    else if (s_runtime.fsm.ctx.return_pad_armed && on_pad && !ExitWorldRoom())
    {
        core::Log::Warn("dev", "world room return pad has no stored field position");
    }
}

void TickBattlePreviewReturn()
{
    if (s_runtime.fsm.phase != layout::Phase::BattlePreview)
    {
        return;
    }
    if (g_GameMode == GAME_MODE_BATTLE)
    {
        s_runtime.battle_preview_started = true;
        return;
    }
    if (s_runtime.pending.kind != PendingKind::None || g_GameMode != GAME_MODE_FIELD ||
        !FieldIdle())
    {
        return;
    }
    ++s_runtime.battle_preview_ticks;
    if (!s_runtime.battle_preview_started &&
        s_runtime.battle_preview_ticks < kDevBattleStartGraceTicks)
    {
        return;
    }
    if (s_runtime.fsm.BeginReturnFromBattle())
    {
        QueuePending(PendingKind::Warp, kDevRoomAreaID, 0, 0, 0);
        core::Log::Info("dev", "Battle preview ended; returning to Dev Room room {}",
                        s_runtime.fsm.ctx.target_room_id);
    }
}

bool EnsurePendingFormationLoaded()
{
    if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID) &&
        LoadEncounterBlockIntoRam(s_runtime.pending.area))
    {
        return true;
    }
    return StepAreaWarp(s_runtime.pending.area);
}

bool StepPendingFormation()
{
    if (!EnsurePendingFormationLoaded())
    {
        return false;
    }
    std::array<u8, kDevFormationSlots> saved_weights{};
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        saved_weights[i] = ENCOUNTER_FORMATIONS[i].weight;
        ENCOUNTER_FORMATIONS[i].weight =
            static_cast<u8>(i == s_runtime.pending.formation ? kDevForcedFormationWeight : 0);
    }
    const s32 built = Area_EncounterBuild(4, 0);
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        ENCOUNTER_FORMATIONS[i].weight = saved_weights[i];
    }
    if (built == 0)
    {
        core::Log::Warn("dev", "formation {} in area {} could not be built",
                        s_runtime.pending.formation, s_runtime.pending.area);
        if (s_runtime.fsm.phase == layout::Phase::BattlePreview &&
            s_runtime.fsm.BeginReturnFromBattle())
        {
            (void)s_runtime.fsm.CompleteTransition();
        }
        return true;
    }
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, 0);
    Game_BattleStartScripted(0);
    return true;
}

void RestoreSavedLastAreaState() noexcept
{
    if (s_runtime.pending.saved_last_area_id >= 0 &&
        s_runtime.pending.saved_last_area_id < AREA_COUNT &&
        s_runtime.pending.saved_last_area_id != kDevRoomAreaID)
    {
        g_GameLastAreaId = static_cast<u16>(s_runtime.pending.saved_last_area_id);
        g_GameLastX = static_cast<u8>(s_runtime.pending.saved_last_x);
        g_GameLastY = static_cast<u8>(s_runtime.pending.saved_last_y);
        g_GameLastCellType = static_cast<u8>(s_runtime.pending.saved_last_cell_type);
    }
    else if (std::cmp_equal(g_GameLastAreaId, kDevRoomAreaID))
    {
        g_GameLastAreaId = static_cast<u16>(s_runtime.pending.area);
    }
}

void AlignReturnedPartyIfNeeded(int width, int height)
{
    const bool has_saved = s_runtime.pending.return_x != 0 || s_runtime.pending.return_y != 0;
    const int raw_x =
        has_saved ? (s_runtime.pending.return_x >> kDevPositionFixedShift) : (width / 2);
    const int raw_y =
        has_saved ? (s_runtime.pending.return_y >> kDevPositionFixedShift) : (height / 2);
    const auto passable = [width, height](int x, int y) noexcept
    { return SafeCellPassable(x, y, width, height); };
    const auto is_exit = [](int x, int y) noexcept
    {
        const int code = Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK;
        return code == AREA_CELL_EXIT || code == AREA_CELL_THRESHOLD ||
               IsInstalledWorldEntranceCell(static_cast<int>(g_GameAreaId), x, y);
    };
    const bool landed_safe = has_saved && passable(raw_x, raw_y) && !is_exit(raw_x, raw_y);
    if (landed_safe)
    {
        return;
    }
    const layout::GridPoint safe =
        layout::ResolveSafeFieldCell(raw_x, raw_y, width, height, passable, is_exit);
    const s32 center_x = (safe.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (safe.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 elev = Area_HeightRead(center_x, center_y);
    const s32 center_z = static_cast<s32>(elev) * (1 << kDevPositionFixedShift);
    SetPartyFixedPosition(center_x, center_y, center_z);
    SetPartyFacing(s_runtime.pending.return_facing);
    g_AreaCamera.scroll_x.fixed = center_x;
    g_AreaCamera.scroll_y.fixed = center_y;
    ++g_AreaCameraRefreshCount;
    Area_InitMapRenderer();
}

bool StepPendingReturn()
{
    if (!StepAreaWarp(s_runtime.pending.area, false))
    {
        return false;
    }
    RestoreSavedLastAreaState();
    if (g_AreaMapBundle.width > 0 && g_AreaMapBundle.height > 0)
    {
        AlignReturnedPartyIfNeeded(g_AreaMapBundle.width, g_AreaMapBundle.height);
    }
    // Never call ForceFieldPartyState on retail areas (clobbers world-map followers/backdrop).
    g_Game.flags &= ~(GAME_FLAG_SCRIPT_ACTIVE | GAME_FLAG_MENU_LOCK | GAME_FLAG_SCROLL_LOCK);
    g_AreaWalkFlags &= ~(AREA_WALK_TRANSITION | AREA_WALK_ACCEPT_LOCK);
    ResetWorldRoomState();
    return true;
}

bool StepPendingPartyAction(bool join)
{
    if (!FieldIdle())
    {
        return false;
    }
    if (!join)
    {
        Party_MemberRemove(s_runtime.pending.character_id);
        return true;
    }
    if (g_Game.party_size < PARTY_SLOT_COUNT)
    {
        (void)Party_MemberJoin(s_runtime.pending.character_id);
    }
    else
    {
        core::Log::Warn("dev", "party full; cannot join character id {}",
                        s_runtime.pending.character_id);
    }
    return true;
}

bool StepPendingAction()
{
    switch (s_runtime.pending.kind)
    {
    case PendingKind::Warp:
    {
        const bool done = StepAreaWarp(s_runtime.pending.area);
        if (done && s_runtime.pending.area != kDevRoomAreaID)
        {
            ResetWorldRoomState();
        }
        return done;
    }
    case PendingKind::Encounter:
        if (!StepAreaWarp(s_runtime.pending.area))
        {
            return false;
        }
        Game_BattleStartEncounter(g_Game.members[0].pos.x.fixed, g_Game.members[0].pos.y.fixed,
                                  s_runtime.pending.encounter);
        Game_BattleStartScripted((u8)s_runtime.pending.encounter);
        return true;
    case PendingKind::Formation:
        return StepPendingFormation();
    case PendingKind::Join:
        return StepPendingPartyAction(true);
    case PendingKind::Remove:
        return StepPendingPartyAction(false);
    case PendingKind::Return:
        return StepPendingReturn();
    case PendingKind::None:
        return false;
    }
    return false;
}

void DevRoomTick()
{
    TickBattlePreviewReturn();
    TickWorldRoomInit();
    TickWorldRoomEntrance();
    if (g_GameMode == GAME_MODE_FIELD && std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        if (s_runtime.pending.kind == PendingKind::None)
        {
            EnforceDevRoomBounds();
            SyncDevRoomNpcs(s_runtime.fsm.ctx.active_room_id);
        }
        UpdateWorldRoomStations();
    }
    TickWorldRoomReturnPad();
    if (s_runtime.pending.kind == PendingKind::None)
    {
        return;
    }
    if (StepPendingAction())
    {
        ClearPending();
        return;
    }
    ++s_runtime.pending.ticks;
    if (s_runtime.pending.ticks >= kDevPendingDeadlineTicks)
    {
        core::Log::Warn("dev", "queued action timed out in area {} mode {}", (int)g_GameAreaId,
                        (int)g_GameMode);
        ClearPending();
    }
}

} // namespace bof3
