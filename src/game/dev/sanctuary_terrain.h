#pragma once

#include "game/dev/dev_room_layout.h"

#include <array>
#include <cstdint>

namespace bof3::detail
{
// Wyndia Castle's 8-bit atlas. The PS1 cell renderer derives four UVs from
// the low byte. Higher bits select the texture page, CLUT row and modulation.
inline constexpr int kCastleArea = 39;
inline constexpr std::uint16_t kTileDais = kTileArena + 1;
inline constexpr std::uint16_t kTileCoping = kTileDais + 1;
inline constexpr std::uint16_t kTileRunner = kTileCoping + 1;
inline constexpr std::uint16_t kTileInlay = kTileRunner + 1;
inline constexpr std::uint16_t kTileGateway = kTileInlay + 1;

struct SanctuaryTile
{
    std::uint32_t surface;
    std::uint32_t south = 0;
    std::uint32_t east = 0;
    std::uint8_t height = 0;
};

[[nodiscard]] constexpr std::uint32_t CastleTile(unsigned page, unsigned palette, unsigned uv,
                                                 unsigned light = 128U)
{
    return (page << 28U) | (palette << 24U) | (light << 16U) | uv;
}

// Wall faces follow the top descriptor in south, east order. When only
// one edge is exposed the engine uses the first face for either direction.
[[nodiscard]] inline auto SanctuaryTiles(int room, std::uint32_t custom_color = 0)
{
    constexpr auto stone = CastleTile(1, 1, 0x08);
    constexpr auto marble = CastleTile(2, 4, 0x7d);
    constexpr auto grass = CastleTile(1, 1, 0x11);
    constexpr auto azure = CastleTile(2, 2, 0x44);
    constexpr auto jade = CastleTile(2, 4, 0x46);
    constexpr auto velvet = CastleTile(2, 4, 0x98);
    constexpr auto gold = CastleTile(2, 4, 0x3d);
    constexpr auto brick = CastleTile(1, 1, 0x07, 104);
    constexpr auto flute = CastleTile(1, 1, 0x18);
    constexpr auto cornice = CastleTile(1, 1, 0x06);
    constexpr auto ruby = CastleTile(2, 4, 0x87);
    constexpr std::array floors{
        marble, grass, velvet, gold, jade, azure, stone, ruby, CastleTile(2, 4, 0x45)};
    std::array<SanctuaryTile, kTileGateway + 1> tiles{};
    tiles[kTileWall] = {cornice, brick, brick, 8};
    tiles[kTileCorridor] = {stone};
    tiles[kTilePad] = {CastleTile(2, 4, 0x4c, 106)};
    tiles[kTileStation] = {CastleTile(2, 4, 0xba)};
    for (std::size_t i = 0; i < floors.size(); ++i)
    {
        tiles[kTileWingBase + i] = {floors[i]};
    }
    tiles[kTileDoorway] = {CastleTile(1, 1, 0x82, 176)};
    tiles[kTileReturnDoorway] = {CastleTile(2, 4, 0xa0, 116)};
    const auto* spec = FindRoomSpec(room);
    const auto floor = spec ? floors[static_cast<std::size_t>(spec->home_wing)]
                            : floors[(custom_color >> 24U) % floors.size()];
    tiles[kTileSubRoomFloor] = {floor};
    tiles[kTileCarpet] = {velvet};
    tiles[kTileWalkway] = {azure};
    tiles[kTileColumn] = {gold, flute, flute, 24};
    tiles[kTileArena] = {marble};
    tiles[kTileDais] = {ruby, cornice, cornice, 4};
    tiles[kTileCoping] = {CastleTile(1, 1, 0x04), brick, brick, 5};
    tiles[kTileRunner] = {jade};
    tiles[kTileInlay] = {gold};
    tiles[kTileGateway] = {CastleTile(2, 4, 0xba, 152), flute, flute, 18};
    return tiles;
}

inline constexpr std::uint16_t kFaceStride = 3;
inline constexpr std::size_t kSanctuaryTileWords = (kTileGateway + 1U) * kFaceStride;
inline constexpr int kSanctuaryCells = kMapWidth * kMapHeight;

// The tile plan is also the collision map. Empty space and raised
// architecture are impassable, including the centers of exhibit plinths.
class SanctuaryFloor
{
public:
    explicit SanctuaryFloor(int room)
    {
        if (room == kGrandHallID)
        {
            BuildHub();
        }
        else
        {
            BuildWing(room);
        }
        for (int y = 1; y < kMapHeight - 1; ++y)
        {
            for (int x = 1; x < kMapWidth - 1; ++x)
            {
                if (At(x, y) <= kTileWall)
                {
                    continue;
                }
                for (int dy = -1; dy <= 1; ++dy)
                {
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        if (!At(x + dx, y + dy))
                        {
                            At(x + dx, y + dy) = kTileWall;
                        }
                    }
                }
            }
        }
    }

    [[nodiscard]] std::uint16_t operator[](std::size_t index) const { return grid_[index]; }

    void Gate(int x, int y, bool horizontal = true)
    {
        At(x, y) = kTileDoorway;
        const int dx = horizontal ? 1 : 0;
        const int dy = horizontal ? 0 : 1;
        At(x - dx, y - dy) = At(x + dx, y + dy) = kTileGateway;
    }

    void Station(int x, int y, int radius, bool pager = false)
    {
        for (int dy = -radius; dy <= radius; ++dy)
        {
            for (int dx = -radius; dx <= radius; ++dx)
            {
                if (!InRect(x + dx, y + dy, 0, 0, kMapWidth, kMapHeight))
                {
                    continue;
                }
                auto& tile = At(x + dx, y + dy);
                if (tile > kTileWall && tile != kTileDoorway && tile != kTileReturnDoorway &&
                    tile != kTileGateway && tile != kTileDais && tile != kTileColumn &&
                    tile != kTileCoping)
                {
                    tile = pager ? kTileRunner : kTileStation;
                }
            }
        }
    }

private:
    std::array<std::uint16_t, kSanctuaryCells> grid_{};

    std::uint16_t& At(int x, int y) { return grid_[static_cast<std::size_t>((y * kMapWidth) + x)]; }

    void Fill(int left, int top, int right, int bottom, std::uint16_t tile)
    {
        for (int y = top; y < bottom; ++y)
        {
            for (int x = left; x < right; ++x)
            {
                At(x, y) = tile;
            }
        }
    }

    void BuildHub()
    {
        for (auto rooms : {Rooms(), OuterSouthCorridors()})
        {
            for (const auto& rect : rooms)
            {
                Fill(rect.x0, rect.y0, rect.x1, rect.y1, rect.tile);
            }
        }
        Fill(49, 26, 52, 54, kTileWalkway);
        Fill(34, 39, 66, 42, kTileWalkway);
        Fill(46, 37, 55, 44, kTileCarpet);
        for (int x : {43, 56})
        {
            for (int y : {35, 44})
            {
                At(x, y) = kTileColumn;
            }
        }
        Fill(kPadX0, kPadY0, kPadX1, kPadY1, kTilePad);
        for (const auto& st : BuiltInStations())
        {
            Station(st.x, st.y, kStationPadHalfExtent);
        }
        for (const auto& door : GrandHallDoorways())
        {
            Gate(door.pos.x, door.pos.y, door.pos.x == door.return_pos.x);
        }
    }

    void BuildWing(int room)
    {
        Fill(kSubRoomX0, kSubRoomY0, kSubRoomX1, kSubRoomY1, kTileSubRoomFloor);
        Fill(48, 33, 53, 52, kTileWalkway);
        Fill(36, 35, 65, 43, kTileInlay);
        Fill(37, 36, 64, 42, kTileCarpet);
        if (room == kRoomCombatLab || room == kRoomSpellVfxLab || room == kRoomEnemyMenagerie)
        {
            Fill(37, 34, 64, 49, kTileInlay);
            Fill(38, 35, 63, 48, kTileArena);
        }
        else if (room == kRoomDojo)
        {
            for (int x : {40, 48, 56})
            {
                Fill(x, 36, x + 5, 42, kTileRunner);
            }
        }
        else if (room == kRoomRenderCameraLab || room == kRoomAudioReverbLab)
        {
            for (int x : {44, 56})
            {
                for (int y : {35, 42})
                {
                    At(x, y) = kTileColumn;
                }
            }
        }
        for (int x : {kSubRoomX0 + 2, kSubRoomX1 - 3})
        {
            for (int y : {kSubRoomY0 + 2, kSubRoomY1 - 3})
            {
                At(x, y) = kTileColumn;
            }
        }
        Fill(kSubRoomReturnX - 1, kSubRoomReturnY - 1, kSubRoomReturnX + 2, kSubRoomReturnY + 2,
             kTileReturnDoorway);
        At(kSubRoomReturnX - 2, kSubRoomReturnY) = At(kSubRoomReturnX + 2, kSubRoomReturnY) =
            kTileGateway;
        for (const auto& npc : SanctuaryNpcs())
        {
            if (npc.room_id != room)
            {
                continue;
            }
            if (npc.enemy_slot >= 0)
            {
                Fill(npc.x - 1, npc.y - 1, npc.x + 2, npc.y + 2, kTileInlay);
                At(npc.x, npc.y) = kTileDais;
            }
            else if (room == kRoomPartyArmoryLab)
            {
                Fill(npc.x - 2, npc.y + 1, npc.x + 3, npc.y + 2, kTileCoping);
            }
        }
        if (const auto* spec = FindRoomSpec(room))
        {
            for (int i = 0; i < spec->station_count; ++i)
            {
                const auto& st = spec->stations[static_cast<std::size_t>(i)];
                Station(st.x, st.y, kStationPadHalfExtent);
            }
        }
    }
};

[[nodiscard]] constexpr int SanctuaryActorArea(int room) noexcept
{
    switch (room)
    {
    case kRoomCombatLab:
        return 27; // McNeil Manor
    case kRoomSpellVfxLab:
        return 119; // Hidden Factory
    case kRoomEnemyMenagerie:
        return 9; // Cedar Woods
    default:
        return kCastleArea;
    }
}
} // namespace bof3::detail
