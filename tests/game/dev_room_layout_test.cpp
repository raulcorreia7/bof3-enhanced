#include "game/dev/dev_room_layout.h"

#include "runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <queue>
#include <string_view>
#include <utility>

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
    const auto visited = FloodFillFromHub();
    std::array<bool, layout::kBuiltInWingCount> seen_wings{};
    std::array<bool, 16> seen_ids{};
    int retail_preview_count = 0;

    for (const layout::RoomSpec& spec : layout::kContentRooms)
    {
        CHECK(spec.id > layout::kGrandHallID);
        CHECK(spec.id < layout::kCustomRoomIDBase);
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
    CHECK(!layout::IsValidCustomRoomID(-1));
    CHECK(!layout::IsValidCustomRoomID(0));
    CHECK(!layout::IsValidCustomRoomID(layout::kRoomRetailPreview));
    CHECK(!layout::IsValidCustomRoomID(layout::kCustomRoomIDBase - 1));
    CHECK(layout::IsValidCustomRoomID(layout::kCustomRoomIDBase));
    CHECK(layout::IsValidCustomRoomID(250));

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

TEST_CASE("dev room sanctuary npcs are reachable, non-overlapping, and clear of pads")
{
    const auto visited = FloodFillFromHub();
    CHECK(layout::kSanctuaryNpcs.size() == 16U);
    CHECK(layout::FindNpcSpec(-1) == nullptr);
    CHECK(layout::FindNpcSpec(static_cast<int>(layout::kSanctuaryNpcs.size())) == nullptr);

    for (std::size_t i = 0; i < layout::kSanctuaryNpcs.size(); ++i)
    {
        const layout::DevRoomNpcSpec& npc = layout::kSanctuaryNpcs[i];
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
            CHECK(npc.choices[static_cast<std::size_t>(c)].label != nullptr);
            CHECK(npc.choices[static_cast<std::size_t>(c)].action !=
                  runtime::DevRoomNpcAction::None);
        }

        if (npc.room_id == layout::kGrandHallID)
        {
            CHECK(layout::RoomAt(npc.x, npc.y) != nullptr);
            CHECK(visited[CellIndex(npc.x, npc.y)]);
            CHECK(!layout::ReturnPadContains(npc.x, npc.y));
            CHECK(layout::FindDoorwayAt(npc.x, npc.y) == nullptr);
            for (const layout::StationSpec& st : layout::kBuiltInStations)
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
                    CHECK(!layout::RoomStationPadContains(
                        spec->stations[static_cast<std::size_t>(s)], npc.x, npc.y));
                }
            }
            for (const layout::GridPoint& slot : layout::kSubRoomCustomSlots)
            {
                CHECK(!(slot == layout::GridPoint{npc.x, npc.y}));
            }
        }

        for (std::size_t j = i + 1U; j < layout::kSanctuaryNpcs.size(); ++j)
        {
            const layout::DevRoomNpcSpec& other = layout::kSanctuaryNpcs[j];
            if (other.room_id == npc.room_id)
            {
                CHECK((npc.x != other.x || npc.y != other.y));
            }
        }

        CHECK(layout::FindNearbyNpc(npc.room_id, npc.x, npc.y) == static_cast<int>(i));
    }

    CHECK(layout::FindNearbyNpc(layout::kGrandHallID, 45 + layout::kNpcInteractRadius,
                                36 + layout::kNpcInteractRadius) == 0);
    CHECK(layout::FindNearbyNpc(layout::kGrandHallID, 45 + layout::kNpcInteractRadius + 1, 36) ==
          -1);
    CHECK(layout::FindNearbyNpc(layout::kRoomSpellVfxLab, 45, 36) == -1);
}

TEST_CASE("dev room test loadouts are valid and include unlocked and status presets")
{
    CHECK(layout::kTestLoadouts.size() == 6U);
    bool has_unlocked_255 = false;
    bool has_status_kit = false;
    for (const layout::DevRoomTestLoadoutSpec& spec : layout::kTestLoadouts)
    {
        CHECK(spec.name != nullptr);
        CHECK(std::string_view(spec.name).size() > 0U);
        CHECK(spec.level >= 1);
        CHECK(spec.hp > 0);
        CHECK(spec.ap > 0);
        if (spec.level == 255)
        {
            has_unlocked_255 = true;
        }
        if (spec.status_kit)
        {
            has_status_kit = true;
        }
    }
    CHECK(has_unlocked_255);
    CHECK(has_status_kit);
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

TEST_CASE("dev room transition return positions, saved last area, and tile swatches are valid")
{
    // Verify return positions for all key wings stay strictly walkable in Grand Hall.
    constexpr std::array<std::pair<int, layout::GridPoint>, 5> kWingReturns = {{
        {layout::kRoomModderSandbox, {19, 61}},
        {layout::kRoomCombatLab, {80, 40}},
        {layout::kRoomPartyArmoryLab, {20, 40}},
        {layout::kRoomRetailPreview, {50, 17}},
        {layout::kRoomSpellVfxLab, {50, 64}},
    }};
    for (const auto& [room_id, ret_pos] : kWingReturns)
    {
        const layout::DoorwaySpec* dw = layout::FindDoorwayForRoom(room_id);
        CHECK(dw != nullptr);
        if (dw != nullptr)
        {
            CHECK(dw->return_pos == ret_pos);
        }
        CHECK(layout::RoomAt(ret_pos.x, ret_pos.y) != nullptr);
        CHECK(layout::ClampToWalkableRoomCell(layout::kGrandHallID, ret_pos.x, ret_pos.y) ==
              ret_pos);
    }

    // Verify saved_last_area_id context survives sub-rooms and in-arena battle transitions.
    layout::Fsm fsm{};
    CHECK(fsm.BeginEnterGrandHall(16, 0x00228000, 0x00338000, 0, layout::kFacingSouth));
    fsm.ctx.saved_last_area_id = 15;
    fsm.ctx.saved_last_x = 12;
    fsm.ctx.saved_last_y = 34;
    fsm.ctx.saved_last_cell_type = 0xA0U;
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginEnterSubRoom(layout::kRoomModderSandbox, 8, {19, 61}, layout::kFacingEast));
    CHECK(fsm.phase == Phase::Transitioning);
    CHECK(fsm.ctx.target_room_id == layout::kRoomModderSandbox);
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginBattlePreview({50, 40}, layout::kFacingNorth));
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.BeginReturnFromBattle());
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.ctx.saved_last_area_id == 15);
    CHECK(fsm.ctx.saved_last_x == 12);
    CHECK(fsm.ctx.saved_last_y == 34);
    CHECK(fsm.ctx.saved_last_cell_type == 0xA0U);
    CHECK(fsm.BeginReturnToHall());
    CHECK(fsm.phase == Phase::Transitioning);
    CHECK(fsm.ctx.target_room_id == layout::kGrandHallID);
    CHECK(fsm.CompleteTransition());
    CHECK(fsm.ctx.saved_last_area_id == 15);

    // Verify every Area 190 tile swatch uses the 0x0X800000U palette swatch format.
    constexpr std::array<std::uint32_t, 14> kSwatches = {
        layout::kSwatchDoorway,  layout::kSwatchScenario, layout::kSwatchCombat,
        layout::kSwatchVisual,   layout::kSwatchCorridor, layout::kSwatchWall,
        layout::kSwatchAudio,    layout::kSwatchArmory,   layout::kSwatchWorld,
        layout::kSwatchTraining, layout::kSwatchStation,  layout::kSwatchPad,
        layout::kSwatchControl,  layout::kSwatchModder,
    };
    for (const std::uint32_t swatch : kSwatches)
    {
        CHECK((swatch & 0xF0FFFFFFU) == 0x00800000U);
    }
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

    sm.BeginBattlePreviewWait();
    CHECK(sm.battle_preview_state == layout::BattlePreviewState::WaitingForBattle);
    sm.MarkBattlePreviewActive();
    CHECK(sm.battle_preview_state == layout::BattlePreviewState::Active);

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
