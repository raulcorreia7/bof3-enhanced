#pragma once

#include <array>
#include <cstdint>

namespace game::dev_room_layout
{

// The unused retail area 190 slot provides a 100x80 placeholder map bundle.
inline constexpr int kAreaId = 190;
inline constexpr int kMapWidth = 100;
inline constexpr int kMapHeight = 80;

inline constexpr int kHubX = 50;
inline constexpr int kHubY = 40;
inline constexpr int kPadX0 = 48;
inline constexpr int kPadX1 = 53;
inline constexpr int kPadY0 = 39;
inline constexpr int kPadY1 = 42;
inline constexpr int kStationPadHalfExtent = 1; // 3x3 walkable pad around each station anchor.

inline constexpr std::uint16_t kTileWall = 1;
inline constexpr std::uint16_t kTileFloor = 2;
inline constexpr std::uint16_t kTileCorridor = 3;
inline constexpr std::uint16_t kTilePad = 4;
inline constexpr std::uint16_t kTileStation = 5;

struct RoomRect
{
    int x0;
    int y0;
    int x1;
    int y1;
    std::uint16_t tile;
};

struct StationSpec
{
    const char* id;
    int room;
    int x;
    int y;
    const char* label;
    const char* detail;
};

// Connected 3x3 grand VR hall loop: central hub, four cardinal halls, and
// four corner labs linked by outer corridors so every wing is reachable with
// zero dead ends.
inline constexpr std::array<RoomRect, 17> kRooms = {{
    // Center hub and four cardinal halls.
    {42, 34, 58, 46, kTileFloor}, // Hub (Control Room)
    {42, 14, 58, 26, kTileFloor}, // North (World Hall)
    {66, 32, 84, 48, kTileFloor}, // East (Bestiary Hall)
    {16, 32, 34, 48, kTileFloor}, // West (Inventory Hall)
    {42, 54, 58, 68, kTileFloor}, // South (Training Hall)
    // Four corner labs.
    {16, 14, 34, 26, kTileFloor}, // Northwest (Visual & Render Lab)
    {66, 14, 84, 26, kTileFloor}, // Northeast (Audio & Media Lab)
    {66, 54, 84, 68, kTileFloor}, // Southeast (Scenario & Flags Lab)
    {16, 54, 34, 68, kTileFloor}, // Southwest (Modder Extensions Wing)
    // Inner cross corridors from hub.
    {47, 26, 53, 34, kTileCorridor}, // Hub <-> North
    {58, 37, 66, 43, kTileCorridor}, // Hub <-> East
    {34, 37, 42, 43, kTileCorridor}, // Hub <-> West
    {47, 46, 53, 54, kTileCorridor}, // Hub <-> South
    // Outer ring corridors linking the corner labs.
    {34, 18, 42, 22, kTileCorridor}, // NW <-> North
    {58, 18, 66, 22, kTileCorridor}, // North <-> NE
    {22, 26, 28, 32, kTileCorridor}, // NW <-> West
    {72, 26, 78, 32, kTileCorridor}, // NE <-> East
}};

// South perimeter corridors completing the outer loop.
inline constexpr std::array<RoomRect, 4> kOuterSouthCorridors = {{
    {22, 48, 28, 54, kTileCorridor}, // West <-> SW
    {72, 48, 78, 54, kTileCorridor}, // East <-> SE
    {34, 59, 42, 63, kTileCorridor}, // SW <-> South
    {58, 59, 66, 63, kTileCorridor}, // South <-> SE
}};

// Nine generous 3x3 amber station pads mapping to the five workbench halls and
// four dedicated testing labs. `room` indexes the workbench room (0 Control,
// 1 World, 2 Bestiary, 3 Inventory, 4 Training).
inline constexpr std::array<StationSpec, 9> kBuiltInStations = {{
    {"control", 0, 50, 36, "Control Room", "Battle, actors, sprites, flags, and diagnostics."},
    {"world", 1, 50, 20, "World Hall", "All 200 areas, encounters, assets, and mods."},
    {"bestiary", 2, 75, 40, "Bestiary Hall", "Scripted bosses and area enemy templates."},
    {"inventory", 3, 25, 40, "Inventory Hall", "Items, equipment, and shop stocks."},
    {"training", 4, 50, 61, "Training Hall", "Abilities, masters, lessons, party, and genes."},
    {"visual_lab", 0, 25, 20, "Visual Lab", "Sprites, camera, display diagnostics, and overlays."},
    {"audio_lab", 1, 75, 20, "Audio Lab", "BGM audition, diagnostics, and opening movie checks."},
    {"scenario_lab", 0, 75, 61, "Scenario Lab", "Scenario steps, chests, search spots, and flags."},
    {"mod_wing", 1, 25, 61, "Modder Wing", "Luau and native extension rows and stations."},
}};

[[nodiscard]] constexpr bool InRect(int x, int y, int x0, int y0, int x1, int y1) noexcept
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

[[nodiscard]] constexpr bool ReturnPadContains(int x, int y) noexcept
{
    return InRect(x, y, kPadX0, kPadY0, kPadX1, kPadY1);
}

[[nodiscard]] constexpr bool StationPadContains(const StationSpec& station, int x, int y) noexcept
{
    return InRect(x, y, station.x - kStationPadHalfExtent, station.y - kStationPadHalfExtent,
                  station.x + kStationPadHalfExtent + 1, station.y + kStationPadHalfExtent + 1);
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

} // namespace game::dev_room_layout
