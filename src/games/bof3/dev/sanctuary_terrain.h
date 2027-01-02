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

// Area 190 owns six rows on page 1. The Sanctuary light mask samples
// the first twelve cells at V=192 and the nine seal cells at V=208.
inline constexpr unsigned kGlassPalette = 8;
inline constexpr unsigned kCellPixels = 16;
inline constexpr unsigned kTrimWidth = 256;
inline constexpr unsigned kTrimTop = 128;
inline constexpr unsigned kLampCell = 192;
inline constexpr unsigned kReturnSeal = kLampCell + kCellPixels;
inline constexpr unsigned kTrimHeight = kReturnSeal + kCellPixels - kTrimTop;
inline constexpr int kReactorRadius = 3;
inline constexpr int kReactorSide = kReactorRadius * 2 + 1;
inline constexpr int kSealSide = 3;
inline constexpr int kSealCells = kSealSide * kSealSide;

inline constexpr std::uint16_t kTileSeal = kTileGateway + 1;
inline constexpr std::uint16_t kTileLantern = kTileSeal + kSealCells;
inline constexpr std::uint16_t kTileTablet = kTileLantern + 1;
inline constexpr std::uint16_t kTileLectern = kTileTablet + 1;
inline constexpr std::uint16_t kTileVault = kTileLectern + 1;
inline constexpr std::uint16_t kTileStud = kTileVault + 1;
inline constexpr std::uint16_t kTilePod = kTileStud + 1;
inline constexpr std::uint16_t kTilePylon = kTilePod + 1;
inline constexpr std::uint16_t kTileConsole = kTilePylon + 1;
inline constexpr std::uint16_t kTileCyanX = kTileConsole + 1;
inline constexpr std::uint16_t kTileCyanY = kTileCyanX + 1;
inline constexpr std::uint16_t kTileVioletX = kTileCyanY + 1;
inline constexpr std::uint16_t kTileVioletY = kTileVioletX + 1;
inline constexpr std::uint16_t kTileReactor = kTileVioletY + 1;
inline constexpr std::uint16_t kTileSign = kTileReactor + kReactorSide * kReactorSide;
inline constexpr int kSignOffset = kStationPadHalfExtent + 1;
inline constexpr unsigned kSignCount = 6;
inline constexpr std::uint16_t kTileReflection = kTileSign + kSignCount;
inline constexpr unsigned kPoolColors = 3;
inline constexpr unsigned kPoolFaces = 3;
inline constexpr unsigned kPoolShades = 16;
inline constexpr unsigned kBaseColors = 32;
inline constexpr unsigned kPaletteSize = kBaseColors + kPoolColors * kPoolShades;
inline constexpr std::uint16_t kTileCrest = kTileReflection + kPoolColors * kPoolFaces;
inline constexpr std::uint16_t kTileCount = kTileCrest + 1;
inline constexpr unsigned kGlowSteps = 16;
using SanctuaryPalette = std::array<std::uint16_t, kPaletteSize>;
[[nodiscard]] const SanctuaryPalette& SanctuaryGlow(unsigned phase) noexcept;
[[nodiscard]] std::uint8_t DeckHeight(int room, int x, int y) noexcept;

inline constexpr std::uint16_t kFaceStride = 3;
inline constexpr std::size_t kSanctuaryTileWords = kTileCount * kFaceStride;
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

using SanctuaryTileSet = std::array<SanctuaryTile, kTileCount>;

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
[[nodiscard]] SanctuaryTileSet SanctuaryTiles(int room, std::uint32_t custom_color = 0,
                                              LabLighting lighting = LabLighting::Mixed);
[[nodiscard]] std::size_t SanctuaryPaletteRows(int room);

// The tile plan is also the collision map. Empty space and raised
// architecture are impassable, including the centers of exhibit plinths.
class SanctuaryFloor
{
public:
    explicit SanctuaryFloor(int room);

    [[nodiscard]] std::uint16_t operator[](std::size_t index) const noexcept
    {
        return m_grid[index];
    }

    void Gate(int x, int y, bool horizontal = true);
    void Station(int x, int y, int radius, bool pager = false);

private:
    std::array<std::uint16_t, kSanctuaryCells> m_grid{};

    std::uint16_t& At(int x, int y) noexcept
    {
        return m_grid[static_cast<std::size_t>((y * kMapWidth) + x)];
    }

    void Fill(int left, int top, int right, int bottom, std::uint16_t tile);
    void Dial(int x, int y, int side, std::uint16_t first);
    void Reactor(int x, int y);
    void Catwalk(const RoomRect& corridor);
    void Terminal(const StationSpec& station, std::size_t index);
    void ReflectFixtures();
    void BuildHub();
    void BuildDarkLab();
    void Border(int x0, int y0, int x1, int y1, std::uint16_t tile);
    void Panel(int x0, int y0, int x1, int y1, std::uint16_t edge, std::uint16_t field);
    void Diamond(int cx, int cy, int radius, std::uint16_t tile);
    void Aisle(int start, std::uint16_t surface);
    void Chamber(const DevRoomNpcSpec& npc);
    void BuildWingFloor(int room);
    void BuildWing(int room);
};
} // namespace bof3::detail
