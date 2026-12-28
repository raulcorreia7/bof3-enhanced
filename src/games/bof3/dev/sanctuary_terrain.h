#pragma once

#include "games/bof3/dev/dev_room_layout.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace bof3::detail
{
inline constexpr int kCastleArea = 39;
inline constexpr int kMyriaRoomArea = 174;

[[nodiscard]] constexpr int SanctuaryTerrainArea(int room) noexcept
{
    return room == kRoomDarkLab ? kMyriaRoomArea : kCastleArea;
}

// Keep wings with a guide at the end of the aisle one step farther back.
// The lab and custom rooms retain their original door-side bookmark.
[[nodiscard]] inline GridPoint SanctuaryArrival(int room)
{
    if (room == kGrandHallID)
    {
        return {kHubX, kHubY};
    }
    if (!FindRoomSpec(room) || room == kRoomDarkLab)
    {
        return {kSubRoomSpawnX, kSubRoomSpawnY};
    }
    const int steps = room == kRoomDojo || room == kRoomSpriteGallery ? 2 : 4;
    return {kSubRoomSpawnX, kSubRoomSpawnY - steps};
}

inline constexpr std::uint16_t kTileDais = kTileArena + 1;
inline constexpr std::uint16_t kTileCoping = kTileDais + 1;
inline constexpr std::uint16_t kTileRunner = kTileCoping + 1;
inline constexpr std::uint16_t kTileInlay = kTileRunner + 1;
inline constexpr std::uint16_t kTileGateway = kTileInlay + 1;

// Two rows at the end of terrain page 1 are reserved by the Sanctuary map.
// The first eight background rows belong to the castle or station. The next
// is reserved for enamel, before the weather and party palettes.
inline constexpr unsigned kGlassPalette = 8;
inline constexpr unsigned kLampCell = 192;
inline constexpr unsigned kReturnSeal = kLampCell + 16;
inline constexpr std::uint16_t kTileSeal = kTileGateway + 1;
inline constexpr std::uint16_t kTileLantern = kTileSeal + 9;
inline constexpr std::uint16_t kTileTablet = kTileLantern + 1;
inline constexpr std::uint16_t kTileLectern = kTileTablet + 1;
inline constexpr std::uint16_t kTileVault = kTileLectern + 1;
inline constexpr std::uint16_t kTileStud = kTileVault + 1;

[[nodiscard]] constexpr bool IsLectern(const DevRoomNpcSpec& spec)
{
    return spec.enemy_slot < 0 && spec.scene_id == 0;
}

[[nodiscard]] constexpr GridPoint ChamberRadius(const DevRoomNpcSpec& npc)
{
    // The full-size laboratory specimens need clearance beyond their idle pose.
    return npc.room_id == kRoomSpellVfxLab ? GridPoint{6, 6} : GridPoint{5, 4};
}

[[nodiscard]] constexpr GridPoint ChamberDoor(const DevRoomNpcSpec& npc)
{
    const auto radius = ChamberRadius(npc).x;
    return {npc.x + (npc.x < kHubX ? radius : -radius), npc.y};
}

// Viewing markers face into the central aisle. The slug's tail extends
// farther to the left of its foot pivot than its head does to the right.
[[nodiscard]] constexpr GridPoint ViewingTile(const DevRoomNpcSpec& npc)
{
    const int side = npc.x < kHubX ? 1 : -1;
    const int depth = npc.room_id == kRoomSpellVfxLab && side > 0 ? 1 : 2;
    return {npc.x + 2 * side, npc.y - depth * side};
}

enum class Glass : unsigned
{
    Honey,
    Iris,
    Ice,
    Mint
};

[[nodiscard]] constexpr Glass RoomGlass(int room)
{
    switch (room)
    {
    case kRoomSpellVfxLab:
    case kRoomAudioReverbLab:
    case kRoomModderSandbox:
        return Glass::Iris;
    case kRoomRenderCameraLab:
    case kRoomSpriteGallery:
    case kRoomDarkLab:
        return Glass::Ice;
    case kRoomRetailPreview:
    case kRoomDojo:
    case kRoomEnemyMenagerie:
        return Glass::Mint;
    default:
        return Glass::Honey;
    }
}

[[nodiscard]] constexpr std::uint16_t Enamel(unsigned r, unsigned g, unsigned b)
{
    return static_cast<std::uint16_t>(r | (g << 5U) | (b << 10U));
}

// A shared basalt and brass ramp keeps the floor engraving, capitals and glass
// readable in the indexed field pass, including with modern lighting disabled.
inline constexpr std::array kEnamels{
    Enamel(0, 0, 0),    Enamel(4, 4, 6),    Enamel(6, 6, 9),    Enamel(9, 9, 12),
    Enamel(12, 12, 15), Enamel(16, 16, 19), Enamel(10, 7, 6),   Enamel(16, 11, 7),
    Enamel(23, 16, 9),  Enamel(28, 22, 14), Enamel(16, 5, 2),   Enamel(28, 12, 3),
    Enamel(31, 22, 7),  Enamel(31, 30, 20), Enamel(9, 6, 18),   Enamel(15, 10, 26),
    Enamel(25, 19, 31), Enamel(31, 29, 31), Enamel(2, 10, 16),  Enamel(3, 18, 24),
    Enamel(11, 28, 31), Enamel(26, 31, 31), Enamel(2, 11, 10),  Enamel(4, 20, 15),
    Enamel(12, 31, 21), Enamel(29, 31, 23), Enamel(3, 4, 7),    Enamel(4, 5, 9),
    Enamel(6, 8, 12),   Enamel(8, 10, 15),  Enamel(11, 13, 16), Enamel(15, 13, 10)};

using HalfTile = std::array<std::string_view, 16>;
inline constexpr HalfTile kBook{
    "66666666", "67788876", "68999988", "68986898", "68999998", "68977798", "68999998", "68977998",
    "68999998", "68977698", "68999998", "68986898", "68999998", "67888887", "66777766", "66111166"};
inline constexpr HalfTile kLanternFace{
    "88888888", "67677888", "13671677", "13671A78", "13671AB9", "13671ABC", "12671BCD", "12671BCD",
    "1267ABCC", "12678889", "12166677", "33767889", "22133211", "12342123", "16778888", "11211111"};
inline constexpr HalfTile kLanternCrown{
    "78888888", "89666667", "86223388", "862337CD", "86238BAA", "8627BA12", "878CA123", "87DA123B",
    "87DA123B", "878CA123", "8627BA12", "86238BAA", "862337CD", "86223388", "89666667", "78888888"};
inline constexpr HalfTile kEnamelStar{
    "33343366", "34336788", "33467228", "33673327", "36783338", "3726838A", "682338BA", "6877BAA2",
    "6877BAA2", "682338BA", "3726838A", "36783338", "33673327", "33467228", "34336788", "33343366"};
inline constexpr HalfTile kMoulding{
    "66666666", "67776667", "67766667", "67666676", "66666766", "66667666", "66676666", "67766667",
    "67766667", "66676666", "66667666", "66666766", "67666676", "67766667", "67776667", "66666666"};
inline constexpr HalfTile kInscription{
    "66777888", "77676778", "18333333", "18888888", "18899999", "18896666", "18899999", "18896776",
    "18899999", "18897669", "18899999", "18888888", "18777777", "67666666", "87778888", "43333333"};
inline constexpr HalfTile kPlinth{
    "67778888", "78788899", "67788888", "63333333", "23333222", "54332333", "44432444", "44321444",
    "44321444", "43321333", "33321233", "22211111", "66666666", "77787888", "66676777", "21222222"};

// The return rune spans nine walkable cells. The centres of opposing edge
// texels are equally distant from the inlay, including across tile seams.
[[nodiscard]] constexpr unsigned SealPigment(int x, int y)
{
    const int dx = std::abs(x * 2 - 47);
    const int dy = std::abs(y * 2 - 47);
    const int r2 = dx * dx + dy * dy;
    const int ring = dx + dy;
    const int axis = std::min(dx, dy);
    if (r2 > 2116)
    {
        return ring >= 86 ? 7 : 3;
    }
    if (r2 >= 1936 || (r2 >= 1156 && r2 < 1296))
    {
        return 8;
    }
    if (axis < 3 || (dx == dy && r2 > 1100))
    {
        return r2 < 64 || r2 > 1600 ? 13 : 9;
    }
    if (r2 >= 1296)
    {
        return (r2 >= 1444 && r2 < 1600) ? 12 : 6;
    }
    if (ring >= 29 && ring < 33)
    {
        return 11;
    }
    if (ring < 14 || (axis <= 5 && ring < 24))
    {
        return ring < 8 ? 13 : 12;
    }
    return r2 < 900 ? 2 : 3;
}

inline constexpr unsigned kTrimWidth = 256;
inline constexpr unsigned kTrimHeight = 32;
using TrimSheet = std::array<std::uint8_t, kTrimWidth * kTrimHeight>;

[[nodiscard]] constexpr TrimSheet MakeTrimSheet(Glass glass)
{
    TrimSheet pixels{};
    for (unsigned y = 0; y < 16; ++y)
    {
        for (unsigned x = 0; x < kTrimWidth; ++x)
        {
            const unsigned cell = x / 16;
            const unsigned u = std::min(x % 16, 15U - x % 16);
            constexpr std::array trim{&kPlinth, &kMoulding, &kInscription, &kBook};
            constexpr std::array lamps{&kLanternFace, &kLanternCrown, &kEnamelStar};
            const auto& art = *(cell < 12 ? lamps[cell / 4] : trim[cell - 12]);
            const char ink = art[y][u];
            const unsigned value = ink >= 'A'
                                       ? 10U + (cell % 4) * 4U + static_cast<unsigned>(ink - 'A')
                                       : static_cast<unsigned>(ink - '0');
            pixels[y * kTrimWidth + x] = static_cast<std::uint8_t>(value);
        }
    }
    for (int y = 0; y < 48; ++y)
    {
        for (int x = 0; x < 48; ++x)
        {
            const unsigned cell = static_cast<unsigned>((y / 16) * 3 + x / 16);
            const auto index = (16U + static_cast<unsigned>(y % 16)) * kTrimWidth + cell * 16U +
                               static_cast<unsigned>(x % 16);
            const unsigned ink = SealPigment(x, y);
            pixels[index] = static_cast<std::uint8_t>(
                ink >= 10 ? ink + 4U * static_cast<unsigned>(glass) : ink);
        }
    }
    // Slate ribs meet across cell seams outside the playable floor.
    for (unsigned y = 0; y < 16; ++y)
    {
        for (unsigned x = 0; x < 16; ++x)
        {
            const unsigned u = std::min(x, 15U - x);
            const unsigned v = std::min(y, 15U - y);
            const unsigned edge = std::min(u, v);
            const unsigned corner = u + v;
            const auto idx = (y + 16) * kTrimWidth + 144 + x;
            const auto stone = edge == 0 ? 26U : (corner < 4 || corner == 9 ? 28U : 27U);
            pixels[idx] = static_cast<std::uint8_t>(stone);
            pixels[idx + 16] = static_cast<std::uint8_t>(corner < 7     ? stone
                                                         : corner >= 12 ? 31
                                                         : corner == 10 ? 29
                                                                        : 26);
        }
    }
    return pixels;
}

struct SanctuaryTile
{
    std::uint32_t surface;
    std::uint32_t south = 0;
    std::uint32_t east = 0;
    std::uint8_t height = 0;
};

// The PS1 cell renderer derives four UVs from the low byte. Higher bits
// select the texture page, CLUT row, modulation and UV orientation.
[[nodiscard]] constexpr std::uint32_t FieldTile(unsigned page, unsigned palette, unsigned uv,
                                                unsigned light = 128U, unsigned orientation = 0U)
{
    return (page << 28U) | (palette << 24U) | ((light | orientation) << 16U) | uv;
}

// Wall faces follow the top descriptor in south, east order. When only
// one edge is exposed the engine uses the first face for either direction.
[[nodiscard]] inline auto SanctuaryTiles(int room, std::uint32_t custom_color = 0)
{
    std::array<SanctuaryTile, kTileStud + 1> tiles{};
    const auto glass = static_cast<unsigned>(RoomGlass(room));
    const auto cap = FieldTile(1, kGlassPalette, kLampCell + 4 + glass);
    const auto sconce = FieldTile(1, kGlassPalette, kLampCell + glass);
    const auto star = FieldTile(1, kGlassPalette, kLampCell + 8 + glass);
    for (unsigned i = 0; i < 9; ++i)
    {
        tiles[kTileSeal + i] = {FieldTile(1, kGlassPalette, kReturnSeal + i)};
    }
    tiles[kTileLantern] = {cap, sconce, sconce, 11};
    tiles[kTileGateway] = {cap, sconce, sconce, 16};
    const auto tablet = FieldTile(1, kGlassPalette, kLampCell + 14);
    tiles[kTileTablet] = {tablet, tablet, tablet, 10};
    const auto wood = FieldTile(1, kGlassPalette, kLampCell + 12);
    tiles[kTileLectern] = {FieldTile(1, kGlassPalette, kLampCell + 15), wood, wood, 9};
    tiles[kTileVault] = {FieldTile(1, kGlassPalette, kReturnSeal + 9, 88)};
    tiles[kTileStud] = {FieldTile(1, kGlassPalette, kReturnSeal + 10, 88)};
    tiles[kTileReturnDoorway] = tiles[kTileSeal + 4];
    if (room == kRoomDarkLab)
    {
        // Myria Station's rails are the same strip turned in opposite directions.
        // Bit 2 turns the UVs a quarter turn, bits 0 and 1 reverse the two axes.
        constexpr unsigned kQuarterTurn = 4;
        constexpr unsigned kMirrorBoth = 3;
        constexpr auto steel = FieldTile(0, 1, 0x10, 184);
        constexpr auto grate = FieldTile(2, 7, 0xad, 176);
        constexpr auto plate = FieldTile(2, 7, 0xae, 160);
        constexpr auto console = FieldTile(0, 1, 0x64);
        constexpr auto cable = FieldTile(0, 1, 0xb0);
        constexpr auto frame = FieldTile(0, 1, 0xa7);
        constexpr auto panel = FieldTile(0, 1, 0x54);
        constexpr auto lamp = FieldTile(2, 7, 0x24);
        constexpr auto beacon = FieldTile(2, 7, 0x14);
        constexpr auto left = FieldTile(1, 4, 0x70, 128, kQuarterTurn | kMirrorBoth);
        constexpr auto right = FieldTile(1, 4, 0x70, 128, kQuarterTurn);
        tiles[kTileWall] = {frame, panel, panel, 8};
        tiles[kTileSubRoomFloor] = {steel};
        tiles[kTileWalkway] = {grate};
        tiles[kTileCarpet] = {plate};
        tiles[kTilePad] = {grate};
        tiles[kTileArena] = {FieldTile(2, 7, 0xa0, 104)};
        tiles[kTileRunner] = {left};
        tiles[kTileInlay] = {right};
        tiles[kTileStation] = {console};
        tiles[kTileCoping] = {frame, cable, cable, 6};
        tiles[kTileColumn] = {lamp, panel, panel, 18};
        tiles[kTileGateway] = {lamp, beacon, beacon, 18};
        tiles[kTileLantern] = {lamp, beacon, beacon, 11};
        return tiles;
    }
    constexpr auto stone = FieldTile(1, 1, 0x08, 112);
    constexpr auto marble = FieldTile(2, 4, 0x4c, 80);
    constexpr auto grass = FieldTile(1, 1, 0x02, 80);
    constexpr auto azure = FieldTile(2, 2, 0x44, 104);
    constexpr auto jade = FieldTile(2, 4, 0x46, 112);
    constexpr auto velvet = FieldTile(2, 4, 0x98, 112);
    constexpr auto parquet = FieldTile(2, 4, 0x3d, 112);
    constexpr auto brick = FieldTile(1, 1, 0x07, 104);
    constexpr auto flute = FieldTile(1, kGlassPalette, kLampCell + 12);
    constexpr auto cornice = FieldTile(1, 1, 0x06);
    constexpr auto ruby = FieldTile(2, 4, 0x87, 104);
    constexpr auto pad = FieldTile(2, 4, 0x4c, 88);
    constexpr auto coping = FieldTile(1, 1, 0x04);
    constexpr std::array floors{
        marble, grass, velvet, parquet, jade, azure, stone, ruby, FieldTile(2, 4, 0x45)};
    tiles[kTileWall] = {cornice, brick, brick, 8};
    tiles[kTileCorridor] = {stone};
    tiles[kTilePad] = {pad};
    tiles[kTileStation] = {star};
    for (std::size_t i = 0; i < floors.size(); ++i)
    {
        tiles[kTileWingBase + i] = {floors[i]};
    }
    tiles[kTileDoorway] = {cap};
    const auto* spec = FindRoomSpec(room);
    const auto floor = spec ? floors[static_cast<std::size_t>(spec->home_wing)]
                            : floors[(custom_color >> 24U) % floors.size()];
    tiles[kTileSubRoomFloor] = {floor};
    tiles[kTileCarpet] = {velvet};
    tiles[kTileWalkway] = {azure};
    tiles[kTileColumn] = {star, flute, flute, 19};
    tiles[kTileArena] = {marble};
    tiles[kTileDais] = {star, flute, flute, 4};
    tiles[kTileCoping] = {coping, brick, brick, 5};
    tiles[kTileRunner] = {RoomGlass(room) == Glass::Honey ? velvet : jade};
    tiles[kTileInlay] = {FieldTile(1, kGlassPalette, kLampCell + 13, 104)};
    return tiles;
}

// The terrain sheet is 8-bit indexed. A short palette would leave colors
// from the previously visited room in any missing row.
[[nodiscard]] inline std::size_t SanctuaryPaletteRows(int room)
{
    std::size_t rows = 0;
    for (const auto& tile : SanctuaryTiles(room))
    {
        for (auto face : {tile.surface, tile.south, tile.east})
        {
            const std::size_t palette = (face >> 24U) & 15U;
            if (palette != kGlassPalette)
            {
                rows = std::max(rows, palette + 1U);
            }
        }
    }
    return rows;
}

inline constexpr std::uint16_t kFaceStride = 3;
inline constexpr std::size_t kSanctuaryTileWords = (kTileStud + 1U) * kFaceStride;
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
        At(x - dx, y - dy) = kTileGateway;
        At(x + dx, y + dy) = kTileTablet;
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
                    tile != kTileCoping && tile < kTileSeal)
                {
                    tile = pager ? kTileRunner : (dx == 0 && dy == 0 ? kTileStation : kTilePad);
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
        Diamond(kHubX, kHubY, 6, kTileInlay);
        Diamond(kHubX, kHubY, 5, kTileCarpet);
        for (int x : {43, 54})
        {
            At(x, 35) = At(x, 44) = kTileLantern;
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

    void BuildDarkLab()
    {
        // The outer rails join the pairs of corner lamps, visible in wide views.
        Fill(kSubRoomX0 + 2, kSubRoomY0 + 3, kSubRoomX0 + 3, kSubRoomY1 - 3, kTileRunner);
        Fill(kSubRoomX1 - 3, kSubRoomY0 + 3, kSubRoomX1 - 2, kSubRoomY1 - 3, kTileInlay);
        // The gratings mark a continuous circuit linking both inspection benches and the exit.
        for (int x : {37, 61})
        {
            Fill(x, 32, x + 2, 48, kTileWalkway);
            Fill(x - 1, 50, x + 3, 54, kTileWalkway);
            Fill(x - 1, 25, x + 3, 29, kTileWalkway);
        }
        Fill(39, 38, 62, 41, kTileWalkway);
        Fill(40, 51, 61, 53, kTileWalkway);
        Fill(40, 27, 61, 29, kTileWalkway);
        // A service hatch on each side of the light strips helps the
        // player read movement against the dark steel during camera turns.
        for (int x : {44, 56})
        {
            for (int y : {34, 45})
            {
                Fill(x - 1, y - 1, x + 1, y + 1, kTileWalkway);
                At(x, y) = kTileCarpet;
            }
        }
        // The brighter rails frame the central runway without crossing the station pads.
        Fill(47, 36, 54, 43, kTileWalkway);
        Fill(49, 28, 52, 34, kTileWalkway);
        Fill(48, 44, 53, 52, kTileArena);
        Fill(49, 45, 52, 52, kTileWalkway);
        for (int x : {46, 54})
        {
            At(x, 43) = kTileLantern;
            At(x, 36) = kTileLantern;
        }
        for (int x : {45, 55})
        {
            At(x, 37) = At(x, 41) = kTileCarpet;
        }
        for (int y : {30, 43})
        {
            Fill(47, y, 48, y + 7, kTileRunner);
            Fill(53, y, 54, y + 7, kTileInlay);
        }
        for (int x : {38, 62})
        {
            Fill(x - 3, 36, x + 4, 37, kTileCoping);
            Fill(x - 4, 38, x + 5, 41, kTileWalkway);
            for (int y : {31, 47})
            {
                Fill(x - 3, y - 2, x + 4, y + 3, kTileCarpet);
                Fill(x - 1, y - 1, x + 2, y + 2, kTileCoping);
                At(x, y) = kTileColumn;
            }
        }
        Fill(47, 28, 54, 29, kTileCoping);
    }

    void Border(int x0, int y0, int x1, int y1, std::uint16_t tile)
    {
        for (int x = x0; x < x1; ++x)
        {
            At(x, y0) = At(x, y1 - 1) = tile;
        }
        for (int y = y0; y < y1; ++y)
        {
            At(x0, y) = At(x1 - 1, y) = tile;
        }
    }

    void Panel(int x0, int y0, int x1, int y1, std::uint16_t edge, std::uint16_t field)
    {
        Fill(x0, y0, x1, y1, edge);
        Fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, field);
    }

    void Diamond(int cx, int cy, int radius, std::uint16_t tile)
    {
        for (int y = cy - radius; y <= cy + radius; ++y)
        {
            const int dy = y < cy ? cy - y : y - cy;
            const int dx = radius - dy;
            Fill(cx - dx, y, cx + dx + 1, y + 1, tile);
        }
    }

    void Aisle(int start, std::uint16_t edge, std::uint16_t surface)
    {
        Fill(48, start, 53, kSubRoomReturnY, edge);
        Fill(49, start, 52, kSubRoomReturnY, surface);
    }

    // One plinth per chamber. Only its aisle-facing door is open.
    void Chamber(const DevRoomNpcSpec& npc)
    {
        const auto [x, y] = GridPoint{npc.x, npc.y};
        const auto [rx, ry] = ChamberRadius(npc);
        Panel(x - rx, y - ry, x + rx + 1, y + ry + 1, kTileWall, kTileArena);
        Diamond(x, y, ry - 1, kTileInlay);
        Diamond(x, y, ry - 2, kTileRunner);
        const auto spot = ViewingTile(npc);
        At(spot.x, spot.y) = kTileStation;
        for (int side : {-1, 1})
        {
            const int column = x + (rx - 1) * side;
            At(column, y - ry + 1) = kTileLantern;
            At(column, y + ry - 1) = kTileCoping;
        }
        At(x, y) = kTileDais;
        const auto door = ChamberDoor(npc);
        Gate(door.x, door.y, false);
    }

    void BuildWingFloor(int room)
    {
        const bool stone_edge = room == kRoomPartyArmoryLab || room == kRoomRetailPreview ||
                                room == kRoomEnemyMenagerie || room == kRoomDojo;
        Border(32, 26, 68, 54, stone_edge ? kTileCorridor : kTileInlay);
        switch (room)
        {
        case kRoomCombatLab:
            Panel(38, 35, 63, 48, kTileInlay, kTileArena);
            Aisle(35, kTileInlay, kTileRunner);
            break;
        case kRoomSpellVfxLab:
            Diamond(50, 41, 12, kTileInlay);
            Diamond(50, 41, 11, kTileArena);
            Diamond(50, 41, 6, kTileInlay);
            Diamond(50, 41, 5, kTileCarpet);
            Aisle(47, kTileInlay, kTileCarpet);
            break;
        case kRoomPartyArmoryLab:
            for (int x : {42, 50, 58})
            {
                Fill(x - 2, 35, x + 3, 42, kTileArena);
            }
            Aisle(34, kTileArena, kTileCarpet);
            Diamond(50, 29, 2, kTileArena);
            break;
        case kRoomSpriteGallery:
            for (int x : {35, 56})
            {
                Panel(x, 36, x + 10, 43, kTileInlay, kTileRunner);
                Panel(x, 45, x + 10, 51, kTileInlay, kTileRunner);
            }
            Aisle(34, kTileInlay, kTileWalkway);
            break;
        case kRoomRenderCameraLab:
            Panel(43, 34, 58, 44, kTileInlay, kTileArena);
            Aisle(35, kTileInlay, kTileCarpet);
            break;
        case kRoomAudioReverbLab:
            Panel(42, 34, 59, 44, kTileInlay, kTileCarpet);
            Diamond(50, 38, 4, kTileInlay);
            Diamond(50, 38, 3, kTileArena);
            Aisle(44, kTileInlay, kTileArena);
            break;
        case kRoomLocalizationUILab:
            for (int x : {35, 58})
            {
                Panel(x, 36, x + 8, 42, kTileInlay, kTileArena);
                Panel(x, 44, x + 8, 50, kTileInlay, kTileArena);
            }
            Aisle(34, kTileInlay, kTileArena);
            break;
        case kRoomModderSandbox:
            Diamond(50, 32, 3, kTileInlay);
            Diamond(50, 32, 2, kTileArena);
            Aisle(35, kTileInlay, kTileRunner);
            for (const auto& slot : SubRoomCustomSlots())
            {
                Fill(slot.x - 1, slot.y - 1, slot.x + 2, slot.y + 2, kTileArena);
                At(slot.x - 1, slot.y - 1) = At(slot.x + 1, slot.y - 1) = kTileInlay;
                At(slot.x - 1, slot.y + 1) = At(slot.x + 1, slot.y + 1) = kTileInlay;
                At(slot.x, slot.y) = kTileSubRoomFloor;
            }
            break;
        case kRoomRetailPreview:
            Fill(46, 34, 55, 53, kTileInlay);
            Fill(47, 35, 54, 53, kTileArena);
            for (int x : {35, 57})
            {
                Panel(x, 36, x + 9, 42, kTileInlay, kTileArena);
                Panel(x, 44, x + 9, 50, kTileInlay, kTileArena);
            }
            break;
        case kRoomEnemyMenagerie:
            Fill(48, 34, 53, 53, kTileCorridor);
            Fill(49, 34, 52, 53, kTileArena);
            Diamond(50, 31, 2, kTileInlay);
            for (int x : {39, 46, 54, 61})
            {
                Fill(x - 2, 44, x + 3, 49, kTileCorridor);
            }
            break;
        case kRoomDojo:
            for (int x : {38, 50, 62})
            {
                Fill(x - 2, 28, x + 3, 52, kTileArena);
                Fill(x, 29, x + 1, 52, kTileInlay);
            }
            break;
        default:
            break;
        }
    }

    void BuildWing(int room)
    {
        Fill(kSubRoomX0, kSubRoomY0, kSubRoomX1, kSubRoomY1, kTileSubRoomFloor);
        if (room == kRoomDarkLab)
        {
            BuildDarkLab();
        }
        else
        {
            BuildWingFloor(room);
            if (FindRoomSpec(room))
            {
                At(45, 45) = At(55, 45) = kTileLantern;
                for (int x : {44, 56})
                {
                    At(x, 35) = kTileLantern;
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
        // The unrotated seal follows increasing map X and Y in texture space.
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                At(kSubRoomReturnX + dx, kSubRoomReturnY + dy) =
                    static_cast<std::uint16_t>(kTileSeal + (dy + 1) * 3 + dx + 1);
            }
        }
        At(kSubRoomReturnX, kSubRoomReturnY) = kTileReturnDoorway;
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
                Chamber(npc);
            }
            else if (IsLectern(npc))
            {
                At(npc.x, npc.y) = kTileLectern;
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
                if (room != kRoomDarkLab)
                {
                    // A recessed panel behind the station, clear of the pad
                    // and the gallery sockets reserved for mod exhibits.
                    Fill(st.x - 1, st.y - 3, st.x + 2, st.y - 2, kTileCoping);
                    At(st.x - 2, st.y - 3) = At(st.x + 2, st.y - 3) = kTileLantern;
                }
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
