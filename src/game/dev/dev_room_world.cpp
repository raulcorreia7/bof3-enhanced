
#include "game/dev/dev_room_internal.h"

#include "base/log/log.h"

#include <cstring>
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
#include "audio/bgm.h"
#include "battle/records.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/game/00/data.h"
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

namespace bof3::detail
{
namespace
{
namespace layout = bof3::detail;
using WorldRoomStation = layout::StationSpec;

constexpr int kDevWorldMapWidth = layout::kMapWidth;
constexpr int kDevWorldMapHeight = layout::kMapHeight;
constexpr int kDevWorldPadX0 = layout::kPadX0;
constexpr int kDevWorldPadX1 = layout::kPadX1;
constexpr int kDevWorldPadY0 = layout::kPadY0;
constexpr int kDevWorldPadY1 = layout::kPadY1;
constexpr u16 kDevWorldTileWall = layout::kTileWall;
constexpr u16 kDevWorldTileCorridor = layout::kTileCorridor;
constexpr u16 kDevWorldTilePad = layout::kTilePad;
constexpr u16 kDevWorldTileStation = layout::kTileStation;
constexpr std::size_t kDevAreaMapOffsetUnitBytes = 4U;
constexpr std::size_t kDevWorldMapArenaBytes = 0x13000U;
constexpr std::size_t kDevWorldCornerHeightOffset = 0x30U;
constexpr std::size_t kDevWorldCornerHeightStride = 4U;
constexpr std::size_t kDevStationResultCap = 192U;
constexpr int kDevCustomStationLatchBase = 3000;

constexpr std::array<u32, 9> kDevWorldWingColors = {{
    layout::kSwatchControl,
    layout::kSwatchWorld,
    layout::kSwatchCombat,
    layout::kSwatchArmory,
    layout::kSwatchTraining,
    layout::kSwatchVisual,
    layout::kSwatchAudio,
    layout::kSwatchScenario,
    layout::kSwatchModder,
}};
constexpr std::uint32_t kDevWorldTileWallColor = layout::kSwatchWall;
constexpr std::uint32_t kDevWorldTileCorridorColor = layout::kSwatchCorridor;
constexpr std::uint32_t kDevWorldTilePadColor = layout::kSwatchPad;
constexpr std::uint32_t kDevWorldTileStationColor = layout::kSwatchStation;
constexpr std::uint32_t kDevWorldTileDoorwayColor = layout::kSwatchDoorway;
constexpr std::uint32_t kDevWorldTileReturnDoorColor = layout::kSwatchPad;

int s_spawned_npc_room = -1;
std::vector<int> s_spawned_npc_actors;

void EnsureNpcActorSlots()
{
    const std::size_t needed = layout::SanctuaryNpcs().size();
    if (s_spawned_npc_actors.size() != needed)
    {
        s_spawned_npc_actors.assign(needed, -1);
    }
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
    for (const CustomStationEntry& entry : CustomStations())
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
    for (const WorldRoomStation& station : layout::BuiltInStations())
    {
        MarkStationPad(codes, grid, station);
    }
    for (const layout::DoorwaySpec& doorway : layout::GrandHallDoorways())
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
    if (room_id == layout::kRoomCombatLab || room_id == layout::kRoomSpellVfxLab ||
        room_id == layout::kRoomEnemyMenagerie)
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
    for (const CustomStationEntry& entry : CustomStations())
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
            if (layout::InRect(nx, ny, 0, 0, kDevWorldMapWidth, kDevWorldMapHeight) &&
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

void TriggerWorldExtensionStation(const runtime::DevRoomWorldStation& row)
{
    if (row.invoke == nullptr)
    {
        Runtime().state.workbench_request.Request(row.room);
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
        if (Runtime().state.station_latch.Latch(key))
        {
            TriggerWorldExtensionStation(row);
        }
        return true;
    }
    return false;
}

bool PrepareWorldRoomMapImpl();

void SetPartyFacing(std::uint8_t facing)
{
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        g_Game.members[slot].facing = static_cast<u8>(facing);
    }
}

void ClearSpawnedDevRoomNpcsImpl()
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
    EnsureNpcActorSlots();
    ClearSpawnedDevRoomNpcsImpl();
    s_spawned_npc_room = room_id;
    int next_actor = 0;
    for (std::size_t i = 0; i < layout::SanctuaryNpcs().size() && next_actor < ACTOR_COUNT; ++i)
    {
        const layout::DevRoomNpcSpec& spec = layout::SanctuaryNpcs()[i];
        if (spec.room_id == room_id)
        {
            SpawnNpcActor(i, next_actor++, spec);
        }
    }
}

void SyncDevRoomNpcsImpl(int room_id)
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
    for (std::size_t i = 0; i < layout::SanctuaryNpcs().size(); ++i)
    {
        const int slot = s_spawned_npc_actors[i];
        if (slot >= 0 && slot < ACTOR_COUNT)
        {
            UpdateNpcFacing(slot, layout::SanctuaryNpcs()[i], px, py);
        }
    }
}

void EnforceDevRoomBoundsImpl()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        Runtime().state.map_state != layout::MapBuildState::Ready ||
        Runtime().pending.kind != PendingKind::None)
    {
        return;
    }
    const int room_id = Runtime().fsm.ctx.active_room_id;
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

bool RebuildActiveWorldRoomMapImpl(int x, int y, std::uint8_t facing)
{
    if (!PrepareWorldRoomMapImpl())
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
    Runtime().state.station_latch.Clear();
    return true;
}

bool EnterSubRoomInPlaceImpl(int room_id, int wing_index, layout::GridPoint return_pos,
                             std::uint8_t return_facing)
{
    if (!RoomExists(room_id) || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return false;
    }
    if (!Runtime().fsm.BeginEnterSubRoom(room_id, wing_index, return_pos, return_facing))
    {
        return false;
    }
    if (!RebuildActiveWorldRoomMapImpl(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY,
                                       layout::kFacingNorth))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!Runtime().fsm.CompleteTransition())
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

bool ReturnToHallInPlaceImpl()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        Runtime().fsm.phase != layout::Phase::SubRoom)
    {
        return false;
    }
    const layout::GridPoint ret_pos = Runtime().fsm.ctx.return_position;
    const std::uint8_t ret_facing = Runtime().fsm.ctx.return_facing;
    if (!Runtime().fsm.BeginReturnToHall())
    {
        return false;
    }
    if (!RebuildActiveWorldRoomMapImpl(ret_pos.x, ret_pos.y, ret_facing))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!Runtime().fsm.CompleteTransition())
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
        Runtime().state.workbench_request.Request(row.workbench_room, row.default_tab);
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
    for (std::size_t i = 0; i < CustomStations().size(); ++i)
    {
        const runtime::DevRoomCustomStation& row = CustomStations()[i].value;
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
        if (Runtime().state.station_latch.Latch(key))
        {
            TriggerCustomStation(row);
        }
        return true;
    }
    return false;
}

bool TryEnterGrandHallDoorway(int px, int py)
{
    for (std::size_t i = 0; i < layout::GrandHallDoorways().size(); ++i)
    {
        const layout::DoorwaySpec& doorway = layout::GrandHallDoorways()[i];
        if (!layout::DoorwayContains(doorway, px, py))
        {
            continue;
        }
        const int latch_key = kDevDoorwayLatchBase + static_cast<int>(i);
        if (Runtime().state.station_latch.Latch(latch_key))
        {
            (void)EnterSubRoomInPlaceImpl(doorway.target_room_id, doorway.home_wing,
                                          doorway.return_pos, doorway.return_facing);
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
        Runtime().state.station_latch.Clear();
        return;
    }
    if (!TryEnterWorldExtensionStation(px, py) &&
        !TryEnterCustomStation(layout::kGrandHallID, px, py))
    {
        Runtime().state.station_latch.Clear();
    }
}

void UpdateSubRoomDoorwaysAndStations(int px, int py)
{
    if (layout::SubRoomReturnDoorwayContains(px, py))
    {
        if (Runtime().state.station_latch.Latch(kDevReturnDoorLatchKey))
        {
            (void)ReturnToHallInPlaceImpl();
        }
        return;
    }
    const int room_id = Runtime().fsm.ctx.active_room_id;
    if (layout::FindNearbyNpc(room_id, px, py) >= 0)
    {
        Runtime().state.station_latch.Clear();
        return;
    }
    if (!TryEnterCustomStation(room_id, px, py))
    {
        Runtime().state.station_latch.Clear();
    }
}

void UpdateWorldRoomStationsImpl()
{
    if (!Runtime().state.enabled || g_GameMode != GAME_MODE_FIELD ||
        g_GameAreaId != kDevRoomAreaID || Runtime().state.map_state != layout::MapBuildState::Ready)
    {
        return;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    if (Runtime().fsm.phase == layout::Phase::SubRoom)
    {
        UpdateSubRoomDoorwaysAndStations(px, py);
    }
    else if (Runtime().fsm.phase == layout::Phase::GrandHall)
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

bool PaintWorldRoomMap(u8* base, int cells, std::size_t grid_offset, std::size_t code_offset)
{
    auto* grid = reinterpret_cast<u16*>(base + grid_offset);
    u8* codes = g_AreaMap.cell_codes;
    if (codes == nullptr)
    {
        codes = base + code_offset;
        g_AreaMap.cell_codes = codes;
    }
    // Clear stale corner heights, floor codes, and tile indices before painting.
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
    PaintWorldRoomTiles(reinterpret_cast<u32*>(base + tile_offset));
    FillWorldRoomCells(codes, grid);
    OutlineWorldRoomWalls(codes, grid);
    return ClearWorldRoomHeights(base, cells);
}

// The retail area 190 slot is unused. Its 100x80 empty map bundle is repurposed
// at runtime as a walkable plus-shaped Dev Room with five halls around a hub.
bool PrepareWorldRoomMapImpl()
{
    if (g_AreaMapBundle.width != kDevWorldMapWidth || g_AreaMapBundle.height != kDevWorldMapHeight)
    {
        return false;
    }
    auto* const base = reinterpret_cast<u8*>(&g_AreaMapBundle);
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
    if (!PaintWorldRoomMap(base, cells, grid_offset, code_offset))
    {
        return false;
    }
    Runtime().state.map_state = layout::MapBuildState::Ready;
    return true;
}

// ---- HUD snapshot and room queries ------------------------------------------

int DevRoomHallStationCount()
{
    return static_cast<int>(layout::BuiltInStations().size());
}

bool DevRoomHallStation(int index, runtime::DevRoomWorldStation& out)
{
    if (index < 0 || std::cmp_greater_equal(index, layout::BuiltInStations().size()))
    {
        return false;
    }
    const auto& src = layout::BuiltInStations()[static_cast<std::size_t>(index)];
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
    for (const layout::DoorwaySpec& dw : layout::GrandHallDoorways())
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
    for (const auto& src : layout::BuiltInStations())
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
    for (const CustomStationEntry& entry : CustomStations())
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
    const int room_id = Runtime().fsm.ctx.active_room_id;
    out.active_room_id = room_id;
    out.return_wing = Runtime().fsm.ctx.return_wing;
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

bool DevRoomHUDSnapshotQueryImpl(runtime::DevRoomHUDSnapshot& out)
{
    constexpr int kDevHUDMaxDistSq = 1000;
    out = runtime::DevRoomHUDSnapshot{};
    if (!Runtime().state.enabled || g_GameMode != GAME_MODE_FIELD || g_GameAreaId != kDevRoomAreaID)
    {
        return false;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    out.in_dev_room = true;
    out.phase = Runtime().fsm.phase;
    out.player_x = px;
    out.player_y = py;
    int best_dist_sq = kDevHUDMaxDistSq;
    if (Runtime().fsm.phase == layout::Phase::SubRoom)
    {
        FillSubRoomHUDSnapshot(out, px, py, best_dist_sq);
    }
    else
    {
        FillGrandHallHUDSnapshot(out, px, py, best_dist_sq);
    }
    const int room_id = Runtime().fsm.phase == layout::Phase::SubRoom
                            ? Runtime().fsm.ctx.active_room_id
                            : layout::kGrandHallID;
    const int nearby_npc = layout::FindNearbyNpc(room_id, px, py);
    if (nearby_npc >= 0)
    {
        const layout::DevRoomNpcSpec& npc =
            layout::SanctuaryNpcs()[static_cast<std::size_t>(nearby_npc)];
        out.has_nearby_npc = true;
        out.nearby_npc_index = nearby_npc;
        CopyText(out.nearby_npc_name, sizeof(out.nearby_npc_name), npc.name);
        CopyText(out.nearby_npc_role, sizeof(out.nearby_npc_role), npc.role);
    }
    return true;
}

runtime::DevRoomPhase DevRoomPhaseQuery()
{
    return Runtime().fsm.phase;
}

int DevRoomActiveRoomIDQuery()
{
    return Runtime().fsm.ctx.active_room_id;
}

int DevRoomRoomCountQuery()
{
    return static_cast<int>(layout::ContentRooms().size() + CustomRooms().size());
}

bool DevRoomRoomInfoQuery(int index, runtime::DevRoomCustomRoom& out)
{
    if (index < 0)
    {
        return false;
    }
    const auto idx = static_cast<std::size_t>(index);
    if (idx < layout::ContentRooms().size())
    {
        const layout::RoomSpec& spec = layout::ContentRooms()[idx];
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
    const std::size_t custom_idx = idx - layout::ContentRooms().size();
    if (custom_idx < CustomRooms().size())
    {
        out = CustomRooms()[custom_idx].value;
        return true;
    }
    return false;
}

bool DevRoomEnterRoomImpl(int room_id)
{
    if (room_id == layout::kGrandHallID)
    {
        return ReturnToHallInPlaceImpl();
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
    return EnterSubRoomInPlaceImpl(room_id, home_wing, ret_pos, ret_facing);
}

bool DevRoomReturnToHallImpl()
{
    return ReturnToHallInPlaceImpl();
}
} // namespace

void ClearSpawnedDevRoomNpcs()
{
    EnsureNpcActorSlots();
    ClearSpawnedDevRoomNpcsImpl();
}

void SyncDevRoomNpcs(int room_id)
{
    EnsureNpcActorSlots();
    SyncDevRoomNpcsImpl(room_id);
}

void EnforceDevRoomBounds()
{
    EnforceDevRoomBoundsImpl();
}

bool PrepareWorldRoomMap()
{
    return PrepareWorldRoomMapImpl();
}

bool RebuildActiveWorldRoomMap(int x, int y, std::uint8_t facing)
{
    return RebuildActiveWorldRoomMapImpl(x, y, facing);
}

bool EnterSubRoomInPlace(int room_id, int wing_index, GridPoint return_pos,
                         std::uint8_t return_facing)
{
    return EnterSubRoomInPlaceImpl(room_id, wing_index, return_pos, return_facing);
}

bool ReturnToHallInPlace()
{
    return ReturnToHallInPlaceImpl();
}

void UpdateWorldRoomStations()
{
    UpdateWorldRoomStationsImpl();
}

bool DevRoomHUDSnapshotQuery(runtime::DevRoomHUDSnapshot& out)
{
    return DevRoomHUDSnapshotQueryImpl(out);
}

bool DevRoomEnterRoom(int room_id)
{
    return DevRoomEnterRoomImpl(room_id);
}

bool DevRoomReturnToHall()
{
    return DevRoomReturnToHallImpl();
}

void BindWorldServices(runtime::DevRoom& services)
{
    services.hall_station_count = &DevRoomHallStationCount;
    services.hall_station = &DevRoomHallStation;
    services.hud_snapshot = &DevRoomHUDSnapshotQuery;
    services.phase = &DevRoomPhaseQuery;
    services.active_room_id = &DevRoomActiveRoomIDQuery;
    services.room_count = &DevRoomRoomCountQuery;
    services.room_info = &DevRoomRoomInfoQuery;
    services.enter_room = &DevRoomEnterRoom;
    services.return_to_hall = &DevRoomReturnToHall;
}

} // namespace bof3::detail
