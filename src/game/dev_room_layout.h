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
inline constexpr std::uint16_t kTileCorridor = 2;
inline constexpr std::uint16_t kTilePad = 3;
inline constexpr std::uint16_t kTileStation = 4;
inline constexpr std::uint16_t kTileWingBase = 5;
inline constexpr std::uint16_t kTileWingMax = 13;
inline constexpr std::uint16_t kTileFloor = kTileWingBase; // Hub floor tile.

struct GridPoint
{
    int x;
    int y;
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

// Connected 3x3 grand VR hall loop: central hub, four cardinal halls, and
// four corner labs linked by outer corridors so every wing is reachable with
// zero dead ends.
inline constexpr std::array<RoomRect, 17> kRooms = {{
    // Center hub and four cardinal halls.
    {42, 34, 58, 46, kTileWingBase + 0, 0, "Control Room", 0x4E89B8FFU},
    {42, 14, 58, 26, kTileWingBase + 1, 1, "World Hall", 0x47A37DFFU},
    {66, 32, 84, 48, kTileWingBase + 2, 2, "Bestiary Hall", 0xC45B4BFFU},
    {16, 32, 34, 48, kTileWingBase + 3, 3, "Inventory Hall", 0xC99A3EFFU},
    {42, 54, 58, 68, kTileWingBase + 4, 4, "Training Hall", 0x67A857FFU},
    // Four corner labs.
    {16, 14, 34, 26, kTileWingBase + 5, 5, "Visual Lab", 0x8C6CC4FFU},
    {66, 14, 84, 26, kTileWingBase + 6, 6, "Audio Lab", 0x3FA5A5FFU},
    {66, 54, 84, 68, kTileWingBase + 7, 7, "Scenario Lab", 0xC77C43FFU},
    {16, 54, 34, 68, kTileWingBase + 8, 8, "Modder Wing", 0x52B5D9FFU},
    // Inner cross corridors from hub.
    {47, 26, 53, 34, kTileCorridor, -1, "North Corridor", 0x535D6BFFU},
    {58, 37, 66, 43, kTileCorridor, -1, "East Corridor", 0x535D6BFFU},
    {34, 37, 42, 43, kTileCorridor, -1, "West Corridor", 0x535D6BFFU},
    {47, 46, 53, 54, kTileCorridor, -1, "South Corridor", 0x535D6BFFU},
    // Outer ring corridors linking the corner labs.
    {34, 18, 42, 22, kTileCorridor, -1, "Northwest Corridor", 0x535D6BFFU},
    {58, 18, 66, 22, kTileCorridor, -1, "Northeast Corridor", 0x535D6BFFU},
    {22, 26, 28, 32, kTileCorridor, -1, "West Ring", 0x535D6BFFU},
    {72, 26, 78, 32, kTileCorridor, -1, "East Ring", 0x535D6BFFU},
}};

// South perimeter corridors completing the outer loop.
inline constexpr std::array<RoomRect, 4> kOuterSouthCorridors = {{
    {22, 48, 28, 54, kTileCorridor, -1, "Southwest Ring", 0x535D6BFFU},
    {72, 48, 78, 54, kTileCorridor, -1, "Southeast Ring", 0x535D6BFFU},
    {34, 59, 42, 63, kTileCorridor, -1, "Southwest Corridor", 0x535D6BFFU},
    {58, 59, 66, 63, kTileCorridor, -1, "Southeast Corridor", 0x535D6BFFU},
}};

// Nine generous 3x3 amber station pads mapping to the five workbench halls and
// four dedicated testing labs. `room` indexes the workbench room (0 Control,
// 1 World, 2 Bestiary, 3 Inventory, 4 Training).
inline constexpr std::array<StationSpec, 9> kBuiltInStations = {{
    {"control", 0, 50, 36, "Control Room", "Battle, actors, sprites, flags, and diagnostics.",
     0x5FA8E0FFU},
    {"world", 1, 50, 20, "World Hall", "All 200 areas, encounters, assets, and mods.", 0x58C79BFFU},
    {"bestiary", 2, 75, 40, "Bestiary Hall", "Scripted bosses and area enemy templates.",
     0xE07463FFU},
    {"inventory", 3, 25, 40, "Inventory Hall", "Items, equipment, and shop stocks.", 0xE6B856FFU},
    {"training", 4, 50, 61, "Training Hall", "Abilities, masters, lessons, party, and genes.",
     0x80C76DFFU},
    {"visual_lab", 0, 25, 20, "Visual Lab", "Sprites, camera, display diagnostics, and overlays.",
     0xA98AE0FFU},
    {"audio_lab", 1, 75, 20, "Audio Lab", "BGM audition, diagnostics, and opening movie checks.",
     0x54C4C4FFU},
    {"scenario_lab", 0, 75, 61, "Scenario Lab", "Scenario steps, chests, search spots, and flags.",
     0xE0965EFFU},
    {"mod_wing", 1, 25, 61, "Modder Wing", "Luau and native extension rows and stations.",
     0x6FD1F2FFU},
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

[[nodiscard]] constexpr GridPoint ResolveModderSlot(int auto_index) noexcept
{
    const std::size_t idx =
        static_cast<std::size_t>(auto_index < 0 ? 0 : auto_index) % kModderPedestalSlots.size();
    return kModderPedestalSlots[idx];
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

} // namespace game::dev_room_layout