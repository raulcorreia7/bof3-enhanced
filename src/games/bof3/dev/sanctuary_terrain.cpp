#include "games/bof3/dev/sanctuary_terrain.h"

#include "games/bof3/dev/dark_lab.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace bof3::detail
{
const SanctuaryPalette& SanctuaryGlow(unsigned phase) noexcept
{
    // One bank for the entire plaza. Equal RGB steps preserve the glass hue
    // exactly in RGB555, including at the darkest point of the pulse.
    static constexpr auto banks = []
    {
        std::array<SanctuaryPalette, kGlowSteps> result{};
        constexpr std::array pulse{0U, 1U, 2U, 3U, 4U, 5U, 5U, 5U, 5U, 4U, 3U, 2U, 1U, 0U, 0U, 0U};
        constexpr std::array flame{0U, 1U, 2U, 1U, 1U, 2U, 3U, 2U, 1U, 0U, 1U, 1U, 2U, 1U, 0U, 0U};
        for (unsigned i = 0; i < kGlowSteps; ++i)
        {
            auto& palette = result[i];
            palette = MakeEnamels();
            const auto dim = [](unsigned value) { return Enamel(value, value, value); };
            palette[Glow(Glass::Honey, 2)] -= dim(flame[i]);
            palette[Glow(Glass::Honey, 3)] -= dim(flame[i]);
            palette[Glow(Glass::Iris, 1)] -= dim(pulse[i]);
            palette[Glow(Glass::Iris, 2)] -= dim(pulse[i]);
            palette[Glow(Glass::Iris, 3)] -= dim(pulse[i]);
            for (unsigned shade = 0; shade < kPoolShades; ++shade)
            {
                const auto ripple = pulse[(i + shade) % kGlowSteps];
                const auto source = std::min(kPoolShades - 1, shade + ripple / 2);
                for (unsigned bank = kBaseColors; bank < kPaletteSize; bank += kPoolShades)
                {
                    palette[bank + shade] = palette[bank + source];
                }
            }
        }
        return result;
    }();
    return banks[phase % kGlowSteps];
}

std::uint8_t DeckHeight(int room, int x, int y) noexcept
{
    constexpr int kDeck = 8;
    if (room != kGrandHallID)
    {
        return room == kRoomDarkLab ? kDeck : 0;
    }
    // A vertex belongs to all adjacent tiles, including the shadow receiver.
    constexpr int kLanding = kReactorRadius + 2;
    constexpr int kRise = 2;
    const int radius = std::max({x - kHubX - 1, kHubX - x, y - kHubY - 1, kHubY - y});
    return static_cast<std::uint8_t>(kDeck + std::clamp(kLanding + kRise - radius, 0, kRise));
}

int SanctuaryTerrainArea(int room) noexcept
{
    return room == kRoomDarkLab ? kMyriaRoomArea : kCastleArea;
}

int SanctuaryActorArea(int room) noexcept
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

// Keep wings with a guide at the end of the aisle one step farther back.
// The lab and custom rooms retain their original door-side bookmark.
GridPoint SanctuaryArrival(int room)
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

bool IsLectern(const DevRoomNpcSpec& spec) noexcept
{
    return spec.enemy_slot < 0 && spec.scene_id == 0;
}

GridPoint ChamberRadius(const DevRoomNpcSpec& npc) noexcept
{
    // The full-size laboratory specimens need clearance beyond their idle pose.
    return npc.room_id == kRoomSpellVfxLab ? GridPoint{6, 6} : GridPoint{5, 4};
}

GridPoint ChamberDoor(const DevRoomNpcSpec& npc) noexcept
{
    const auto radius = ChamberRadius(npc).x;
    return {npc.x + (npc.x < kHubX ? radius : -radius), npc.y};
}

// Viewing markers face into the central aisle. The slug's tail extends
// farther to the left of its foot pivot than its head does to the right.
GridPoint ViewingTile(const DevRoomNpcSpec& npc) noexcept
{
    const int side = npc.x < kHubX ? 1 : -1;
    const int depth = npc.room_id == kRoomSpellVfxLab && side > 0 ? 1 : 2;
    return {npc.x + 2 * side, npc.y - depth * side};
}

Glass RoomGlass(int room) noexcept
{
    switch (room)
    {
    case kRoomSpellVfxLab:
    case kRoomAudioReverbLab:
    case kRoomModderSandbox:
        return Glass::Iris;
    case kGrandHallID:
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

TrimSheet MakeTrimSheet(Glass glass)
{
    TrimSheet pixels{};
    for (unsigned y = 0; y < kTrimHeight; ++y)
    {
        for (unsigned x = 0; x < kTrimWidth; ++x)
        {
            const unsigned cell = kTrimTop + y / kCellPixels * kCellPixels + x / kCellPixels;
            pixels[y * kTrimWidth + x] =
                static_cast<std::uint8_t>(LabInk(cell, x % kCellPixels, y % kCellPixels, glass));
        }
    }
    return pixels;
}

// The PS1 cell renderer derives four UVs from the low byte. Higher bits
// select the texture page, CLUT row, modulation and UV orientation.
std::uint32_t FieldTile(unsigned page, unsigned palette, unsigned uv, unsigned light,
                        unsigned orientation) noexcept
{
    return (page << 28U) | (palette << 24U) | ((light | orientation) << 16U) | uv;
}

// Reflection cells follow the glass banks in palette order.
constexpr std::array kPoolSources{kTileLantern, kTilePod, kTilePylon};
static_assert(kPoolSources.size() == kPoolColors);

// Wall faces follow the top descriptor in south, east order. When only
// one edge is exposed the engine uses the first face for either direction.
SanctuaryTileSet SanctuaryTiles(int room, std::uint32_t custom_color, LabLighting lighting)
{
    SanctuaryTileSet tiles{};
    constexpr unsigned kQuarterTurn = 4;
    const auto trim = [](unsigned cell, unsigned turn = 0)
    { return FieldTile(1, kGlassPalette, cell, 128, turn); };
    const auto fixture = [&](LabCell top, LabCell face, std::uint8_t height)
    { return SanctuaryTile{trim(top), trim(face), trim(face), height}; };
    constexpr std::uint8_t kRailHeight = 5;
    constexpr std::uint8_t kWorktopHeight = 9;
    constexpr std::uint8_t kLampHeight = 7;
    constexpr std::uint8_t kPylonHeight = 16;
    constexpr std::uint8_t kPodHeight = 21;
    tiles[kTileWall] = fixture(LabCell::Grate, LabCell::Ribs, kRailHeight);
    tiles[kTileCoping] = fixture(LabCell::Rim, LabCell::Ribs, kRailHeight);
    tiles[kTileLantern] = fixture(LabCell::LampCap, LabCell::Lamp, kLampHeight);
    tiles[kTilePylon] = fixture(LabCell::SpineCap, LabCell::Spine, kPylonHeight);
    tiles[kTilePod] = fixture(LabCell::VesselCap, LabCell::Vessel, kPodHeight);
    // Power down both the glass and its polished floor inlay, keeping collision intact.
    for (unsigned i = 0; i < kPoolSources.size(); ++i)
    {
        const auto start = kTileReflection + i * kPoolFaces;
        const auto source = kPoolSources[i];
        const auto bank = source == kTileLantern ? LabLighting::Amber : LabLighting::Chrysm;
        if (lighting != LabLighting::Mixed && lighting != bank)
        {
            tiles[source] = fixture(LabCell::Plate, LabCell::Ribs, tiles[source].height);
            std::fill_n(tiles.begin() + static_cast<std::ptrdiff_t>(start), kPoolFaces,
                        SanctuaryTile{trim(LabCell::Plate)});
            continue;
        }
        const auto cell = LabCell::Reflection + kReflectionCells * i;
        tiles[start] = {trim(cell)};
        tiles[start + 1] = {trim(cell, kQuarterTurn)};
        tiles[start + 2] = {trim(cell + 1)};
    }
    tiles[kTileColumn] = tiles[kTilePod];
    tiles[kTileGateway] = tiles[kTilePylon];
    tiles[kTileCrest] = fixture(LabCell::Crest, LabCell::Crest, kWorktopHeight);
    tiles[kTileConsole] = fixture(LabCell::Plate, LabCell::Display, kWorktopHeight);
    tiles[kTileTablet] = fixture(LabCell::Socket, LabCell::Display, kWorktopHeight);
    tiles[kTileLectern] = fixture(LabCell::Book, LabCell::Ribs, kWorktopHeight);
    tiles[kTileDais] = fixture(LabCell::Socket, LabCell::Ribs, kRailHeight);
    tiles[kTileVault] = {trim(LabCell::Shadow)};
    tiles[kTileStud] = {trim(LabCell::Stud)};
    tiles[kTileStation] = tiles[kTileDoorway] = {trim(LabCell::Socket)};
    tiles[kTileCyanX] = {trim(LabCell::CyanLine, kQuarterTurn)};
    tiles[kTileCyanY] = {trim(LabCell::CyanLine)};
    tiles[kTileVioletX] = {trim(LabCell::VioletLine, kQuarterTurn)};
    tiles[kTileVioletY] = {trim(LabCell::VioletLine)};
    for (unsigned i = 0; i < kSealCells; ++i)
    {
        tiles[kTileSeal + i] = {trim(kReturnSeal + i)};
    }
    tiles[kTileReturnDoorway] = tiles[kTileSeal + kSealCells / 2];
    for (unsigned i = 0; i < kReactorSide * kReactorSide; ++i)
    {
        tiles[kTileReactor + i] = {trim(LabCell::Reactor + i)};
    }

    for (unsigned i = 0; i < kSignCount; ++i)
    {
        const auto sign = trim(LabCell::Sign + i);
        tiles[kTileSign + i] = {trim(LabCell::Display), sign, sign,
                                i == 0 ? kWorktopHeight : kPylonHeight};
    }
    // Muted disc inlays distinguish the labs without competing with the
    // emissive instruments. Custom rooms retain their swatch selection.
    constexpr unsigned kDim = 56;
    const auto plate = trim(LabCell::Plate);
    const auto grate = trim(LabCell::Grate);
    constexpr unsigned kPolished = 152;
    constexpr unsigned kMatte = 100;
    const auto castle_inlay = FieldTile(2, 4, 0x4c, kDim);
    const auto myria_grate = FieldTile(2, 7, 0xad, 144);
    const auto myria_hatch = FieldTile(2, 7, 0xae, 144);
    const bool myria = room == kRoomDarkLab;
    const auto inset = myria ? myria_hatch : castle_inlay;
    const std::array floors{plate, plate, grate, inset, plate, inset, grate, plate, inset};
    static_assert(floors.size() == kBuiltInWingCount);
    for (std::size_t i = 0; i < floors.size(); ++i)
    {
        tiles[kTileWingBase + i] = {floors[i]};
    }
    tiles[kTileCorridor] = {grate};
    tiles[kTileSubRoomFloor] = {FindRoomSpec(room) ? plate
                                                   : floors[(custom_color >> 24U) % floors.size()]};
    tiles[kTilePad] = {trim(LabCell::TerminalPlate)};
    tiles[kTileCarpet] = {FieldTile(1, kGlassPalette, LabCell::Plate, kMatte)};
    tiles[kTileWalkway] = {myria ? myria_grate : grate};
    tiles[kTileArena] = {FieldTile(1, kGlassPalette, LabCell::Plate, kPolished)};
    tiles[kTileRunner] = {inset};
    tiles[kTileInlay] = {trim(LabCell::Seam)};
    return tiles;
}

// The terrain sheet is 8-bit indexed. A short palette would leave colors
// from the previously visited room in any missing row.
std::size_t SanctuaryPaletteRows(int room)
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

SanctuaryFloor::SanctuaryFloor(int room)
{
    if (room == kGrandHallID)
    {
        BuildHub();
    }
    else
    {
        BuildWing(room);
    }
    ReflectFixtures();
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

void SanctuaryFloor::ReflectFixtures()
{
    constexpr std::array offsets{GridPoint{1, 0}, GridPoint{0, 1}, GridPoint{1, 1}};
    for (int y = 1; y < kMapHeight - 1; ++y)
    {
        for (int x = 1; x < kMapWidth - 1; ++x)
        {
            const auto source = std::ranges::find(kPoolSources, At(x, y));
            if (source == kPoolSources.end())
            {
                continue;
            }
            const auto base = kTileReflection +
                              static_cast<std::size_t>(source - kPoolSources.begin()) * kPoolFaces;
            for (std::size_t i = 0; i < offsets.size(); ++i)
            {
                auto& tile = At(x + offsets[i].x, y + offsets[i].y);
                if (tile == kTileSubRoomFloor || tile == kTileWingBase || tile == kTileArena ||
                    tile == kTileCarpet)
                {
                    tile = static_cast<std::uint16_t>(base + i);
                }
            }
        }
    }
}

void SanctuaryFloor::Gate(int x, int y, bool horizontal)
{
    At(x, y) = kTileDoorway;
    const int dx = horizontal ? 1 : 0;
    const int dy = horizontal ? 0 : 1;
    At(x - dx, y - dy) = kTileGateway;
    At(x + dx, y + dy) = kTileTablet;
}

// Station paint may cover the floor finish, but never a fixture,
// doorway, or the emissive centre of a return pad.
static bool CanPaintStation(std::uint16_t tile)
{
    return (tile >= kTileCorridor && tile <= kTileWingMax) ||
           (tile >= kTileSubRoomFloor && tile <= kTileWalkway) || tile == kTileArena ||
           tile == kTileRunner || tile == kTileInlay || (tile >= kTileCyanX && tile < kTileSign) ||
           tile >= kTileReflection;
}

void SanctuaryFloor::Station(int x, int y, int radius, bool pager)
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
            if (CanPaintStation(tile))
            {
                tile = pager ? kTileRunner : (dx == 0 && dy == 0 ? kTileStation : kTilePad);
            }
        }
    }
}

void SanctuaryFloor::Fill(int left, int top, int right, int bottom, std::uint16_t tile)
{
    for (int y = top; y < bottom; ++y)
    {
        for (int x = left; x < right; ++x)
        {
            At(x, y) = tile;
        }
    }
}

// Dial cells are contiguous in map order, with the origin at the centre.
void SanctuaryFloor::Dial(int x, int y, int side, std::uint16_t first)
{
    for (int row = 0; row < side; ++row)
    {
        for (int col = 0; col < side; ++col)
        {
            At(x + col - side / 2, y + row - side / 2) = first++;
        }
    }
}

void SanctuaryFloor::Reactor(int x, int y)
{
    Dial(x, y, kReactorSide, kTileReactor);
}

void SanctuaryFloor::Catwalk(const RoomRect& r)
{
    if (r.y1 - r.y0 > r.x1 - r.x0)
    {
        Fill(r.x0, r.y0, r.x0 + 1, r.y1, kTileCyanY);
        Fill(r.x1 - 1, r.y0, r.x1, r.y1, kTileVioletY);
    }
    else
    {
        Fill(r.x0, r.y0, r.x1, r.y0 + 1, kTileVioletX);
        Fill(r.x0, r.y1 - 1, r.x1, r.y1, kTileCyanX);
    }
}

void SanctuaryFloor::Terminal(const StationSpec& station, std::size_t index)
{
    constexpr int kRackRadius = 4;
    constexpr int kFeedOffset = kSignOffset + 1;
    const int x = station.x;
    const int y = station.y;
    if (index != 0)
    {
        const int west = x - kRackRadius;
        const int east = x + kRackRadius;
        const int north = y - kFeedOffset;
        const int south = y + kFeedOffset;
        Fill(west, north, east + 1, north + 1, kTileCyanX);
        Fill(west, south, east + 1, south + 1, kTileVioletX);
        At(west, north) = At(east, north) = kTilePod;
        At(west, south) = At(east, south) = kTilePylon;
    }
    At(x - 1, y - kSignOffset) = kTileLantern;
    At(x, y - kSignOffset) =
        index < kSignCount ? static_cast<std::uint16_t>(kTileSign + index) : kTileConsole;
    At(x + 1, y - kSignOffset) = kTilePylon;
    Station(x, y, kStationPadHalfExtent);
}

void SanctuaryFloor::BuildHub()
{
    for (auto rooms : {Rooms(), OuterSouthCorridors()})
    {
        for (const auto& rect : rooms)
        {
            Fill(rect.x0, rect.y0, rect.x1, rect.y1, rect.tile);
            if (rect.tile == kTileCorridor)
            {
                Catwalk(rect);
            }
        }
    }
    const auto rooms = Rooms();
    constexpr int kWorldWing = 1;
    constexpr int kBestiaryWing = 2;
    constexpr int kInventoryWing = 3;
    constexpr int kTrainingWing = 4;
    const int north = rooms[kWorldWing].y1;
    const int east = rooms[kBestiaryWing].x0;
    const int west = rooms[kInventoryWing].x1;
    const int south = rooms[kTrainingWing].y0;
    Fill(kHubX - 1, north, kHubX + 2, south, kTileWalkway);
    Fill(west, kHubY - 1, east, kHubY + 2, kTileWalkway);
    Fill(kHubX, north, kHubX + 1, south, kTileCyanY);
    Fill(west, kHubY, east, kHubY + 1, kTileVioletX);
    const auto stations = BuiltInStations();
    for (std::size_t i = 0; i < stations.size(); ++i)
    {
        Terminal(stations[i], i);
    }
    Reactor(kHubX, kHubY);
    constexpr int kRail = kReactorRadius + 1;
    constexpr int kLightOffset = kRail / 2;
    for (int x : {kHubX - kRail, kHubX + kRail})
    {
        Fill(x, kHubY - kRail, x + 1, kHubY + kRail + 1, x < kHubX ? kTileCyanY : kTileVioletY);
        At(x, kHubY - kLightOffset) = At(x, kHubY + kLightOffset) = kTileLantern;
    }
    At(kHubX + kRail, kHubY - kRail) = At(kHubX - kRail, kHubY + kRail) = kTilePod;
    At(kHubX + kRail, kHubY + kRail) = kTileLantern;
    At(kHubX + kRail, kHubY + kLightOffset) = kTileCrest;
    At(kDummyArena.x, kDummyArena.y) = kTileStation;
    for (const auto& door : GrandHallDoorways())
    {
        Gate(door.pos.x, door.pos.y, door.pos.x == door.return_pos.x);
    }
}

void SanctuaryFloor::BuildDarkLab()
{
    const auto benches = FindRoomSpec(kRoomDarkLab)->Stations();
    const int west = benches.front().x;
    const int east = benches.back().x;
    const int bench_y = benches.front().y;
    constexpr int kBridgeRadius = kReactorRadius + 1;
    Border(kSubRoomX0 + 2, kSubRoomY0 + 2, kSubRoomX1 - 2, kSubRoomY1 - 2, kTileInlay);
    for (int x : {west, east})
    {
        Fill(x - 1, 29, x + 2, 51, kTileWalkway);
        for (int y : {31, 47})
        {
            Panel(x - 3, y - 2, x + 4, y + 3, kTileRunner, kTileWalkway);
            At(x, y) = kTilePod;
            At(x - 2, y) = At(x + 2, y) = kTileLantern;
        }
    }
    for (int y : {bench_y - 2, bench_y + 2})
    {
        Fill(west, y, east + 1, y + 1, y < bench_y ? kTileCyanX : kTileVioletX);
    }
    Fill(west, bench_y - 1, east + 1, bench_y + 2, kTileWalkway);
    for (int side : {-1, 1})
    {
        const int x = kHubX + side * kBridgeRadius;
        Fill(x, 29, x + 1, kSubRoomReturnY, side < 0 ? kTileCyanY : kTileVioletY);
        for (int y : {33, 36, 43})
        {
            At(x, y) = kTilePylon;
            At(x + side, y) = kTileConsole;
        }
        At(x, kSubRoomSpawnY - 2) = side < 0 ? kTilePod : kTilePylon;
        At(x, kSubRoomSpawnY + 3) = kTileConsole;
        At(x, kSubRoomSpawnY + 1) = kTileLantern;
        constexpr int kShaftWidth = 4;
        constexpr int kShaftRadius = 3;
        const int rail = x + side;
        const int shaft = side < 0 ? rail - kShaftWidth : rail + 1;
        Fill(shaft, kSubRoomSpawnY - kShaftRadius, shaft + kShaftWidth,
             kSubRoomSpawnY + kShaftRadius, 0);
        Fill(rail, kSubRoomSpawnY - 2, rail + 1, kSubRoomSpawnY + 2, kTileCoping);
    }
    Reactor(kHubX, bench_y);
    Reactor(kSubRoomSpawnX, kSubRoomSpawnY);
}

void SanctuaryFloor::Border(int x0, int y0, int x1, int y1, std::uint16_t tile)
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

void SanctuaryFloor::Panel(int x0, int y0, int x1, int y1, std::uint16_t edge, std::uint16_t field)
{
    Fill(x0, y0, x1, y1, edge);
    Fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, field);
}

void SanctuaryFloor::Diamond(int cx, int cy, int radius, std::uint16_t tile)
{
    for (int y = cy - radius; y <= cy + radius; ++y)
    {
        const int dy = y < cy ? cy - y : y - cy;
        const int dx = radius - dy;
        Fill(cx - dx, y, cx + dx + 1, y + 1, tile);
    }
}

void SanctuaryFloor::Aisle(int start, std::uint16_t surface)
{
    constexpr int kRailOffset = kSealSide / 2 + 1;
    constexpr int kWest = kSubRoomReturnX - kRailOffset;
    constexpr int kEast = kSubRoomReturnX + kRailOffset;
    Fill(kWest, start, kWest + 1, kSubRoomReturnY, kTileCyanY);
    Fill(kWest + 1, start, kEast, kSubRoomReturnY, surface);
    Fill(kEast, start, kEast + 1, kSubRoomReturnY, kTileVioletY);
}

// One plinth per chamber. Only its aisle-facing door is open.
void SanctuaryFloor::Chamber(const DevRoomNpcSpec& npc)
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

void SanctuaryFloor::BuildWingFloor(int room)
{
    const bool stone_edge = room == kRoomPartyArmoryLab || room == kRoomRetailPreview ||
                            room == kRoomEnemyMenagerie || room == kRoomDojo;
    Border(32, 26, 68, 54, stone_edge ? kTileCorridor : kTileInlay);
    switch (room)
    {
    case kRoomCombatLab:
        Panel(38, 35, 63, 48, kTileInlay, kTileArena);
        Aisle(35, kTileRunner);
        break;
    case kRoomSpellVfxLab:
        Diamond(50, 41, 12, kTileInlay);
        Diamond(50, 41, 11, kTileArena);
        Diamond(50, 41, 6, kTileInlay);
        Diamond(50, 41, 5, kTileCarpet);
        Aisle(47, kTileCarpet);
        break;
    case kRoomPartyArmoryLab:
        for (int x : {42, 50, 58})
        {
            Fill(x - 2, 35, x + 3, 42, kTileArena);
        }
        Aisle(34, kTileCarpet);
        Diamond(50, 29, 2, kTileArena);
        break;
    case kRoomSpriteGallery:
        for (int x : {35, 56})
        {
            Panel(x, 36, x + 10, 43, kTileInlay, kTileRunner);
            Panel(x, 45, x + 10, 51, kTileInlay, kTileRunner);
        }
        Aisle(34, kTileWalkway);
        break;
    case kRoomRenderCameraLab:
        Panel(43, 34, 58, 44, kTileInlay, kTileArena);
        Aisle(35, kTileCarpet);
        break;
    case kRoomAudioReverbLab:
        Panel(42, 34, 59, 44, kTileInlay, kTileCarpet);
        Diamond(50, 38, 4, kTileInlay);
        Diamond(50, 38, 3, kTileArena);
        Aisle(44, kTileArena);
        break;
    case kRoomLocalizationUILab:
        for (int x : {35, 58})
        {
            Panel(x, 36, x + 8, 42, kTileInlay, kTileArena);
            Panel(x, 44, x + 8, 50, kTileInlay, kTileArena);
        }
        Aisle(34, kTileArena);
        break;
    case kRoomModderSandbox:
        Diamond(50, 32, 3, kTileInlay);
        Diamond(50, 32, 2, kTileArena);
        Aisle(35, kTileRunner);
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
        Aisle(34, kTileArena);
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

void SanctuaryFloor::BuildWing(int room)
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
    Dial(kSubRoomReturnX, kSubRoomReturnY, kSealSide, kTileSeal);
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
        constexpr int kBenchOffset = 3;
        for (const auto& st : spec->Stations())
        {
            const int y = st.y - kBenchOffset;
            Fill(st.x - 1, y, st.x + 2, y + 1, kTileConsole);
            At(st.x - 2, y) = kTileLantern;
            At(st.x + 2, y) = kTilePylon;
            Station(st.x, st.y, kStationPadHalfExtent);
        }
    }
}
} // namespace bof3::detail
