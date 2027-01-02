#include "games/bof3/dev/dark_lab.h"
#include "games/bof3/dev/dev_room_layout.h"
#include "games/bof3/dev/sanctuary_terrain.h"
#include "sdk/runtime/dev_room.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <queue>
#include <regex>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

namespace
{
namespace layout = bof3::detail;
using Phase = runtime::DevRoomPhase;

constexpr std::size_t kGridCells =
    static_cast<std::size_t>(layout::kMapWidth) * static_cast<std::size_t>(layout::kMapHeight);

constexpr std::size_t CellIndex(int x, int y) noexcept
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(layout::kMapWidth)) +
           static_cast<std::size_t>(x);
}

std::array<bool, kGridCells> FloodFillFromSpawn(int room = layout::kGrandHallID,
                                                layout::GridPoint closed = {-1, -1})
{
    const layout::SanctuaryFloor floor(room);
    const auto tiles = layout::SanctuaryTiles(room);
    const int spawn_y = layout::SanctuaryArrival(room).y;
    std::array<bool, kGridCells> visited{};
    std::queue<std::pair<int, int>> frontier;
    visited[CellIndex(layout::kHubX, spawn_y)] = true;
    frontier.emplace(layout::kHubX, spawn_y);

    constexpr std::array<std::pair<int, int>, 4> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    while (!frontier.empty())
    {
        const auto [x, y] = frontier.front();
        frontier.pop();
        for (const auto& [dx, dy] : kDirs)
        {
            const int nx = x + dx;
            const int ny = y + dy;
            if (!layout::InRect(nx, ny, 0, 0, layout::kMapWidth, layout::kMapHeight))
            {
                continue;
            }
            const std::size_t idx = CellIndex(nx, ny);
            if (visited[idx] || floor[idx] == 0 || tiles[floor[idx]].height != 0 ||
                closed == layout::GridPoint{nx, ny})
            {
                continue;
            }
            visited[idx] = true;
            frontier.emplace(nx, ny);
        }
    }
    return visited;
}

void CheckDoorwayParty(int room, layout::GridPoint anchor,
                       const std::array<bool, kGridCells>& reachable)
{
    const auto floor = [&](int x, int y) -> std::optional<int>
    {
        if (!layout::InRect(x, y, 0, 0, layout::kMapWidth, layout::kMapHeight) ||
            !reachable[CellIndex(x, y)] || layout::FindNearbyNpc(room, x, y, 0) >= 0 ||
            (room == layout::kGrandHallID ? layout::FindDoorwayAt(x, y) != nullptr
                                          : layout::SubRoomReturnDoorwayContains(x, y)))
        {
            return {};
        }
        return 0;
    };
    for (int count : {1, 2, 3})
    {
        INFO("room " << room << " at " << anchor.x << "," << anchor.y << " party " << count);
        const auto line = layout::ResolveFieldLine(anchor, layout::kMapWidth, layout::kMapHeight,
                                                   count, floor, true);
        CHECK(line.lead == anchor);
        CHECK(line.step.x * line.step.y == -1);
        if (room != layout::kGrandHallID)
        {
            CHECK(line.step.y < 0);
        }
    }
}
} // namespace

TEST_CASE("dev room hall loop connects every room and station to the hub")
{
    const auto visited = FloodFillFromSpawn();
    CHECK(visited[CellIndex(layout::kHubX, layout::kHubY)]);

    for (const layout::RoomRect& room : layout::Rooms())
    {
        const int cx = (room.x0 + room.x1) / 2;
        const int cy = (room.y0 + room.y1) / 2;
        CHECK(visited[CellIndex(cx, cy)]);
    }
    for (const layout::RoomRect& room : layout::OuterSouthCorridors())
    {
        const int cx = (room.x0 + room.x1) / 2;
        const int cy = (room.y0 + room.y1) / 2;
        CHECK(visited[CellIndex(cx, cy)]);
    }
}

TEST_CASE("dev room station pads are walkable, disjoint, and clear of return pad")
{
    const auto visited = FloodFillFromSpawn();
    for (std::size_t i = 0; i < layout::BuiltInStations().size(); ++i)
    {
        const auto& a = layout::BuiltInStations()[i];
        CHECK(a.id != nullptr);
        CHECK(a.label != nullptr);
        CHECK(a.workbench_room >= 0);
        CHECK(a.workbench_room <= 4);

        for (int dy = -layout::kStationPadHalfExtent; dy <= layout::kStationPadHalfExtent; ++dy)
        {
            for (int dx = -layout::kStationPadHalfExtent; dx <= layout::kStationPadHalfExtent; ++dx)
            {
                const int px = a.x + dx;
                const int py = a.y + dy;
                CHECK(layout::StationPadContains(a, px, py));
                CHECK(layout::RoomAt(px, py) != nullptr);
                CHECK(visited[CellIndex(px, py)]);
                CHECK(!layout::ReturnPadContains(px, py));
            }
        }
        CHECK(!layout::StationPadContains(a, a.x + layout::kStationPadHalfExtent + 1, a.y));

        for (std::size_t j = i + 1U; j < layout::BuiltInStations().size(); ++j)
        {
            const auto& b = layout::BuiltInStations()[j];
            CHECK(!layout::StationPadContains(b, a.x, a.y));
        }
    }
}

TEST_CASE("dev room hub return pad lies strictly inside the walkable hub")
{
    for (int y = layout::kPadY0; y < layout::kPadY1; ++y)
    {
        for (int x = layout::kPadX0; x < layout::kPadX1; ++x)
        {
            CHECK(layout::ReturnPadContains(x, y));
            CHECK(layout::RoomAt(x, y) != nullptr);
        }
    }
    CHECK(layout::ReturnPadContains(layout::kHubX, layout::kHubY));
}

TEST_CASE("dev room modder pedestal slots are inside modder wing and disjoint")
{
    const auto visited = FloodFillFromSpawn();
    const auto& mod_wing = layout::BuiltInStations()[8];
    for (std::size_t i = 0; i < layout::ModderPedestalSlots().size(); ++i)
    {
        const layout::GridPoint pt = layout::ResolveModderSlot(static_cast<int>(i));
        const layout::RoomRect* room = layout::RoomAt(pt.x, pt.y);
        CHECK(room != nullptr);
        if (room != nullptr)
        {
            CHECK(room->wing_index == 8);
        }
        CHECK(visited[CellIndex(pt.x, pt.y)]);
        CHECK(!layout::StationPadContains(mod_wing, pt.x, pt.y));
        CHECK(!layout::ReturnPadContains(pt.x, pt.y));
        for (std::size_t j = i + 1U; j < layout::ModderPedestalSlots().size(); ++j)
        {
            const layout::GridPoint other = layout::ModderPedestalSlots()[j];
            CHECK((pt.x != other.x || pt.y != other.y));
        }
    }
    CHECK(layout::ResolveModderSlot(-3).x == layout::ModderPedestalSlots()[0].x);
    CHECK(layout::ResolveModderSlot(static_cast<int>(layout::ModderPedestalSlots().size())).x ==
          layout::ModderPedestalSlots()[0].x);
}

TEST_CASE("dev room wings have distinct tile indices and station proximity helper")
{
    std::array<bool, 16> seen_tiles{};
    for (int i = 0; i < 9; ++i)
    {
        const auto& room = layout::Rooms()[static_cast<std::size_t>(i)];
        CHECK(room.wing_index == i);
        CHECK(room.name != nullptr);
        CHECK(room.minimap_rgba != 0U);
        CHECK(room.tile >= layout::kTileWingBase);
        CHECK(room.tile <= layout::kTileWingMax);
        CHECK(!seen_tiles[room.tile]);
        seen_tiles[room.tile] = true;
    }
    CHECK(layout::BuiltInStationNear(50, 36, 2) == 0);
    CHECK(layout::BuiltInStationNear(25, 61, 2) == 8);
    CHECK(layout::BuiltInStationNear(0, 0, 2) == -1);
}

TEST_CASE("dev room fsm transition matrix allows only legal transitions")
{
    constexpr std::array<Phase, 5> kPhases = {Phase::Inactive, Phase::GrandHall, Phase::SubRoom,
                                              Phase::BattlePreview, Phase::Transitioning};

    for (const Phase from : kPhases)
    {
        for (const Phase to : kPhases)
        {
            layout::Fsm fsm{};
            fsm.phase = from;
            const bool expected = (from == Phase::Transitioning) ? (to != Phase::Transitioning)
                                                                 : (to == Phase::Transitioning);
            CHECK(fsm.CanTransitionTo(to) == expected);
            const bool applied = fsm.TransitionTo(to);
            CHECK(applied == expected);
            if (expected)
            {
                CHECK(fsm.phase == to);
            }
            else
            {
                CHECK(fsm.phase == from);
            }
        }
    }
}

TEST_CASE("dev room fsm full lifecycle, sub-room return, and battle preview auto-return")
{
    layout::Fsm fsm{};
    CHECK(fsm.phase == Phase::Inactive);
    CHECK(fsm.InvariantsHold());
    CHECK(!fsm.IsInDevRoom());

    // Enter Grand Hall from field area 24.
    CHECK(fsm.BeginEnterGrandHall(24, 100, 200, 0));
    CHECK(fsm.phase == Phase::Transitioning);
    CHECK(fsm.InvariantsHold());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::GrandHall);
    CHECK(fsm.IsInDevRoom());
    CHECK(fsm.ctx.active_room_id == layout::kGrandHallID);
    CHECK(fsm.ctx.return_field_area == 24);
    CHECK(fsm.InvariantsHold());

    // Illegal operations while in Grand Hall.
    CHECK(!fsm.BeginEnterGrandHall(1, 0, 0, 0));
    CHECK(!fsm.BeginReturnToHall());
    CHECK(!fsm.BeginReturnFromBattle());
    CHECK(!fsm.BeginEnterSubRoom(0, 0, {50, 40}, 0U));
    CHECK(!fsm.BeginEnterSubRoom(-5, 0, {50, 40}, 0U));

    // Walk into Combat & Enemy Lab from Bestiary wing (2).
    const layout::DoorwaySpec* dw = layout::FindDoorwayForWing(2);
    CHECK(dw != nullptr);
    if (dw == nullptr)
    {
        return;
    }
    CHECK(fsm.BeginEnterSubRoom(dw->target_room_id, dw->home_wing, dw->return_pos,
                                dw->return_facing));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::SubRoom);
    CHECK(fsm.ctx.active_room_id == layout::kRoomCombatLab);
    CHECK(fsm.ctx.return_wing == 2);
    CHECK(fsm.ctx.return_position == dw->return_pos);
    CHECK(fsm.InvariantsHold());

    // Launch a battle preview directly from Combat Lab and auto-return back to the room.
    const layout::GridPoint battle_spot{38, 34};
    CHECK(fsm.BeginBattlePreview(battle_spot, layout::kFacingNorth));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::BattlePreview);
    CHECK(!fsm.IsInDevRoom());
    CHECK(fsm.InvariantsHold());

    CHECK(fsm.BeginReturnFromBattle());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::SubRoom);
    CHECK(fsm.ctx.active_room_id == layout::kRoomCombatLab);
    CHECK(fsm.ctx.battle_return_position == battle_spot);
    CHECK(fsm.InvariantsHold());

    // Direct jump between sub-rooms keeps the original Grand Hall wing bookmark.
    CHECK(fsm.BeginEnterSubRoom(layout::kRoomAudioReverbLab, 6, {75, 17}, layout::kFacingSouth));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::SubRoom);
    CHECK(fsm.ctx.active_room_id == layout::kRoomAudioReverbLab);
    CHECK(fsm.ctx.return_wing == 2);
    CHECK(fsm.ctx.return_position == dw->return_pos);

    // Return doorway takes party back to Grand Hall cleanly.
    CHECK(fsm.BeginReturnToHall());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::GrandHall);
    CHECK(fsm.ctx.active_room_id == layout::kGrandHallID);
    CHECK(fsm.ctx.return_wing == -1);
    CHECK(fsm.InvariantsHold());

    // Exit to field.
    CHECK(fsm.BeginExitToField());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::Inactive);
    CHECK(fsm.ctx.return_field_area == -1);
    CHECK(fsm.InvariantsHold());

    // Reset from BattlePreview clears cleanly (interrupted battle recovery).
    CHECK(fsm.BeginEnterGrandHall(10, 1, 2, 3));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginBattlePreview({50, 40}, layout::kFacingSouth));
    CHECK(fsm.CompleteTransition());
    fsm.Reset();
    CHECK(fsm.phase == Phase::Inactive);
    CHECK(fsm.InvariantsHold());
}

TEST_CASE("dev room content catalog has complete room graph and symmetric doorways")
{
    const auto visited = FloodFillFromSpawn();
    CHECK(layout::ContentRooms().size() == layout::kBuiltInContentRoomCount);
    CHECK(layout::GrandHallDoorways().size() == layout::ContentRooms().size());
    const layout::SanctuaryFloor hub(layout::kGrandHallID);
    CheckDoorwayParty(layout::kGrandHallID, {layout::kHubX, layout::kHubY}, visited);
    constexpr std::array kPrimary{
        layout::kRoomSpriteGallery,  layout::kRoomRetailPreview,     layout::kRoomCombatLab,
        layout::kRoomPartyArmoryLab, layout::kRoomSpellVfxLab,       layout::kRoomRenderCameraLab,
        layout::kRoomAudioReverbLab, layout::kRoomLocalizationUILab, layout::kRoomModderSandbox};
    static_assert(kPrimary.size() == layout::kBuiltInWingCount);
    for (std::size_t wing = 0; wing < kPrimary.size(); ++wing)
    {
        const auto* door = layout::FindDoorwayForWing(static_cast<int>(wing));
        CHECK(door != nullptr);
        if (!door)
        {
            continue;
        }
        CHECK(door->target_room_id == kPrimary[wing]);
        CHECK(door == layout::FindDoorwayForRoom(kPrimary[wing]));
    }
    std::array<bool, layout::kCustomRoomIDBase> seen_ids{};
    int retail_preview_count = 0;

    for (const layout::RoomSpec& spec : layout::ContentRooms())
    {
        CHECK(spec.id > layout::kGrandHallID);
        CHECK(spec.id < layout::kCustomRoomIDBase);
        if (spec.id <= layout::kGrandHallID || spec.id >= layout::kCustomRoomIDBase)
        {
            continue;
        }
        CHECK(!seen_ids[static_cast<std::size_t>(spec.id)]);
        seen_ids[static_cast<std::size_t>(spec.id)] = true;
        CHECK(spec.slug != nullptr);
        CHECK(std::string_view(spec.slug).size() > 0U);
        CHECK(spec.name != nullptr);
        CHECK(spec.subtitle != nullptr);
        CHECK(spec.accent_rgba != 0U);
        CHECK(spec.home_wing >= 0);
        CHECK(spec.home_wing < layout::kBuiltInWingCount);
        CHECK(layout::FindRoomSpec(spec.id) == &spec);
        if (spec.is_retail_preview)
        {
            ++retail_preview_count;
        }

        // Verify matching Grand Hall doorway and symmetry.
        const layout::DoorwaySpec* dw = layout::FindDoorwayForRoom(spec.id);
        CHECK(dw != nullptr);
        if (dw == nullptr)
        {
            continue;
        }
        CHECK(dw->home_wing == spec.home_wing);
        const int dx = dw->return_pos.x - dw->pos.x;
        const int dy = dw->return_pos.y - dw->pos.y;
        CHECK(((dx > 0 && dy == 0 && dw->return_facing == layout::kFacingEast) ||
               (dx < 0 && dy == 0 && dw->return_facing == layout::kFacingWest) ||
               (dy > 0 && dx == 0 && dw->return_facing == layout::kFacingSouth) ||
               (dy < 0 && dx == 0 && dw->return_facing == layout::kFacingNorth)));
        CHECK(hub[CellIndex(dw->pos.x, dw->pos.y)] == layout::kTileDoorway);
        CHECK(hub[CellIndex(dw->pos.x + (dx == 0), dw->pos.y + (dy == 0))] == layout::kTileTablet);
        CHECK(std::string_view(spec.subtitle).size() < runtime::kDevRoomNameMax);
        CHECK(std::string_view(spec.subtitle).size() > 0U);
        const auto reachable = FloodFillFromSpawn(spec.id);
        CHECK(reachable[CellIndex(layout::kSubRoomReturnX, layout::kSubRoomReturnY)]);
        CheckDoorwayParty(spec.id, layout::SanctuaryArrival(spec.id), reachable);
        CHECK(reachable[CellIndex(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY)]);
        for (const auto& slot : layout::SubRoomCustomSlots())
        {
            CHECK(reachable[CellIndex(slot.x, slot.y)]);
        }
        const layout::SanctuaryFloor wing(spec.id);
        const auto materials = layout::SanctuaryTiles(spec.id);
        for (int row = -1; row <= 1; ++row)
        {
            for (int col = -1; col <= 1; ++col)
            {
                const auto pos =
                    CellIndex(layout::kSubRoomReturnX + col, layout::kSubRoomReturnY + row);
                CHECK(reachable[pos]);
                const auto cell =
                    layout::kReturnSeal + static_cast<unsigned>((row + 1) * 3 + col + 1);
                CHECK(materials[wing[pos]].surface ==
                      layout::FieldTile(1, layout::kGlassPalette, cell));
            }
        }
        CheckDoorwayParty(layout::kGrandHallID, dw->return_pos, visited);
        CHECK(layout::FindDoorwayAt(dw->pos.x, dw->pos.y) == dw);
        CHECK(visited[CellIndex(dw->pos.x, dw->pos.y)]);
        CHECK(visited[CellIndex(dw->return_pos.x, dw->return_pos.y)]);
        CHECK(!layout::DoorwayContains(*dw, dw->return_pos.x, dw->return_pos.y));
        CHECK(!layout::ReturnPadContains(dw->pos.x, dw->pos.y));
        CHECK(layout::FindDoorwayAt(dw->return_pos.x, dw->return_pos.y) == nullptr);

        // Doorway must stay strictly clear of every built-in station pad and modder pedestal.
        for (const layout::StationSpec& st : layout::BuiltInStations())
        {
            CHECK(!layout::StationPadContains(st, dw->pos.x, dw->pos.y));
        }
        for (const layout::GridPoint& slot : layout::ModderPedestalSlots())
        {
            CHECK(!(slot == dw->pos));
        }

        // Verify SubRoom interior geometry, spawn safety, and station disjointness.
        CHECK(layout::SubRoomContains(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY));
        CHECK(layout::SubRoomContains(layout::kSubRoomReturnX, layout::kSubRoomReturnY));
        CHECK(
            !layout::SubRoomReturnDoorwayContains(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY));
        CHECK(spec.station_count >= 1);
        CHECK(spec.station_count <= layout::kMaxRoomStations);
        for (int i = 0; i < spec.station_count; ++i)
        {
            const layout::StationSpec& st = spec.stations[static_cast<std::size_t>(i)];
            layout::DevRoomNpcSpec dialog{};
            CHECK(reachable[CellIndex(st.x, st.y)]);
            CHECK(layout::SanctuaryInteraction(spec.id, st.x, st.y, dialog) >= 0);
            CHECK(dialog.default_tab == st.default_tab);
            CHECK(dialog.choices.front().action == runtime::DevRoomNpcAction::OpenWorkbench);
            CHECK(st.id != nullptr);
            CHECK(st.label != nullptr);
            CHECK(layout::SubRoomContains(st.x, st.y));
            CHECK(!layout::SubRoomReturnDoorwayContains(st.x, st.y));
            for (int j = i + 1; j < spec.station_count; ++j)
            {
                const layout::StationSpec& other = spec.stations[static_cast<std::size_t>(j)];
                CHECK(!layout::StationPadContains(other, st.x, st.y));
            }
        }
    }
    CHECK(retail_preview_count == 1);
    CHECK(layout::FindRoomSpec(-1) == nullptr);
    CHECK(layout::FindRoomSpec(999) == nullptr);
    CHECK(layout::FindDoorwayAt(0, 0) == nullptr);
}

TEST_CASE("dev room custom room ids and sub-room auto-slots handle edge cases cleanly")
{
    CHECK(!layout::IsValidCustomRoomID(-1));
    CHECK(!layout::IsValidCustomRoomID(0));
    CHECK(!layout::IsValidCustomRoomID(layout::kRoomRetailPreview));
    CHECK(!layout::IsValidCustomRoomID(layout::kCustomRoomIDBase - 1));
    CHECK(layout::IsValidCustomRoomID(layout::kCustomRoomIDBase));
    CHECK(layout::IsValidCustomRoomID(250));

    for (std::size_t i = 0; i < layout::SubRoomCustomSlots().size(); ++i)
    {
        const layout::GridPoint pt = layout::ResolveSubRoomModderSlot(static_cast<int>(i));
        CHECK(layout::SubRoomContains(pt.x, pt.y));
        CHECK(!layout::SubRoomReturnDoorwayContains(pt.x, pt.y));
        CHECK(!(pt == layout::GridPoint{layout::kSubRoomSpawnX, layout::kSubRoomSpawnY}));
        for (const layout::RoomSpec& spec : layout::ContentRooms())
        {
            for (int s = 0; s < spec.station_count; ++s)
            {
                CHECK(!layout::StationPadContains(spec.stations[static_cast<std::size_t>(s)], pt.x,
                                                  pt.y));
            }
        }
    }
    CHECK(layout::ResolveSubRoomModderSlot(-7) == layout::SubRoomCustomSlots()[0]);
    CHECK(layout::ResolveSubRoomModderSlot(static_cast<int>(layout::SubRoomCustomSlots().size())) ==
          layout::SubRoomCustomSlots()[0]);
    CHECK(std::string_view(layout::PhaseName(Phase::GrandHall)) == "Grand Hall");
    CHECK(std::string_view(layout::PhaseName(Phase::SubRoom)) == "SubRoom");
    CHECK(std::string_view(layout::PhaseName(Phase::BattlePreview)) == "Battle Preview");
    CHECK(std::string_view(layout::PhaseName(Phase::Transitioning)) == "Transitioning");
}

TEST_CASE("dev room sanctuary npcs are reachable, non-overlapping, and clear of pads")
{
    const auto visited = FloodFillFromSpawn();
    const layout::SanctuaryFloor hub_floor(layout::kGrandHallID);
    const auto tiles = layout::SanctuaryTiles(layout::kGrandHallID);
    CHECK(layout::SanctuaryNpcs().size() == 36U);
    int boss_choices = 0;
    int formation_choices = 0;
    int bosses = 0;
    int creatures = 0;
    int handlers = 0;
    CHECK(layout::FindNpcSpec(-1) == nullptr);
    CHECK(layout::FindNpcSpec(static_cast<int>(layout::SanctuaryNpcs().size())) == nullptr);

    for (std::size_t i = 0; i < layout::SanctuaryNpcs().size(); ++i)
    {
        const layout::DevRoomNpcSpec& npc = layout::SanctuaryNpcs()[i];
        CHECK(layout::FindNpcSpec(static_cast<int>(i)) == &npc);
        CHECK(npc.id != nullptr);
        CHECK(npc.name != nullptr);
        CHECK(npc.role != nullptr);
        CHECK(npc.greeting != nullptr);
        CHECK(std::string_view(npc.greeting).size() > 0U);
        CHECK(npc.choice_count >= 1);
        CHECK(npc.choice_count <= runtime::kDevRoomMaxNpcChoices);
        for (int c = 0; c < npc.choice_count; ++c)
        {
            const auto& choice = npc.choices[static_cast<std::size_t>(c)];
            if (choice.action == runtime::DevRoomNpcAction::FightBoss)
            {
                CHECK((choice.param >= 1 && choice.param <= 55));
                ++boss_choices;
            }
            if (choice.action == runtime::DevRoomNpcAction::FightAreaFormation)
            {
                CHECK(layout::DecodeFormationArea(choice.param) >= 0);
                CHECK(layout::DecodeFormationArea(choice.param) < 200);
                CHECK(layout::DecodeFormationIndex(choice.param) >= 0);
                CHECK(layout::DecodeFormationIndex(choice.param) < 8);
                ++formation_choices;
            }
            CHECK(choice.label != nullptr);
            CHECK(npc.choices[static_cast<std::size_t>(c)].action !=
                  runtime::DevRoomNpcAction::None);
        }

        if (npc.room_id == layout::kGrandHallID)
        {
            CHECK(layout::RoomAt(npc.x, npc.y) != nullptr);
            CHECK(npc.enemy_slot < 0);
            for (const auto& choice : npc.choices)
            {
                CHECK(choice.action != runtime::DevRoomNpcAction::FightBoss);
                CHECK(choice.action != runtime::DevRoomNpcAction::FightAreaFormation);
            }
            CHECK(visited[CellIndex(npc.x, npc.y)]);
            // A raised neighbour in the field height sample lifts the actor off its pad.
            for (int dy : {0, 1})
            {
                for (int dx : {0, 1})
                {
                    CHECK(tiles[hub_floor[CellIndex(npc.x + dx, npc.y + dy)]].height == 0);
                }
            }
            CHECK(!layout::ReturnPadContains(npc.x, npc.y));
            CHECK(layout::FindDoorwayAt(npc.x, npc.y) == nullptr);
            for (const layout::StationSpec& st : layout::BuiltInStations())
            {
                CHECK(!layout::StationPadContains(st, npc.x, npc.y));
            }
        }
        else
        {
            const layout::RoomSpec* spec = layout::FindRoomSpec(npc.room_id);
            CHECK(spec != nullptr);
            CHECK(layout::SubRoomContains(npc.x, npc.y));
            CHECK(!layout::SubRoomReturnDoorwayContains(npc.x, npc.y));
            CHECK((npc.x != layout::kSubRoomSpawnX || npc.y != layout::kSubRoomSpawnY));
            if (spec != nullptr)
            {
                for (int s = 0; s < spec->station_count; ++s)
                {
                    CHECK(!layout::StationPadContains(spec->stations[static_cast<std::size_t>(s)],
                                                      npc.x, npc.y));
                }
            }
            for (const layout::GridPoint& slot : layout::SubRoomCustomSlots())
            {
                CHECK(!(slot == layout::GridPoint{npc.x, npc.y}));
            }
        }

        for (std::size_t j = i + 1U; j < layout::SanctuaryNpcs().size(); ++j)
        {
            const layout::DevRoomNpcSpec& other = layout::SanctuaryNpcs()[j];
            if (other.room_id == npc.room_id)
            {
                CHECK((npc.x != other.x || npc.y != other.y));
            }
        }

        if (npc.enemy_slot >= 0)
        {
            using Action = runtime::DevRoomNpcAction;
            const layout::SanctuaryFloor floor(npc.room_id);
            const auto reachable = FloodFillFromSpawn(npc.room_id);
            CHECK(npc.enemy_slot < 8);
            CHECK(npc.scene_id == 0);
            CHECK(npc.room_id != layout::kGrandHallID);
            const auto entrance = layout::ChamberDoor(npc);
            CHECK(reachable[CellIndex(entrance.x, entrance.y)]);
            CHECK(floor[CellIndex(entrance.x, entrance.y)] == layout::kTileDoorway);
            CHECK(floor[CellIndex(entrance.x, entrance.y + 1)] == layout::kTileTablet);
            const auto closed = FloodFillFromSpawn(npc.room_id, entrance);
            CHECK_FALSE(closed[CellIndex(npc.x, npc.y + 1)]);
            CHECK(closed[CellIndex(layout::kSubRoomReturnX, layout::kSubRoomReturnY)]);
            CHECK(floor[CellIndex(npc.x, npc.y)] == layout::kTileDais);
            const auto view = layout::ViewingTile(npc);
            CHECK(floor[CellIndex(view.x, view.y)] == layout::kTileStation);
            CHECK(reachable[CellIndex(view.x, view.y)]);
            CHECK(layout::FindNearbyNpc(npc.room_id, view.x, view.y) == static_cast<int>(i));
            CHECK_FALSE(reachable[CellIndex(npc.x, npc.y)]);
            CHECK(reachable[CellIndex(npc.x, npc.y + 1)]);
            layout::DevRoomNpcSpec dialog{};
            CHECK(layout::SanctuaryInteraction(npc.room_id, npc.x, npc.y + 1, dialog) ==
                  static_cast<int>(i));
            CHECK(dialog.choices[0].action == Action::InspectStats);
            CHECK(dialog.choices[1].action == Action::InspectDrops);
            CHECK(dialog.choices[2].action == Action::InspectResistances);
            if (npc.room_id == layout::kRoomEnemyMenagerie)
            {
                ++creatures;
                CHECK(dialog.choices[3].action == Action::FightAreaFormation);
                CHECK(layout::DecodeFormationArea(dialog.choices[3].param) ==
                      layout::SanctuaryActorArea(npc.room_id));
            }
            else
            {
                ++bosses;
                CHECK(dialog.choices[3].action == Action::FightBoss);
            }
        }
        else if (npc.room_id == layout::kRoomEnemyMenagerie)
        {
            ++handlers;
        }
        if (layout::IsLectern(npc))
        {
            const layout::SanctuaryFloor floor(npc.room_id);
            const auto reachable = FloodFillFromSpawn(npc.room_id);
            CHECK(floor[CellIndex(npc.x, npc.y)] == layout::kTileLectern);
            CHECK_FALSE(reachable[CellIndex(npc.x, npc.y)]);
            CHECK(reachable[CellIndex(npc.x, npc.y + 1)]);
            layout::DevRoomNpcSpec guide{};
            CHECK(layout::SanctuaryInteraction(npc.room_id, npc.x, npc.y + 1, guide) ==
                  static_cast<int>(i));
            CHECK(guide.choice_count == 4);
        }
        CHECK(layout::FindNearbyNpc(npc.room_id, npc.x, npc.y) == static_cast<int>(i));
    }

    CHECK(bosses == 6);
    CHECK(creatures == 4);
    CHECK(handlers == 4);
    CHECK(boss_choices >= 26);
    CHECK(formation_choices >= 20);
    CHECK(layout::FindNearbyNpc(layout::kGrandHallID, 45 + layout::kNpcInteractRadius,
                                36 + layout::kNpcInteractRadius) == 0);
    CHECK(layout::FindNearbyNpc(layout::kGrandHallID, 45 + layout::kNpcInteractRadius + 1, 36) ==
          -1);
    CHECK(layout::FindNearbyNpc(layout::kRoomSpellVfxLab, 31, 25) == -1);
}

TEST_CASE("dev room ResolveSafeFieldCell handles oob, walls, exits, 2x2 maps, and traps")
{
    constexpr int kW = 10;
    constexpr int kH = 10;
    const auto all_open = [](int, int) noexcept { return true; };
    const auto no_exit = [](int, int) noexcept { return false; };

    // Valid interior point stays put.
    CHECK(layout::ResolveSafeFieldCell(5, 6, kW, kH, all_open, no_exit) == layout::GridPoint{5, 6});

    // OOB negative and huge coordinates clamp into interior [1, w-2] x [1, h-2], never (0, 0).
    const layout::GridPoint neg = layout::ResolveSafeFieldCell(-10, -10, kW, kH, all_open, no_exit);
    CHECK(neg == layout::GridPoint{1, 1});
    const layout::GridPoint huge =
        layout::ResolveSafeFieldCell(999, 999, kW, kH, all_open, no_exit);
    CHECK(huge == layout::GridPoint{8, 8});

    // Solid wall target pushes out to nearest passable non-exit cell.
    const auto wall_at_5_5 = [](int x, int y) noexcept { return x != 5 || y != 5; };
    const layout::GridPoint off_wall =
        layout::ResolveSafeFieldCell(5, 5, kW, kH, wall_at_5_5, no_exit);
    CHECK(!(off_wall == layout::GridPoint{5, 5}));
    CHECK(wall_at_5_5(off_wall.x, off_wall.y));

    // Exit cell target avoids landing on the exit trigger.
    const auto exit_at_4_4 = [](int x, int y) noexcept { return x == 4 && y == 4; };
    const layout::GridPoint off_exit =
        layout::ResolveSafeFieldCell(4, 4, kW, kH, all_open, exit_at_4_4);
    CHECK(!exit_at_4_4(off_exit.x, off_exit.y));

    // Tiny 2x2 map clamps safely without underflow.
    const layout::GridPoint tiny = layout::ResolveSafeFieldCell(5, -3, 2, 2, all_open, no_exit);
    CHECK(tiny.x >= 0);
    CHECK(tiny.x < 2);
    CHECK(tiny.y >= 0);
    CHECK(tiny.y < 2);

    // Isolated single-cell trap: prefers connected island over single isolated cell.
    const auto trap_and_island = [](int x, int y) noexcept
    { return (x == 1 && y == 1) || (x == 5 && y == 5) || (x == 6 && y == 5); };
    const layout::GridPoint escaped =
        layout::ResolveSafeFieldCell(1, 1, kW, kH, trap_and_island, no_exit);
    CHECK(((escaped == layout::GridPoint{5, 5}) || (escaped == layout::GridPoint{6, 5})));

    // Single passable cell with no neighbors still returns that cell rather than (0, 0).
    const auto only_3_4 = [](int x, int y) noexcept { return x == 3 && y == 4; };
    CHECK(layout::ResolveSafeFieldCell(8, 8, kW, kH, only_3_4, no_exit) == layout::GridPoint{3, 4});

    // All-exit map fallback stays inside bounds.
    const auto all_exit = [](int, int) noexcept { return true; };
    const layout::GridPoint exit_fallback =
        layout::ResolveSafeFieldCell(99, 99, kW, kH, all_open, all_exit);
    CHECK(layout::InRect(exit_fallback.x, exit_fallback.y, 0, 0, kW, kH));

    // Empty map returns origin safely.
    CHECK(layout::ResolveSafeFieldCell(5, 5, 0, 0, all_open, no_exit) == layout::GridPoint{0, 0});

    // A flat field can separate the party by a full sprite width. The row
    // remains cardinal in a corridor and never jumps across a height break.
    const auto flat = [](int x, int y) -> std::optional<int>
    { return x >= 0 && y >= 0 && x < kW && y < kH ? std::optional{0} : std::nullopt; };
    const auto open = layout::ResolveFieldLine({5, 6}, kW, kH, 3, flat);
    CHECK(open.lead == layout::GridPoint{5, 6});
    CHECK(open.step == layout::GridPoint{-1, 1});
    const auto corridor = [](int x, int y) -> std::optional<int>
    {
        if (y != 5 || x < 3 || x > 6)
        {
            return {};
        }
        return x == 3 ? 65 : 0;
    };
    const auto path = layout::ResolveFieldLine({3, 5}, kW, kH, 3, corridor);
    CHECK(path.lead == layout::GridPoint{4, 5});
    CHECK(path.step == layout::GridPoint{1, 0});
    // A walkable buttress can hold a center but clips a follower's boots.
    // Stay on this deck even when the drop also has walkable cells.
    const auto landing = [](int x, int y) -> std::optional<int>
    {
        if (x < 0 || x >= 9 || y < 0 || y >= 7)
        {
            return {};
        }
        return y == 0 || (y >= 5 && x >= 3) || (x == 4 && y == 4) ? -256 : 0;
    };
    constexpr layout::FieldLine edge{{5, 2}, {-1, 1}};
    const auto clear = layout::ClearStageLine(edge, 3, landing, landing);
    CHECK(clear.lead == layout::GridPoint{4, 2});
    CHECK(clear.step == edge.step);
    const auto flat_prop = layout::ClearStageLine(edge, 3, landing, flat);
    CHECK(flat_prop.lead == edge.lead);
    CHECK(flat_prop.step == edge.step);
    CHECK(layout::ClearStageLine(edge, 1, landing, landing).lead == edge.lead);
    CHECK(layout::ClearStageLine(open, 3, flat, flat).lead == open.lead);
    CHECK(layout::ClearStageLine(path, 3, corridor, corridor).lead == path.lead);

    const auto islands = [](int x, int y) -> std::optional<int>
    { return x + y == 5 && x >= 0 && y >= 0 ? std::optional{0} : std::nullopt; };
    CHECK(layout::ResolveFieldLine({2, 3}, kW, kH, 2, islands).lead.x == -1);
}

TEST_CASE("dev room ClampToWalkableRoomCell and fsm exit-from-any-room preserve bookmark")
{
    CHECK(layout::ClampToWalkableRoomCell(layout::kGrandHallID, 50, 40) ==
          layout::GridPoint{50, 40});
    const layout::GridPoint hall_clamped =
        layout::ClampToWalkableRoomCell(layout::kGrandHallID, -5, -5);
    CHECK(layout::RoomAt(hall_clamped.x, hall_clamped.y) != nullptr);

    const layout::GridPoint sub_low = layout::ClampToWalkableRoomCell(layout::kRoomCombatLab, 0, 0);
    CHECK(sub_low == layout::GridPoint{layout::kSubRoomX0, layout::kSubRoomY0});
    const layout::GridPoint sub_high =
        layout::ClampToWalkableRoomCell(layout::kRoomCombatLab, 999, 999);
    CHECK(sub_high == layout::GridPoint{layout::kSubRoomX1 - 1, layout::kSubRoomY1 - 1});

    layout::Fsm fsm{};
    CHECK(fsm.BeginEnterGrandHall(37, 0x00128000, 0x00248000, 0x00030000, layout::kFacingWest));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginEnterSubRoom(layout::kRoomCombatLab, 2, {80, 40}, layout::kFacingWest));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginBattlePreview({50, 40}, layout::kFacingNorth));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginReturnFromBattle());
    CHECK(fsm.CompleteTransition());

    // Field return bookmark survives sub-room and in-arena battle transitions.
    CHECK(fsm.phase == Phase::SubRoom);
    CHECK(fsm.ctx.return_field_area == 37);
    CHECK(fsm.ctx.return_field_x == 0x00128000);
    CHECK(fsm.ctx.return_field_y == 0x00248000);
    CHECK(fsm.ctx.return_field_z == 0x00030000);
    CHECK(fsm.ctx.return_field_facing == layout::kFacingWest);

    // Exiting directly from a SubRoom is allowed and clears state cleanly.
    CHECK(fsm.BeginExitToField());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.phase == Phase::Inactive);
    CHECK(fsm.InvariantsHold());
}

TEST_CASE("dev room saved last area survives sub-rooms and battle transitions")
{
    layout::Fsm fsm{};
    CHECK(fsm.BeginEnterGrandHall(16, 0x00228000, 0x00338000, 0, layout::kFacingSouth));
    fsm.ctx.saved_last_area_id = 15;
    fsm.ctx.saved_last_x = 12;
    fsm.ctx.saved_last_y = 34;
    fsm.ctx.saved_last_cell_type = 0xA0U;
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginEnterSubRoom(layout::kRoomModderSandbox, 8, {19, 61}, layout::kFacingEast));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginBattlePreview({50, 40}, layout::kFacingNorth));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginReturnFromBattle());
    CHECK(fsm.CompleteTransition());
    CHECK((fsm.ctx.saved_last_area_id == 15 && fsm.ctx.saved_last_x == 12 &&
           fsm.ctx.saved_last_y == 34 && fsm.ctx.saved_last_cell_type == 0xA0U));
    CHECK(fsm.BeginReturnToHall());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.ctx.saved_last_area_id == 15);
}

TEST_CASE("dev room state machine enforces typed transitions and request latching")
{
    layout::DevRoomStateMachine sm{};
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Disabled);
    CHECK_FALSE(sm.CanTransitionTo(layout::DevRoomLifecyclePhase::GrandHall));
    CHECK(sm.TransitionTo(layout::DevRoomLifecyclePhase::Idle));
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Idle);

    // Menu-driven entry transitions through Entering -> GrandHall -> SubRoom -> BattlePreview.
    CHECK(sm.fsm.BeginEnterGrandHall(12, 0x00108000, 0x00208000, 0, layout::kFacingEast));
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Entering);
    CHECK(sm.fsm.CompleteTransition());
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::GrandHall);

    sm.map_state = layout::MapBuildState::Ready;
    CHECK(sm.station_latch.Latch(3));
    CHECK_FALSE(sm.station_latch.Latch(3));
    sm.station_latch.Clear();
    CHECK(sm.station_latch.Latch(3));

    sm.workbench_request.Request(2, 5);
    CHECK(sm.workbench_request.TakeRoom() == 2);
    CHECK(sm.workbench_request.TakeTab() == 5);
    CHECK(sm.workbench_request.TakeRoom() == -1);

    CHECK(sm.fsm.BeginEnterSubRoom(layout::kRoomCombatLab, 2, {70, 40}, layout::kFacingWest));
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Entering);
    CHECK(sm.fsm.CompleteTransition());
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::SubRoom);

    CHECK(sm.fsm.BeginBattlePreview({46, 47}, layout::kFacingWest));
    CHECK(sm.fsm.CompleteTransition());
    CHECK(sm.IsEntryAuthorized());
    sm.BeginBattlePreviewWait();
    CHECK(sm.battle_preview_state == layout::BattlePreviewState::WaitingForBattle);
    sm.MarkBattlePreviewActive();
    CHECK(sm.battle_preview_state == layout::BattlePreviewState::Active);
    CHECK(sm.fsm.BeginReturnFromBattle());
    CHECK(sm.fsm.CompleteTransition());
    CHECK(sm.fsm.ctx.active_room_id == layout::kRoomCombatLab);

    CHECK(sm.fsm.BeginExitToField());
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Returning);
    CHECK(sm.fsm.CompleteTransition());
    sm.ResetAll();
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Idle);
    CHECK(sm.map_state == layout::MapBuildState::Unbuilt);
    CHECK(sm.battle_preview_state == layout::BattlePreviewState::Inactive);
    CHECK(sm.station_latch.active_key == -1);

    CHECK(sm.TransitionTo(layout::DevRoomLifecyclePhase::Disabled));
    CHECK(sm.LifecyclePhase() == layout::DevRoomLifecyclePhase::Disabled);
}

TEST_CASE("dev room strictly enforces menu-only gate and blocker snapshot isolation")
{
    layout::DevRoomStateMachine sm{};
    sm.SetEnabled(true); // Even with developer_mode on, world entry stays blocked.
    CHECK_FALSE(sm.IsMenuTransitionArmed());
    CHECK_FALSE(sm.CanEnterAreaFromWorld(layout::kAreaID));
    CHECK(sm.CanEnterAreaFromWorld(12));

    sm.ArmMenuTransition();
    CHECK(sm.IsMenuTransitionArmed());
    CHECK(sm.CanEnterAreaFromWorld(layout::kAreaID));

    sm.entry_blockers.Capture(0x12U, 0x05U, 3U, 7U, 2U, 41U, 19U);
    CHECK(sm.entry_blockers.captured);
    CHECK(sm.entry_blockers.game_flags_masked == 0x12U);
    CHECK(sm.entry_blockers.walk_flags_masked == 0x05U);
    CHECK(sm.entry_blockers.scroll_mode == 3U);
    CHECK(sm.entry_blockers.scroll_step == 7U);
    CHECK(sm.entry_blockers.scene_event_mode == 2U);
    CHECK(sm.entry_blockers.encounter_steps == 41U);
    CHECK(sm.entry_blockers.last_encounter_steps == 19U);

    sm.ResetWorldRoom();
    CHECK_FALSE(sm.IsMenuTransitionArmed());
    CHECK_FALSE(sm.CanEnterAreaFromWorld(layout::kAreaID));
    CHECK_FALSE(sm.entry_blockers.captured);
    CHECK(sm.entry_blockers.encounter_steps == 0U);
}

TEST_CASE("dev room RollbackPending restores phase and blockers after return timeout")
{
    layout::DevRoomStateMachine sm{};
    sm.SetEnabled(true);
    sm.ArmMenuTransition();
    CHECK(sm.IsEntryAuthorized());
    CHECK(sm.fsm.BeginEnterGrandHall(12, 100, 200, 0, layout::kFacingEast));
    CHECK(sm.fsm.CompleteTransition());
    sm.DisarmMenuTransition();
    sm.entry_blockers.Capture(0x12U, 0x05U, 3U, 7U, 2U, 41U, 19U);

    // Timeout during exit while still inside Dev Room reverts to GrandHall and clears pending_kind.
    sm.SetPendingKind(layout::PendingActionKind::Return);
    CHECK(sm.fsm.BeginExitToField());
    CHECK(sm.fsm.phase == Phase::Transitioning);
    CHECK(sm.IsEntryAuthorized());
    CHECK(sm.RollbackPending(true));
    CHECK(sm.fsm.phase == Phase::GrandHall);
    CHECK(sm.pending_kind == layout::PendingActionKind::None);
    CHECK(sm.IsEntryAuthorized());

    // Timeout outside Dev Room resets FSM to Inactive and revokes authorization.
    sm.SetPendingKind(layout::PendingActionKind::Return);
    CHECK(sm.fsm.BeginExitToField());
    CHECK(sm.RollbackPending(false));
    CHECK(sm.fsm.phase == Phase::Inactive);
    CHECK(sm.pending_kind == layout::PendingActionKind::None);
    CHECK_FALSE(sm.IsEntryAuthorized());
}

TEST_CASE("Dark Chrysm Lab terminals route their lit signs to the matching workbench tabs")
{
    using Tab = runtime::DevRoomTab;
    constexpr std::array tabs{Tab::Diagnostics, Tab::Areas, Tab::Bosses,
                              Tab::Items,       Tab::Party, Tab::Abilities};
    constexpr std::array rooms{layout::kRoomDarkLab,   layout::kRoomRetailPreview,
                               layout::kRoomCombatLab, layout::kRoomPartyArmoryLab,
                               layout::kRoomDojo,      layout::kRoomRenderCameraLab};
    static_assert(tabs.size() == layout::kSignCount);
    const auto stations = layout::BuiltInStations();
    const layout::SanctuaryFloor floor(layout::kGrandHallID);
    const auto tiles = layout::SanctuaryTiles(layout::kGrandHallID);
    CHECK(stations.size() >= tabs.size());
    for (std::size_t i = 0; i < std::min(stations.size(), tabs.size()); ++i)
    {
        const auto& station = stations[i];
        CAPTURE(station.id);
        const auto sign = floor[CellIndex(station.x, station.y - layout::kSignOffset)];
        CHECK(sign == layout::kTileSign + i);
        CHECK(tiles[sign].height > 0);
        CHECK(tiles[sign].south == tiles[sign].east);
        CHECK(floor[CellIndex(station.x, station.y)] == layout::kTileStation);
        layout::DevRoomNpcSpec prompt{};
        CHECK(layout::SanctuaryInteraction(layout::kGrandHallID, station.x, station.y, prompt) >=
              0);
        CHECK((prompt.name && std::string_view(prompt.name) == station.label));
        CHECK(prompt.choices.front().action == runtime::DevRoomNpcAction::OpenWorkbench);
        CHECK(prompt.default_tab == static_cast<int>(tabs[i]));
        CHECK(prompt.choice_count > 1);
        CHECK(prompt.choice_count <= runtime::kDevRoomMaxNpcChoices);
        const auto actions = std::span{prompt.choices}.first(static_cast<std::size_t>(
            std::clamp(prompt.choice_count, 0, runtime::kDevRoomMaxNpcChoices)));
        const auto has = [&](runtime::DevRoomNpcAction action, int param)
        {
            return std::ranges::any_of(
                actions, [&](const auto& choice)
                { return choice.action == action && choice.param == param && choice.label; });
        };
        CHECK(has(runtime::DevRoomNpcAction::EnterSubRoom, rooms[i]));
        if (tabs[i] == Tab::Abilities)
        {
            CHECK(has(runtime::DevRoomNpcAction::CycleStageWeather, layout::kChrysmPulse));
            CHECK(has(runtime::DevRoomNpcAction::CycleStageWeather, layout::kLightBankCycle));
        }
        CHECK((prompt.greeting &&
               std::string_view(prompt.greeting).size() < runtime::kDevRoomNameMax));
    }
    layout::DevRoomNpcSpec arena{};
    const auto pos = layout::kDummyArena;
    CHECK(layout::SanctuaryInteraction(layout::kGrandHallID, pos.x - 1, pos.y, arena) >= 0);
    CHECK(arena.choices.front().action == runtime::DevRoomNpcAction::StartDummy);
    CHECK(floor[CellIndex(pos.x, pos.y)] == layout::kTileStation);
    // The projected core at (128,144) emits while retaining opaque ground coverage.
    const auto core = layout::FieldTile(1, layout::kGlassPalette, 0x98);
    CHECK(tiles[floor[CellIndex(layout::kHubX, layout::kHubY)]].surface == core);
    const layout::SanctuaryFloor deck(layout::kRoomDarkLab);
    CHECK(tiles[deck[CellIndex(layout::kSubRoomSpawnX, layout::kSubRoomSpawnY)]].surface == core);
    CHECK(tiles[layout::kTilePad].surface ==
          layout::FieldTile(1, layout::kGlassPalette, layout::kLampCell + 11));
    const auto amber = layout::SanctuaryTiles(layout::kGrandHallID, 0, layout::LabLighting::Amber);
    const auto chrysm =
        layout::SanctuaryTiles(layout::kGrandHallID, 0, layout::LabLighting::Chrysm);
    for (std::size_t i = 0; i < tiles.size(); ++i)
    {
        CHECK(amber[i].height == tiles[i].height);
        CHECK(chrysm[i].height == tiles[i].height);
    }
    CHECK(amber[layout::kTileLantern].south == tiles[layout::kTileLantern].south);
    CHECK(chrysm[layout::kTileLantern].south != tiles[layout::kTileLantern].south);
    for (auto id : {layout::kTilePod, layout::kTilePylon})
    {
        CHECK(amber[id].south != tiles[id].south);
        CHECK(chrysm[id].south == tiles[id].south);
    }
    for (unsigned i = 0; i < layout::kPoolColors * layout::kPoolFaces; ++i)
    {
        const auto id = layout::kTileReflection + i;
        const bool lamp = i < layout::kPoolFaces;
        CHECK((amber[id].surface == tiles[id].surface) == lamp);
        CHECK((chrysm[id].surface == tiles[id].surface) == !lamp);
    }
    // Raised glass must stay in the four fixture cells recognized by the light pass.
    for (auto id :
         {layout::kTileLantern, layout::kTilePod, layout::kTilePylon, layout::kTileConsole})
    {
        const auto face = tiles[id].south;
        CHECK(face >= layout::FieldTile(1, layout::kGlassPalette, layout::kLampCell));
        CHECK(face < layout::FieldTile(1, layout::kGlassPalette, layout::kLampCell + 4));
    }
    using Glass = layout::Glass;
    for (auto glass : {Glass::Honey, Glass::Iris, Glass::Ice, Glass::Mint})
    {
        CHECK(std::ranges::all_of(layout::MakeTrimSheet(glass), [](auto pixel)
                                  { return pixel > 0 && pixel < layout::kPaletteSize; }));
    }
}

TEST_CASE("Sanctuary lighting keeps iris hue and the plaza slopes one unit per corner")
{
    const auto& base = layout::SanctuaryGlow(0);
    CHECK(base != layout::SanctuaryGlow(layout::kGlowSteps / 2));
    for (unsigned phase = 0; phase < layout::kGlowSteps; ++phase)
    {
        const auto& bank = layout::SanctuaryGlow(phase);
        for (unsigned shade = 0; shade < layout::kGlassShades; ++shade)
        {
            const auto ink = layout::Glow(layout::Glass::Iris, shade);
            const auto delta = [&](int shift)
            { return ((base[ink] >> shift) & 31) - ((bank[ink] >> shift) & 31); };
            CHECK(delta(0) == delta(5));
            CHECK(delta(5) == delta(10));
        }
    }
    const auto height = [](int x, int y) { return layout::DeckHeight(layout::kGrandHallID, x, y); };
    CHECK(height(layout::kHubX, layout::kHubY) > height(0, 0));
    for (int x = 0; x < layout::kMapWidth; ++x)
    {
        for (int y = 0; y < layout::kMapHeight; ++y)
        {
            CHECK(std::abs(height(x, y) - height(x + 1, y)) <= 1);
            CHECK(std::abs(height(x, y) - height(x, y + 1)) <= 1);
        }
    }
}

TEST_CASE("Sanctuary galleries use textured faces and leave room for registered stations")
{
    CHECK(layout::SanctuaryTerrainArea(layout::kGrandHallID) == layout::kCastleArea);
    CHECK(layout::SanctuaryTerrainArea(layout::kRoomDarkLab) == layout::kMyriaRoomArea);
    CHECK(layout::SanctuaryActorArea(layout::kRoomDarkLab) == layout::kCastleArea);
    CHECK(layout::SanctuaryPaletteRows(layout::kGrandHallID) == 5U);
    CHECK(layout::SanctuaryPaletteRows(layout::kRoomDarkLab) == 8U);
    for (int id = layout::kGrandHallID; id <= layout::kRoomDarkLab; ++id)
    {
        CHECK(layout::SanctuaryPaletteRows(id) <= layout::kGlassPalette);
    }
    const auto lab = layout::SanctuaryTiles(layout::kRoomDarkLab);
    const layout::SanctuaryFloor deck(layout::kRoomDarkLab);
    const auto reachable = FloodFillFromSpawn(layout::kRoomDarkLab);
    CHECK(lab[layout::kTileWalkway].surface != lab[layout::kTileSubRoomFloor].surface);
    for (const auto pt : layout::SubRoomCustomSlots())
    {
        CHECK(reachable[CellIndex(pt.x, pt.y)]);
    }
    for (std::size_t i = 0; i < kGridCells; ++i)
    {
        if (deck[i] == 0)
        {
            continue;
        }
        const auto& tile = lab[deck[i]];
        CHECK(tile.surface != 0U);
        CHECK(reachable[i] == (tile.height == 0));
        if (tile.height != 0)
        {
            CHECK(tile.south != 0U);
            CHECK(tile.east != 0U);
        }
    }

    const auto tiles = layout::SanctuaryTiles(layout::kRoomCombatLab);
    for (std::size_t i = 1; i < tiles.size(); ++i)
    {
        const auto& tile = tiles[i];
        CHECK((tile.surface >> 28) > 0U);
        CHECK((tile.surface & 0xffU) != 0U);
        if (tile.height != 0)
        {
            CHECK((tile.south >> 28) > 0U);
            CHECK((tile.east >> 28) > 0U);
        }
    }
    layout::SanctuaryFloor floor(layout::kRoomModderSandbox);
    for (std::size_t i = 0; i < layout::kGalleryPageSize; ++i)
    {
        const auto portal = layout::GalleryBay(i, true);
        const auto exhibit = layout::GalleryBay(i, false);
        CHECK(portal == layout::GalleryBay(i + layout::kGalleryPageSize, true));
        floor.Gate(portal.x, portal.y);
        floor.Station(exhibit.x, exhibit.y, 1);
        CHECK(floor[CellIndex(portal.x, portal.y)] == layout::kTileDoorway);
        CHECK(floor[CellIndex(exhibit.x, exhibit.y)] == layout::kTileStation);
    }
    CHECK(floor[CellIndex(layout::kGalleryNext.x, layout::kGalleryNext.y)] != layout::kTileDoorway);
    for (const auto pt : layout::SubRoomCustomSlots())
    {
        CHECK(floor[CellIndex(pt.x, pt.y)] == layout::kTileSubRoomFloor);
    }
}

TEST_CASE("dev room safe entry gate blocks title, credits, scripts, transitions, and dev area")
{
    layout::DevRoomEntryGateInputs safe{};
    safe.is_game_update_main = true;
    safe.is_field_mode = true;
    safe.scenario_id = 3;
    safe.area_id = 37;
    CHECK(layout::CanSafelyEnterDevRoomFromField(safe));

    auto bad = safe;
    bad.is_game_update_main = false;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.is_field_mode = false;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.scenario_id = layout::kScenarioTitleID;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.scenario_id = layout::kScenarioEndingID;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.area_id = layout::kAreaTitleIntroID;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.area_id = layout::kAreaEndGameSaveID;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.area_id = layout::kAreaID;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.blocking_game_flags = 1U;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.blocking_walk_flags = 1U;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.area_scroll_mode = 1U;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.scene_event_mode = 1;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));

    bad = safe;
    bad.area_request_id = 12;
    CHECK_FALSE(layout::CanSafelyEnterDevRoomFromField(bad));
}

TEST_CASE("Sandbox validates disc action, side and arena before a preview can mutate the party")
{
    using enum runtime::SandboxKind;
    const auto valid = [](runtime::SandboxStage stage)
    { return layout::ValidSandboxStage(stage, 199, 56); };
    CHECK(valid({Field, 136}));
    CHECK_FALSE(valid({Field, layout::kAreaID}));
    CHECK_FALSE(valid({Field, 199}));
    CHECK(valid({Dummy}));
    CHECK(valid({Dummy, -1, -1, -1, runtime::kSandboxParty, 91, true}));
    CHECK_FALSE(valid({Dummy, -1, 13}));
    CHECK_FALSE(valid({Dummy, 11, 16}));
    CHECK_FALSE(valid({Dummy, -1, -1, -1, runtime::kSandboxEnemy}));
    CHECK(valid({Battle, -1, 13}));
    CHECK(valid({Battle, -1, 35}));
    CHECK(valid({Battle, -1, 55}));
    CHECK_FALSE(valid({Battle, -1, 56}));
    CHECK_FALSE(valid({Battle, 120, 35, 0}));
    CHECK(valid({Battle, 24, -1, 7}));
    CHECK_FALSE(valid({Battle, 24, -1, 8}));
    CHECK(valid({Ability, -1, 47, -1, 7, 0}));
    CHECK(valid({Ability, -1, 35, -1, runtime::kSandboxEnemy, 1}));
    CHECK_FALSE(valid({Ability, -1, 35, -1, 0, 1}));
    CHECK(valid({Ability, 13, -1, 0, 10, 215, true}));
    CHECK(valid({Ability, -1, 55, -1, runtime::kSandboxEnemy, 227}));
    CHECK_FALSE(valid({Ability, -1, 55, -1, 0, 228}));
    CHECK_FALSE(valid({Ability, -1, 55, -1, 11, 91}));
    CHECK_FALSE(valid({Ability, -1, 55, -1, 1, 111}));
    CHECK(valid({Ability, -1, 47, -1, 7, 151, false, 5}));
    CHECK_FALSE(valid({Ability, -1, 47, -1, 1, 151}));
    CHECK_FALSE(valid({Ability, -1, 47, -1, 7, 151, true}));
    CHECK_FALSE(valid({Ability, -1, 47, -1, 7, 151, false, 15}));
    CHECK_FALSE(valid({Ability, -1, 47, -1, 7, 217}));
    CHECK_FALSE(valid({Aura, -1, 35, -1, 0, -1}));
    constexpr int count = static_cast<int>(runtime::kPreviewAuras.size());
    for (int i = 0; i < count; ++i)
    {
        CHECK(valid({Aura, -1, 35, -1, 0, i}));
    }
    CHECK_FALSE(valid({Aura, -1, 35, -1, 0, count}));
    for (const int module : runtime::kSandboxEffectModules)
    {
        CHECK(valid({EffectModule, -1, 35, -1, 0, module}));
    }
    CHECK_FALSE(valid({EffectModule, -1, 35, -1, 0, 999}));
}

TEST_CASE("Sandbox query is optional and does not enumerate as a mod")
{
    runtime::DevRoom services{};
    CHECK(runtime::Sandbox(services) == nullptr);
    services.extension = [](int index, runtime::DevRoomExtension& out)
    {
        static runtime::SandboxServices api{.active = [] { return true; }};
        out = {.name = "sandbox.1", .context = &api};
        return index == runtime::kSandboxQuery;
    };
    CHECK(runtime::Sandbox(services) != nullptr);
    if (const auto* api = runtime::Sandbox(services))
    {
        CHECK(api->active());
    }
    runtime::DevRoomExtension record{};
    CHECK_FALSE(services.extension(0, record));
}

TEST_CASE("dev room scripted encounter table matches canonical encounter_table.json 55/55")
{
    namespace fs = std::filesystem;
    fs::path root = fs::current_path();
    while (!root.empty() &&
           !fs::exists(root / "third_party/bof3-decomp/exports/encounter_table.json"))
    {
        const fs::path parent = root.parent_path();
        if (parent == root)
        {
            break;
        }
        root = parent;
    }
    const fs::path json_path = root / "third_party/bof3-decomp/exports/encounter_table.json";
    const fs::path inc_path = root / "src/games/bof3/dev/data_dev_room.inc";
    CHECK(fs::exists(json_path));
    CHECK(fs::exists(inc_path));
    if (!fs::exists(json_path) || !fs::exists(inc_path))
    {
        return;
    }

    auto read_all = [](const fs::path& p)
    {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    };
    const std::string json_text = read_all(json_path);
    yyjson_doc* doc = yyjson_read(json_text.data(), json_text.size(), 0);
    CHECK(doc != nullptr);
    if (doc == nullptr)
    {
        return;
    }
    yyjson_val* root_val = yyjson_doc_get_root(doc);

    // Assert camera_defaults.angle == (-682, 0, 512) so camera_offset_y is never confused with vz.
    yyjson_val* cam = yyjson_obj_get(root_val, "camera_defaults");
    yyjson_val* angle = cam != nullptr ? yyjson_obj_get(cam, "angle") : nullptr;
    CHECK(angle != nullptr);
    if (angle != nullptr)
    {
        CHECK(yyjson_get_int(yyjson_obj_get(angle, "vx")) == -682);
        CHECK(yyjson_get_int(yyjson_obj_get(angle, "vy")) == 0);
        CHECK(yyjson_get_int(yyjson_obj_get(angle, "vz")) == 512);
    }

    const std::string inc_text = read_all(inc_path);
    const std::size_t pos = inc_text.find("kDevScriptedEncounters[");
    const std::size_t end = pos != std::string::npos ? inc_text.find("};", pos) : std::string::npos;
    CHECK(pos != std::string::npos);
    CHECK(end != std::string::npos);
    if (pos == std::string::npos || end == std::string::npos)
    {
        yyjson_doc_free(doc);
        return;
    }
    const std::string body = inc_text.substr(pos, end - pos);

    struct IncRow
    {
        int id = 0;
        int area_id = 0;
        double origin_x = 0.0;
        double origin_y = 0.0;
        int camera_offset_y = 0;
    };

    std::vector<IncRow> inc_rows;
    const std::regex row_re(
        R"(\{(\d+),\s*(\d+),\s*"[^"]+",\s*([0-9.]+),\s*([0-9.]+)(?:,\s*(-?\d+))?[^}]*\})");
    for (std::sregex_iterator it(body.begin(), body.end(), row_re), stop; it != stop; ++it)
    {
        IncRow row{};
        row.id = std::stoi((*it)[1].str());
        row.area_id = std::stoi((*it)[2].str());
        row.origin_x = std::stod((*it)[3].str());
        row.origin_y = std::stod((*it)[4].str());
        row.camera_offset_y = (*it)[5].matched ? std::stoi((*it)[5].str()) : 0;
        inc_rows.push_back(row);
    }

    yyjson_val* encounters = yyjson_obj_get(root_val, "encounters");
    CHECK(encounters != nullptr);
    const std::size_t json_count = encounters != nullptr ? yyjson_arr_size(encounters) : 0U;
    CHECK(json_count == 55U);
    CHECK(inc_rows.size() == 55U);
    if (encounters == nullptr || json_count != 55U || inc_rows.size() != 55U)
    {
        yyjson_doc_free(doc);
        return;
    }

    for (std::size_t i = 0U; i < 55U; ++i)
    {
        yyjson_val* enc = yyjson_arr_get(encounters, i);
        yyjson_val* field_area = yyjson_obj_get(enc, "field_area");
        yyjson_val* arena = yyjson_obj_get(enc, "battle_arena");
        CHECK(field_area != nullptr);
        CHECK(arena != nullptr);
        if (field_area == nullptr || arena == nullptr)
        {
            continue;
        }
        const int id = yyjson_get_int(yyjson_obj_get(enc, "id"));
        const int area_id = yyjson_get_int(yyjson_obj_get(field_area, "area_id"));
        const double ox = yyjson_get_num(yyjson_obj_get(arena, "origin_x"));
        const double oy = yyjson_get_num(yyjson_obj_get(arena, "origin_y"));
        const int cam_y = yyjson_get_int(yyjson_obj_get(arena, "camera_offset_y"));
        INFO("encounter index " << i << " id=" << id);
        CHECK(inc_rows[i].id == id);
        CHECK(inc_rows[i].area_id == area_id);
        CHECK(std::abs(inc_rows[i].origin_x - ox) < 1e-6);
        CHECK(std::abs(inc_rows[i].origin_y - oy) < 1e-6);
        CHECK(inc_rows[i].camera_offset_y == cam_y);
    }
    yyjson_doc_free(doc);
}
