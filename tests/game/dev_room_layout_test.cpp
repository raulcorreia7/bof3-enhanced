#include "game/dev_room_layout.h"

#include <array>
#include <cstddef>
#include <doctest.h>
#include <queue>
#include <utility>

namespace
{
namespace layout = game::dev_room_layout;

constexpr std::size_t CellIndex(int x, int y) noexcept
{
    return static_cast<std::size_t>((y * layout::kMapWidth) + x);
}

std::array<bool, layout::kMapWidth * layout::kMapHeight> FloodFillFromHub()
{
    std::array<bool, layout::kMapWidth * layout::kMapHeight> visited{};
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
