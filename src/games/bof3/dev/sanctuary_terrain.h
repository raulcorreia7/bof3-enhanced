#pragma once

#include "games/bof3/dev/dev_room_layout.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace bof3::detail
{
inline constexpr int kCastleArea = 39;
inline constexpr int kMyriaRoomArea = 174;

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

inline constexpr unsigned kTrimWidth = 256;
inline constexpr unsigned kTrimHeight = 32;
inline constexpr std::uint16_t kFaceStride = 3;
inline constexpr std::size_t kSanctuaryTileWords = (kTileStud + 1U) * kFaceStride;
inline constexpr int kSanctuaryCells = kMapWidth * kMapHeight;

using TrimSheet = std::array<std::uint8_t, kTrimWidth * kTrimHeight>;

enum class Glass : unsigned
{
    Honey,
    Iris,
    Ice,
    Mint
};

struct SanctuaryTile
{
    std::uint32_t surface;
    std::uint32_t south = 0;
    std::uint32_t east = 0;
    std::uint8_t height = 0;
};

using SanctuaryTileSet = std::array<SanctuaryTile, kTileStud + 1>;

// A shared basalt and brass ramp keeps the floor engraving, capitals and glass
// readable in the indexed field pass, including with modern lighting disabled.
extern const std::array<std::uint16_t, 32> kEnamels;

[[nodiscard]] int SanctuaryTerrainArea(int room) noexcept;
[[nodiscard]] int SanctuaryActorArea(int room) noexcept;
[[nodiscard]] GridPoint SanctuaryArrival(int room);
[[nodiscard]] bool IsLectern(const DevRoomNpcSpec& spec) noexcept;
[[nodiscard]] GridPoint ChamberRadius(const DevRoomNpcSpec& npc) noexcept;
[[nodiscard]] GridPoint ChamberDoor(const DevRoomNpcSpec& npc) noexcept;
[[nodiscard]] GridPoint ViewingTile(const DevRoomNpcSpec& npc) noexcept;
[[nodiscard]] Glass RoomGlass(int room) noexcept;
[[nodiscard]] TrimSheet MakeTrimSheet(Glass glass);
[[nodiscard]] std::uint32_t FieldTile(unsigned page, unsigned palette, unsigned uv,
                                      unsigned light = 128U, unsigned orientation = 0U) noexcept;
[[nodiscard]] SanctuaryTileSet SanctuaryTiles(int room, std::uint32_t custom_color = 0);
[[nodiscard]] std::size_t SanctuaryPaletteRows(int room);

// The tile plan is also the collision map. Empty space and raised
// architecture are impassable, including the centers of exhibit plinths.
class SanctuaryFloor
{
public:
    explicit SanctuaryFloor(int room);

    [[nodiscard]] std::uint16_t operator[](std::size_t index) const noexcept
    {
        return grid_[index];
    }

    void Gate(int x, int y, bool horizontal = true);
    void Station(int x, int y, int radius, bool pager = false);

private:
    std::array<std::uint16_t, kSanctuaryCells> grid_{};

    std::uint16_t& At(int x, int y) noexcept
    {
        return grid_[static_cast<std::size_t>((y * kMapWidth) + x)];
    }

    void Fill(int left, int top, int right, int bottom, std::uint16_t tile);
    void BuildHub();
    void BuildDarkLab();
    void Border(int x0, int y0, int x1, int y1, std::uint16_t tile);
    void Panel(int x0, int y0, int x1, int y1, std::uint16_t edge, std::uint16_t field);
    void Diamond(int cx, int cy, int radius, std::uint16_t tile);
    void Aisle(int start, std::uint16_t edge, std::uint16_t surface);
    void Chamber(const DevRoomNpcSpec& npc);
    void BuildWingFloor(int room);
    void BuildWing(int room);
};
} // namespace bof3::detail
