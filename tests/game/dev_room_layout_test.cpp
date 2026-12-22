#include "game/dev_room_layout.h"

#include "runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <doctest.h>
#include <queue>
#include <string_view>
#include <utility>

namespace
{
namespace layout = game::dev_room_layout;
using Phase = machine::DevRoomPhase;

constexpr std::size_t kGridCells =
    static_cast<std::size_t>(layout::kMapWidth) * static_cast<std::size_t>(layout::kMapHeight);

constexpr std::size_t CellIndex(int x, int y) noexcept
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(layout::kMapWidth)) +
           static_cast<std::size_t>(x);
}

std::array<bool, kGridCells> FloodFillFromHub()
{
    std::array<bool, kGridCells> visited{};
    std::queue<std::pair<int, int>> frontier;
    visited[CellIndex(layout::kHubX, layout::kHubY)] = true;
    frontier.emplace(layout::kHubX, layout::kHubY);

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
            if (visited[idx] || layout::RoomAt(nx, ny) == nullptr)
            {
                continue;
            }
            visited[idx] = true;
            frontier.emplace(nx, ny);
        }
    }
    return visited;
}
} // namespace

TEST_CASE("dev room hall loop connects every room and station to the hub")
{
    const auto visited = FloodFillFromHub();
    CHECK(visited[CellIndex(layout::kHubX, layout::kHubY)]);

    for (const layout::RoomRect& room : layout::kRooms)
    {
        const int cx = (room.x0 + room.x1) / 2;
        const int cy = (room.y0 + room.y1) / 2;
        CHECK(visited[CellIndex(cx, cy)]);
    }
    for (const layout::RoomRect& room : layout::kOuterSouthCorridors)
    {
        const int cx = (room.x0 + room.x1) / 2;
        const int cy = (room.y0 + room.y1) / 2;
        CHECK(visited[CellIndex(cx, cy)]);
    }
}

TEST_CASE("dev room station pads are walkable, disjoint, and clear of return pad")
{
    const auto visited = FloodFillFromHub();
    for (std::size_t i = 0; i < layout::kBuiltInStations.size(); ++i)
    {
        const auto& a = layout::kBuiltInStations[i];
        CHECK(a.id != nullptr);
        CHECK(a.label != nullptr);
        CHECK(a.room >= 0);
        CHECK(a.room <= 4);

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

        for (std::size_t j = i + 1U; j < layout::kBuiltInStations.size(); ++j)
        {
            const auto& b = layout::kBuiltInStations[j];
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
    const auto visited = FloodFillFromHub();
    const auto& mod_wing = layout::kBuiltInStations[8];
    for (std::size_t i = 0; i < layout::kModderPedestalSlots.size(); ++i)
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
        for (std::size_t j = i + 1U; j < layout::kModderPedestalSlots.size(); ++j)
        {
            const layout::GridPoint other = layout::kModderPedestalSlots[j];
            CHECK((pt.x != other.x || pt.y != other.y));
        }
    }
    CHECK(layout::ResolveModderSlot(-3).x == layout::kModderPedestalSlots[0].x);
    CHECK(layout::ResolveModderSlot(static_cast<int>(layout::kModderPedestalSlots.size())).x ==
          layout::kModderPedestalSlots[0].x);
}

TEST_CASE("dev room wings have distinct tile indices and station proximity helper")
{
    std::array<bool, 16> seen_tiles{};
    for (int i = 0; i < 9; ++i)
    {
        const auto& room = layout::kRooms[static_cast<std::size_t>(i)];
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
    CHECK(fsm.ctx.active_room_id == layout::kGrandHallId);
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
    CHECK(fsm.ctx.active_room_id == layout::kGrandHallId);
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
    const auto visited = FloodFillFromHub();
    std::array<bool, layout::kBuiltInWingCount> seen_wings{};
    std::array<bool, 16> seen_ids{};
    int retail_preview_count = 0;

    for (const layout::RoomSpec& spec : layout::kContentRooms)
    {
        CHECK(spec.id > layout::kGrandHallId);
        CHECK(spec.id < layout::kCustomRoomIdBase);
        CHECK(!seen_ids[static_cast<std::size_t>(spec.id)]);
        seen_ids[static_cast<std::size_t>(spec.id)] = true;
        CHECK(spec.slug != nullptr);
        CHECK(std::string_view(spec.slug).size() > 0U);
        CHECK(spec.name != nullptr);
        CHECK(spec.subtitle != nullptr);
        CHECK(spec.accent_rgba != 0U);
        CHECK(spec.home_wing >= 0);
        CHECK(spec.home_wing < layout::kBuiltInWingCount);
        CHECK(!seen_wings[static_cast<std::size_t>(spec.home_wing)]);
        seen_wings[static_cast<std::size_t>(spec.home_wing)] = true;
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
        CHECK(layout::FindDoorwayForWing(spec.home_wing) == dw);
        CHECK(layout::FindDoorwayAt(dw->pos.x, dw->pos.y) == dw);
        CHECK(visited[CellIndex(dw->pos.x, dw->pos.y)]);
        CHECK(visited[CellIndex(dw->return_pos.x, dw->return_pos.y)]);
        CHECK(!layout::DoorwayContains(*dw, dw->return_pos.x, dw->return_pos.y));
        CHECK(!layout::ReturnPadContains(dw->pos.x, dw->pos.y));
        CHECK(layout::FindDoorwayAt(dw->return_pos.x, dw->return_pos.y) == nullptr);

        // Doorway must stay strictly clear of every built-in station pad and modder pedestal.
        for (const layout::StationSpec& st : layout::kBuiltInStations)
        {
            CHECK(!layout::StationPadContains(st, dw->pos.x, dw->pos.y));
        }
        for (const layout::GridPoint& slot : layout::kModderPedestalSlots)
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
            const layout::RoomStationSpec& st = spec.stations[static_cast<std::size_t>(i)];
            CHECK(st.id != nullptr);
            CHECK(st.label != nullptr);
            CHECK(layout::SubRoomContains(st.x, st.y));
            CHECK(!layout::SubRoomReturnDoorwayContains(st.x, st.y));
            for (int j = i + 1; j < spec.station_count; ++j)
            {
                const layout::RoomStationSpec& other = spec.stations[static_cast<std::size_t>(j)];
                CHECK(!layout::RoomStationPadContains(other, st.x, st.y));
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
    CHECK(!layout::IsValidCustomRoomId(-1));
    CHECK(!layout::IsValidCustomRoomId(0));
    CHECK(!layout::IsValidCustomRoomId(layout::kRoomRetailPreview));
    CHECK(!layout::IsValidCustomRoomId(layout::kCustomRoomIdBase - 1));
    CHECK(layout::IsValidCustomRoomId(layout::kCustomRoomIdBase));
    CHECK(layout::IsValidCustomRoomId(250));

    for (std::size_t i = 0; i < layout::kSubRoomCustomSlots.size(); ++i)
    {
        const layout::GridPoint pt = layout::ResolveSubRoomModderSlot(static_cast<int>(i));
        CHECK(layout::SubRoomContains(pt.x, pt.y));
        CHECK(!layout::SubRoomReturnDoorwayContains(pt.x, pt.y));
        CHECK(!(pt == layout::GridPoint{layout::kSubRoomSpawnX, layout::kSubRoomSpawnY}));
        for (const layout::RoomSpec& spec : layout::kContentRooms)
        {
            for (int s = 0; s < spec.station_count; ++s)
            {
                CHECK(!layout::RoomStationPadContains(spec.stations[static_cast<std::size_t>(s)],
                                                      pt.x, pt.y));
            }
        }
    }
    CHECK(layout::ResolveSubRoomModderSlot(-7) == layout::kSubRoomCustomSlots[0]);
    CHECK(layout::ResolveSubRoomModderSlot(static_cast<int>(layout::kSubRoomCustomSlots.size())) ==
          layout::kSubRoomCustomSlots[0]);
    CHECK(std::string_view(layout::PhaseName(Phase::GrandHall)) == "Grand Hall");
    CHECK(std::string_view(layout::PhaseName(Phase::SubRoom)) == "SubRoom");
    CHECK(std::string_view(layout::PhaseName(Phase::BattlePreview)) == "Battle Preview");
    CHECK(std::string_view(layout::PhaseName(Phase::Transitioning)) == "Transitioning");
}
