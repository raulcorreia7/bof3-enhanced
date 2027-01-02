#include "compat/psx/bus/arena.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/psyq/libgte.h"
#include "engine/core/math/endian.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/field/field_environment.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <vector>

extern "C"
{
#include <engine/game/00/game_00.h>

// The narrow declarations depend on the overlay's shared types.
#include <area/area.h>
#include <area/map.h>
#include <engine/area/map/map.h>
#include <hooks/viewport/cells.h>
#include <slus/data.h>
#include <slus/exports.h>
}

// Copy retail native records, never another hook's pointers or disc addresses.
#undef g_AreaLoads

namespace bof3
{
namespace
{
static_assert(AREA_COUNT == kFieldAreas);
static_assert(sizeof(GameLocale) == kFieldExitBytes);

// Exterior terrain and its houses, cabins or caves often share an area ID.
// Bounds are half-open in map cells, along the gaps between room islands.
// The camera target follows the active room even during scripted party moves.
struct LightZone
{
    SceneEnvironment region = SceneDefault;
    SceneEnvironment elsewhere = SceneDefault;
    std::int16_t left = INT16_MIN;
    std::int16_t top = INT16_MIN;
    std::int16_t right = INT16_MAX;
    std::int16_t bottom = INT16_MAX;

    [[nodiscard]] constexpr SceneEnvironment At(int x, int y) const noexcept
    {
        return x >= left && y >= top && x < right && y < bottom ? region : elsewhere;
    }
};

// Enclosed stages retain authored light and local sources. In particular,
// the Hall of Fire, the Black Ship's barracks and Eden have no open sky.
constexpr auto kLightZones = []
{
    std::array<LightZone, kFieldAreas> zones{};
    auto set = [&zones](std::initializer_list<std::size_t> areas, LightZone zone)
    {
        for (const auto area : areas)
        {
            zones[area] = zone;
        }
    };
    set({AREA_ID_DAUNA_MINE_WORKER, AREA_ID_DAUNA_MINE_INTRO, AREA_ID_NUE_CAVE,
         AREA_ID_DAUNA_MINE_WHELP, AREA_ID_DAUNA_MINE_GARR, AREA_ID_DAUNA_MINE_BAIS,
         AREA_ID_WYNDIA_CASTLE_BASEMENT, AREA_ID_WYNDIAN_CATACOMBS, AREA_ID_MOUNT_ZUBLO_EARLY,
         AREA_ID_MOUNT_ZUBLO_GISSHAN, AREA_ID_TIDAL_CAVES_INNER, AREA_ID_TIDAL_CAVES_INNER_TIDAL,
         AREA_ID_DAUNA_MINE_ZOMBIE_DRAGON, AREA_ID_DAUNA_MINE_NO_TEXT,
         AREA_ID_DRAGNIER_ELDER_FIGHT},
        {.region = SceneMine});
    set({AREA_ID_CEDAR_WOODS_RYU_FOUND, AREA_ID_CEDAR_WOODS_BEFORE_NUE, AREA_ID_YGGDRASIL_MASTER,
         AREA_ID_SCRAMASAX_WOODS, AREA_ID_YGGDRASIL_WYNDIA, AREA_ID_YGGDRASIL_KOMBINAT},
        {.region = SceneWoods});
    set({AREA_ID_YRAAL_ROAD, AREA_ID_YRAAL_ROAD_BEFORE_NUE, AREA_ID_OGRE_ROAD},
        {.region = SceneRoad});
    set({AREA_ID_YRAAL_WORLD_MAP, AREA_ID_YRAAL_WORLD_MAP_BEFORE_NUE, AREA_ID_WYNDIA_WORLD_MAP,
         AREA_ID_MOMO_TOWER_WORLD_MAP, AREA_ID_RHAPALA_WORLD_MAP, AREA_ID_URKAN_TAPA_WORLD_MAP,
         AREA_ID_TIDAL_CAVES_ENTRANCE, AREA_ID_DAUNA_WORLD_MAP, AREA_ID_STEEL_BEACH_MAP,
         AREA_ID_KOMBINAT_WORLD_MAP, AREA_ID_DRAGNIER_WORLD_MAP},
        {.region = SceneMap});
    set({AREA_ID_FISHING_YRAAL, AREA_ID_FISHING_RHAPALA, AREA_ID_FISHING_DAUNA,
         AREA_ID_BLACK_SHIP_AMMONITE, AREA_ID_ZIG_BOAT_ARRIVAL, AREA_ID_RHAPALA_DOCK,
         AREA_ID_TIDAL_CAVES_OUTSIDE, AREA_ID_KOMBINAT_ARRIVAL},
        {.region = SceneWater});
    set({AREA_ID_DESERT_BATTLEFIELD, AREA_ID_DESERT_OF_DEATH_MAP, AREA_ID_DESERT_MANMO},
        {.region = SceneDesert});
    zones[AREA_ID_DESERT_ENTRANCE_CAMP] = {.region = SceneCamp};
    set({AREA_ID_YRAAL_BATTLEFIELD,
         AREA_ID_NO_TEXT_25,
         AREA_ID_YRAAL_BATTLEFIELD_BEFORE_NUE,
         AREA_ID_MOUNT_MYRNEG,
         AREA_ID_ROCKET_LANDING,
         AREA_ID_CHECKPOINT_BRIDGE,
         AREA_ID_MYGAS,
         AREA_ID_WYNDIA_CENTRAL_BATTLEFIELD,
         AREA_ID_WYNDIA_EASTERN_BATTLEFIELD,
         AREA_ID_MOUNT_BOUMORE_SECOND,
         AREA_ID_RHAPALA_BATTLEFIELD,
         AREA_ID_URKAN_BATTLEFIELD,
         AREA_ID_LIGHTHOUSE_OUTSIDE,
         AREA_ID_RHAPALA_HUT,
         AREA_ID_BEFORE_MOUNT_GLAUS,
         AREA_ID_BEFORE_MOUNT_GLAUS_BEFORE_NUE,
         AREA_ID_MOUNT_ZUBLO_ENTRANCE,
         AREA_ID_DAUNA_HILLS_BATTLEFIELD,
         AREA_ID_GIOTTO,
         AREA_ID_LOST_SHORE_BATTLEFIELD,
         AREA_ID_FACTORY_OUTSIDE,
         AREA_ID_MOUNT_ZUBLO_ENTRANCE_ADULT},
        {.region = SceneOutdoor});
    set({AREA_ID_MCNEIL, AREA_ID_MCNEIL_BEFORE_NUE},
        {.region = SceneOutdoor, .right = 40, .bottom = 39});
    zones[AREA_ID_DAUNA_MINE_ADULT] = {.region = SceneOutdoor, .elsewhere = SceneMine, .right = 58};
    set({AREA_ID_CEDAR_WOODS_BUNYAN, AREA_ID_CEDAR_WOODS_BUNYAN_BEFORE_NUE},
        {.region = SceneWoods, .right = 58});
    set({AREA_ID_CEDAR_WOODS_HOUSE, AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE,
         AREA_ID_CEDAR_WOODS_HOUSE_BALIO_SUNDER, AREA_ID_CEDAR_WOODS_HOUSE_AFTER_BALIO_SUNDER},
        {.region = SceneWoods, .right = 60});
    set({AREA_ID_FARM, AREA_ID_FARM_BEFORE_NUE}, {.region = SceneOutdoor, .bottom = 65});
    set({AREA_ID_MCNEIL_MANOR_AREA, AREA_ID_MCNEIL_MANOR_AREA_BEFORE_NUE},
        {.region = SceneDefault, .elsewhere = SceneOutdoor, .right = 10, .bottom = 11});
    zones[AREA_ID_MOUNT_GLAUS] = {
        .region = SceneDefault, .elsewhere = SceneOutdoor, .left = 68, .bottom = 13};
    zones[AREA_ID_MCNEIL_MANOR_COURTYARD] = {.region = SceneOutdoor, .left = 21};
    zones[AREA_ID_MCNEIL_MANOR_ROOF] = {.region = SceneOutdoor, .bottom = 63};
    set({AREA_ID_NO_SCRIPT_36, AREA_ID_GARR_DEIS_SCENE}, {.region = SceneOutdoor, .right = 42});
    zones[AREA_ID_WYNDIA_LOWER] = {.region = SceneOutdoor, .right = 61};
    zones[AREA_ID_WYNDIA_UPPER] = {.region = SceneOutdoor, .right = 51};
    zones[AREA_ID_WYNDIA_CASTLE] = {
        .region = SceneOutdoor, .left = 21, .top = 8, .right = 44, .bottom = 32};
    zones[AREA_ID_MOMO_TOWER_OUTSIDE] = {.region = SceneOutdoor, .right = 47};
    zones[AREA_ID_MIKBA_CHECKPOINT] = {.region = SceneOutdoor, .right = 50};
    zones[AREA_ID_RHAPALA_CHECKPOINT] = {.region = SceneOutdoor, .right = 37};
    // The west garden and northeast balcony share the sky. Only the southeast store is enclosed.
    zones[AREA_ID_WYNDIA_HONEY_BALCONY] = {
        .region = SceneDefault, .elsewhere = SceneOutdoor, .left = 80, .top = 36};
    zones[AREA_ID_MOMO_TOWER_TOP] = {.region = SceneOutdoor, .left = 122};
    zones[AREA_ID_PLANT] = {.region = SceneOutdoor, .bottom = 70};
    zones[AREA_ID_GENMEL] = {.region = SceneOutdoor, .bottom = 77};
    zones[AREA_ID_DUMP] = {.region = SceneOutdoor, .elsewhere = SceneMine, .right = 70};
    set({AREA_ID_CAMP_BEFORE_ANGEL_TOWER, AREA_ID_CAMP_ANGEL_TOWER, AREA_ID_CAMP_MORE,
         AREA_ID_CAMP_EVEN_MORE, AREA_ID_DESERT_CAMP_SECOND, AREA_ID_KOMBINAT_CAMP},
        {.region = SceneCamp, .right = 30});
    zones[AREA_ID_BEYD_TRAINING] = {.region = SceneWater, .right = 52};
    zones[AREA_ID_RHAPALA_ENTRANCE] = {.region = SceneWater, .right = 52};
    zones[AREA_ID_JUNK_TOWN] = {.region = SceneOutdoor, .right = 44};
    zones[AREA_ID_DURANDAL] = {.region = SceneOutdoor, .right = 56};
    zones[AREA_ID_BANDIT_HIDEOUT] = {.region = SceneOutdoor, .right = 49};
    zones[AREA_ID_MAEKYSS_GORGE] = {.region = SceneOutdoor, .bottom = 76};
    zones[AREA_ID_CAFE] = {.region = SceneOutdoor, .bottom = 63};
    zones[AREA_ID_EYGNOCK_ROAD] = {.region = SceneRoad, .right = 60};
    zones[AREA_ID_MOUNT_LEVETT] = {.region = SceneOutdoor, .elsewhere = SceneMine, .right = 69};
    zones[AREA_ID_URKAN_TAPA] = {.region = SceneOutdoor, .right = 64};
    zones[AREA_ID_STEEL_BEACH] = {.region = SceneOutdoor, .bottom = 75};
    zones[AREA_ID_ANGEL_TOWER_OUTSIDE] = {.region = SceneOutdoor, .bottom = 81};
    zones[AREA_ID_LIGHTHOUSE_INSIDE] = {.region = SceneOutdoor, .left = 88, .bottom = 34};
    // Both halves of the climb are outside. The west storeroom and quarters are sheltered.
    zones[AREA_ID_MOUNT_BOUMORE_FIRST] = {
        .region = SceneMine, .elsewhere = SceneOutdoor, .right = 23, .bottom = 60};
    zones[AREA_ID_RELAY_POINT_A_PLATFORM] = {.region = SceneOutdoor, .bottom = 32};
    zones[AREA_ID_WYNDIA_BASEMENT_TELEPORTER] = {
        .region = SceneOutdoor, .elsewhere = SceneMine, .right = 56};
    zones[AREA_ID_LEGENDARY_MARINER_HUT] = {.region = SceneWater, .right = 50};
    zones[AREA_ID_MASTER_FISHERMAN_HUT] = {.region = SceneWater, .right = 53};
    zones[AREA_ID_EMITAI_HOUSE] = {.region = SceneOutdoor, .right = 51};
    zones[AREA_ID_CLIFF_GAIST] = {.region = SceneOutdoor, .elsewhere = SceneMine, .bottom = 33};
    zones[AREA_ID_STEEL_GRAVE] = {.region = SceneOutdoor, .right = 68};
    zones[AREA_ID_MACHINE_GUILD_DOCK] = {.region = SceneWater, .right = 68};
    zones[AREA_ID_PARCH] = {.region = SceneWater, .bottom = 65};
    set({AREA_ID_ZIG_BOAT, AREA_ID_BOAT_FROM_JUNK_TOWN, AREA_ID_BOAT_AFTER_BLACK_SHIP,
         AREA_ID_ADULT_CAMP},
        {.region = SceneWater, .bottom = 64});
    zones[AREA_ID_FACTORY_OUTSIDE_SECOND] = {.region = SceneOutdoor, .right = 88, .bottom = 52};
    zones[AREA_ID_DRAGNIER_SURFACE] = {.region = SceneOutdoor, .bottom = 63};
    zones[AREA_ID_COLONY_OUTSIDE] = {.region = SceneOutdoor, .bottom = 52};
    zones[AREA_ID_CONTAINER_YARD] = {.region = SceneOutdoor, .right = 46};
    zones[AREA_ID_OASIS] = {.region = SceneOutdoor, .right = 42};
    zones[AREA_ID_KOMBINAT] = {.region = SceneWater, .top = 13, .right = 63, .bottom = 68};
    for (std::size_t area = AREA_ID_FAIRY_VILLAGE_DOLPHIN; area <= AREA_ID_FAIRY_VILLAGE_185;
         ++area)
    {
        zones[area] = {.region = SceneOutdoor, .bottom = 53};
    }
    zones[AREA_ID_DESERT_CAMP_FIRST] = {.region = SceneCamp, .right = 51};

    return zones;
}();

constexpr SceneEnvironment LightRegionAt(std::size_t area, int x, int y) noexcept
{
    // The factory path bends around a pair of roofed machine rooms. Its east
    // spur is open to the sky even though it lies beyond the main canyon.
    if (area == AREA_ID_FACTORY_OUTSIDE_SECOND && y < 17)
    {
        return x < 24 ? SceneOutdoor : SceneDefault;
    }
    return area < kLightZones.size() ? kLightZones[area].At(x, y) : SceneDefault;
}

static_assert(LightRegionAt(AREA_ID_FACTORY_OUTSIDE_SECOND, 20, 10) == SceneOutdoor &&
              LightRegionAt(AREA_ID_FACTORY_OUTSIDE_SECOND, 36, 11) == SceneDefault &&
              LightRegionAt(AREA_ID_FACTORY_OUTSIDE_SECOND, 55, 9) == SceneDefault &&
              LightRegionAt(AREA_ID_FACTORY_OUTSIDE_SECOND, 77, 43) == SceneOutdoor &&
              LightRegionAt(AREA_ID_FACTORY_OUTSIDE_SECOND, 64, 73) == SceneDefault);
static_assert(kLightZones[AREA_ID_MCNEIL].At(27, 21) == SceneOutdoor &&
              kLightZones[AREA_ID_MCNEIL].At(31, 76) == SceneDefault);
static_assert(kLightZones[AREA_ID_KOMBINAT].At(36, 46) == SceneWater &&
              kLightZones[AREA_ID_KOMBINAT].At(70, 46) == SceneDefault);
static_assert(kLightZones[AREA_ID_ZIG_BOAT].At(36, 44) == SceneWater &&
              kLightZones[AREA_ID_ZIG_BOAT].At(33, 93) == SceneDefault);
static_assert(kLightZones[AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE].At(77, 7) == SceneDefault);
static_assert(kLightZones[AREA_ID_WYNDIA_CASTLE].At(31, 20) == SceneOutdoor &&
              kLightZones[AREA_ID_WYNDIA_CASTLE].At(27, 34) == SceneDefault &&
              kLightZones[AREA_ID_WYNDIA_CASTLE].At(18, 8) == SceneDefault);
static_assert(kLightZones[AREA_ID_WYNDIA_HONEY_BALCONY].At(38, 54) == SceneOutdoor &&
              kLightZones[AREA_ID_WYNDIA_HONEY_BALCONY].At(113, 9) == SceneOutdoor &&
              kLightZones[AREA_ID_WYNDIA_HONEY_BALCONY].At(127, 56) == SceneDefault);
static_assert(kLightZones[AREA_ID_LIGHTHOUSE_INSIDE].At(117, 16) == SceneOutdoor &&
              kLightZones[AREA_ID_LIGHTHOUSE_INSIDE].At(99, 54) == SceneDefault);
static_assert(kLightZones[AREA_ID_MOUNT_BOUMORE_FIRST].At(35, 81) == SceneOutdoor &&
              kLightZones[AREA_ID_MOUNT_BOUMORE_FIRST].At(45, 7) == SceneOutdoor &&
              kLightZones[AREA_ID_MOUNT_BOUMORE_FIRST].At(8, 39) == SceneMine);
static_assert(kLightZones[AREA_ID_RELAY_POINT_A_PLATFORM].At(13, 14) == SceneOutdoor &&
              kLightZones[AREA_ID_RELAY_POINT_A_PLATFORM].At(13, 58) == SceneDefault);

struct NativeField
{
    AreaLoad record;
    std::vector<std::uint8_t> setup;
    std::vector<GameLocale> exits;

    bool Bind(const psx::NativeAsset& asset)
    {
        if (asset.key < kFieldAreas)
        {
            if (asset.bytes.back() != AREA_SETUP_CONTROL_STREAM_END || !setup.empty())
            {
                return false;
            }
            setup.assign(asset.bytes.begin(), asset.bytes.end());
            record.setup_stream = setup.data();
            return true;
        }

        const auto count = record.last_exit + 1U;
        if (!record.exits || !exits.empty() || asset.bytes.size() != count * sizeof(GameLocale))
        {
            return false;
        }
        exits.resize(count);
        std::memcpy(exits.data(), asset.bytes.data(), asset.bytes.size());
        record.exits = reinterpret_cast<std::uint8_t*>(exits.data());
        return true;
    }
};

// These layouts pack separate rooms into the same map. Disconnected islands,
// pillars and scenery in open maps are intentional.
bool HasAdjacentRooms(int area) noexcept
{
    switch (area)
    {
    case AREA_ID_WYNDIA_UPPER:
    case AREA_ID_RHAPALA_CHECKPOINT:
    case AREA_ID_MOMO_TOWER_TOP:
    case AREA_ID_JUNK_TOWN:
    case AREA_ID_MOUNT_ZUBLO_EARLY:
    case AREA_ID_RELAY_POINT_A_PLATFORM:
    case AREA_ID_CLIFF_GAIST:
    case AREA_ID_CAER_XHAN_HONEY_ROOM:
    case AREA_ID_OASIS:
    case AREA_ID_MYRIA_STATION_MAIN_HALL:
    case AREA_ID_MYRIA_STATION_AFTER_SAMPLES:
        return true;
    default:
        return area >= AREA_ID_BOSS_LOOKALIKE_SAMPLE_1 && area <= AREA_ID_BOSS_LOOKALIKE_SAMPLE_9;
    }
}

constexpr auto kMapBytes = psx::kArenaTable[static_cast<std::size_t>(psx::ArenaID::MapBundle)].size;
constexpr auto kTileBytes = sizeof(AreaCellCorners) + sizeof(std::uint8_t) + sizeof(std::uint16_t);
using RoomTiles = std::bitset<(kMapBytes - AREA_MAP_BUNDLE_SIZE) / kTileBytes>;

// Diagonal connections are common on stairs. Ambiguous or oversized rooms keep
// their full width, including custom maps that replace a retail stage.
bool ConnectedRoom(RoomTiles& room, std::span<const std::uint16_t> grid, int width, int height,
                   int x, int y) noexcept
{
    constexpr std::size_t kMaxRoomTiles = 4096;
    std::array<std::uint16_t, kMaxRoomTiles> queue;
    const auto start = static_cast<std::size_t>(y * width + x);
    if (grid[start] == 0)
    {
        return false;
    }
    queue[0] = static_cast<std::uint16_t>(start);
    room[start] = true;
    std::size_t count = 1;
    for (std::size_t index = 0; index < count; ++index)
    {
        const int col = queue[index] % width;
        const int row = queue[index] / width;
        for (int v = std::max(row - 1, 0); v <= row + 1 && v < height; ++v)
        {
            for (int u = std::max(col - 1, 0); u <= col + 1 && u < width; ++u)
            {
                const auto next = static_cast<std::size_t>(v * width + u);
                if (!room[next] && grid[next] != 0)
                {
                    if (count == queue.size())
                    {
                        return false;
                    }
                    queue[count++] = static_cast<std::uint16_t>(next);
                    room[next] = true;
                }
            }
        }
    }
    return true;
}

struct RoomExtent
{
    float left = 0;
    float right = 0;

    void Include(int col, int row, const AreaCellCorners& cell, float focal, float edge) noexcept
    {
        constexpr int kHeightUnit = 16;
        constexpr int kTileSize = 2 * AREA_CELL_HALF;
        const auto& camera = g_AreaCamera.matrix;
        float min_y = SCREEN_HALF_HEIGHT, max_y = -SCREEN_HALF_HEIGHT;
        float min_x = edge, max_x = -edge;
        for (int corner = 0; corner < QUAD_VERTEX_COUNT; ++corner)
        {
            const int x = (col + (corner & 1)) * kTileSize - AREA_CELL_ORIGIN - AREA_CELL_HALF;
            const int y = (row + (corner >> 1)) * kTileSize - AREA_CELL_ORIGIN - AREA_CELL_HALF;
            const int z = -cell.corner_height[corner] * kHeightUnit;
            const auto view = [&](int i)
            {
                const auto& m = camera.m[i];
                return static_cast<float>(camera.t[i]) +
                       static_cast<float>(m[0] * x + m[1] * y + m[2] * z) / ONE;
            };
            const float depth = view(2);
            if (depth <= 0)
            {
                return;
            }
            const float scale = focal / depth;
            const float px = view(0) * scale, py = view(1) * scale;
            min_x = std::min(min_x, px);
            max_x = std::max(max_x, px);
            min_y = std::min(min_y, py);
            max_y = std::max(max_y, py);
        }
        if (min_x < edge && max_x > -edge && min_y < SCREEN_HALF_HEIGHT &&
            max_y > -SCREEN_HALF_HEIGHT)
        {
            left = std::max(left, -min_x);
            right = std::max(right, max_x);
        }
    }
};

int WingLimit(float room, float other) noexcept
{
    // Leave room for subpixel motion and trim only beyond the visible floor.
    constexpr int kPadding = 8;
    const float extra = room + kPadding - psx::kRetailViewportWidth / 2;
    if (room <= 0 || other <= room || extra > SceneWingMask * SceneWingUnit)
    {
        return 0;
    }
    return std::max(1, static_cast<int>(std::ceil(extra / static_cast<float>(SceneWingUnit))));
}

// Inclusive runs are ordered from the attachment joint toward the tip.
// Bend moves the highlight sideways, depth selects a row from the donor.
struct OutlineRow
{
    int left;
    int right;
    int bend;
    int depth;
};

struct OutlineOrigin
{
    int x;
    int y;
    int u;
    int v;
};

// Shorter stances expose only the outer part of the same rib. An adjacent
// membrane can supply the inner part of a run without drawing it twice.
template <std::size_t Covered = 0, psx::SpriteCell Membrane = psx::SpriteCell{}, std::size_t Rows>
consteval auto Outline(OutlineOrigin origin, const OutlineRow (&bounds)[Rows])
{
    static_assert(Covered < Rows);

    // Each intersected row can split once, retaining the donor on both sides.
    struct Runs
    {
        std::array<psx::SpriteCell, Rows - Covered + Membrane.h> cells{};
        std::size_t count = 0;

        constexpr auto Parts() const { return std::span(cells).first(count); }
    } result;

    for (std::size_t i = Covered; i < Rows; ++i)
    {
        const auto [left, right, bend, depth] = bounds[i];
        const int y = origin.y - static_cast<int>(i - Covered);
        const auto append = [&](int start, int end)
        {
            if (start < end)
            {
                result.cells[result.count++] = {static_cast<std::int16_t>(origin.x + start),
                                                static_cast<std::int16_t>(y),
                                                static_cast<std::uint8_t>(origin.u + start - bend),
                                                static_cast<std::uint8_t>(origin.v + depth),
                                                static_cast<std::uint8_t>(end - start),
                                                1};
            }
        };
        if constexpr (Membrane.h > 0)
        {
            if (y >= Membrane.y && y < Membrane.y + Membrane.h)
            {
                const int cut = Membrane.x - origin.x;
                append(left, std::min(right + 1, cut));
                append(std::max(left, cut + Membrane.w), right + 1);
                continue;
            }
        }
        append(left, right + 1);
    }
    return result;
}

constexpr std::span<const SpriteContour> GuardianWings() noexcept
{
    // Each run samples the actor's current page and CLUT. The two ribs move
    // independently and the raised stance already includes the outer strip.
    static constexpr psx::SpriteCell kSpur[] = {
        {-6, 8, 0, 24, 8, 32},  {-7, 29, 0, 43, 1, 12}, {-8, 31, 0, 43, 1, 10},
        {-9, 33, 0, 44, 1, 9},  {-10, 35, 0, 45, 1, 7}, {-11, 37, 0, 45, 1, 6},
        {-12, 39, 0, 46, 1, 5}, {-13, 41, 0, 46, 1, 3}, {-14, 43, 0, 53, 1, 2},
    };
    // Open, raised and bent wings expose the same curled tip at different joints.
    static constexpr OutlineRow kTipRows[] = {
        {-25, 15, 0, 1}, {-24, 15, 0, 2},  {-22, 15, 0, 3},  {-20, 15, 0, 4},  {-18, 15, 0, 5},
        {-15, 15, 0, 6}, {-13, 15, 0, 7},  {-10, 15, 0, 8},  {-7, 15, 0, 9},   {-5, 15, 0, 10},
        {-2, 15, 0, 11}, {1, 15, 0, 12},   {3, 15, 1, 13},   {5, 15, 2, 14},   {6, 15, 3, 15},
        {7, 16, 4, 16},  {8, 16, 5, 17},   {9, 17, 6, 18},   {10, 17, 7, 19},  {12, 18, 8, 20},
        {13, 18, 9, 21}, {14, 19, 10, 22}, {16, 19, 11, 23}, {18, 20, 12, 23}, {20, 20, 13, 23},
    };
    // Only the opaque core of the vein tile covers the tip. Its left padding is transparent.
    static constexpr psx::SpriteCell kVeins[] = {{-15, 0, 224, 0, 19, 6}};
    static constexpr auto kCrest = Outline<0, kVeins[0]>({0, 5, 46, 0}, kTipRows);
    static constexpr auto kRaised = Outline<4>({-6, -1, 46, 0}, kTipRows);
    static constexpr auto kBent = Outline<2>({5, -1, 46, 0}, kTipRows);
    // The raised pose exposes the outer rib intact. Follow its ink edge into
    // the curl and let the moving lower rib own the join at the other end.
    static constexpr psx::SpriteCell kRim[] = {
        {16, -9, 204, 16, 2, 1}, {16, -8, 203, 16, 3, 1}, {16, -7, 202, 16, 4, 1},
        {16, -6, 201, 16, 5, 1}, {16, -5, 200, 16, 8, 8}, {16, 3, 136, 120, 8, 2},
    };
    static constexpr psx::SpriteCell kLowerRim[] = {{16, 5, 136, 120, 8, 2}};
    static constexpr psx::SpriteCell kRibRoot[] = {{1, -1, 153, 121, 9, 2}};
    // The last two shaded rows roll over the claw as it pivots under the rib.
    static constexpr psx::SpriteCell kKnuckle[] = {{9, -1, 158, 134, 7, 2}};
    // The tattered edge follows the spar. Only the raised and bent stances
    // open a gap between the fringe and the inner membrane.
    static constexpr psx::SpriteCell kWeb[] = {
        {2, -1, 64, 1, 8, 1}, {3, -2, 64, 2, 8, 1},  {4, -3, 64, 3, 8, 1}, {6, -4, 64, 4, 6, 1},
        {8, -5, 64, 5, 4, 1}, {10, -6, 64, 6, 2, 1}, {-1, 0, 66, 2, 6, 1}, {-1, 1, 64, 0, 1, 9},
        {0, 10, 64, 0, 1, 3}, {1, 13, 64, 0, 1, 1},
    };
    static constexpr psx::SpriteCell kFringe[] = {
        {-2, -41, 2, 22, 3, 1},   {-5, -40, 1, 23, 6, 1},   {-8, -39, 1, 22, 9, 1},
        {-10, -38, 1, 14, 11, 1}, {-12, -37, 1, 15, 13, 1}, {-13, -36, 1, 16, 14, 1},
        {-14, -35, 1, 16, 1, 1},  {-9, -35, 6, 17, 10, 1},  {-8, -34, 7, 18, 9, 1},
        {-7, -33, 7, 19, 8, 1},   {-5, -32, 8, 20, 6, 1},   {-4, -31, 6, 21, 5, 1},
        {-3, -30, 4, 22, 5, 1},   {-2, -29, 1, 23, 4, 1},   {0, -28, 64, 0, 2, 1},
        {2, -27, 64, 1, 1, 1},
    };
    // The far wing's raised stance exposes the full hinge across two
    // contiguous tiles. Seat that same hinge on the open joint so both
    // the spine and the trailing rib keep their original dark outlines.
    static constexpr psx::SpriteCell kHinge[] = {{-3, -6, 0, 80, 48, 8}};
    static constexpr OutlineRow kSpineRows[] = {
        {7, 44, 0, 1},  {9, 43, 0, 2},  {11, 42, 0, 3}, {13, 42, 1, 4},  {15, 41, 1, 5},
        {18, 40, 2, 6}, {20, 40, 2, 7}, {22, 39, 2, 6}, {24, 38, 3, 5},  {26, 38, 3, 4},
        {27, 37, 3, 3}, {28, 37, 4, 2}, {29, 37, 4, 1}, {30, 37, 5, 0},  {31, 37, 6, 1},
        {32, 37, 7, 2}, {33, 37, 8, 3}, {35, 38, 9, 4}, {37, 38, 10, 5}, {38, 38, 11, 6},
    };
    static constexpr auto kSpine = Outline({kHinge[0].x, kHinge[0].y - 1, 0, 80}, kSpineRows);
    static constexpr auto kRaisedSpine = Outline({0, -1, 0, 80}, kSpineRows);
    static constexpr SpriteJoint kFoldJoint{40, 0, 10};
    static constexpr SpriteJoint kWebJoint{104, 152, 0};
    static constexpr SpriteJoint kSpar{160, 0, 7};
    static constexpr SpriteJoint kWingBase{0, 0, 0};
    static constexpr SpriteJoint kOpenJoint{64, 16, 1};
    static constexpr SpriteJoint kShortRib{120, 120, 5};
    static constexpr SpriteJoint kLongRib{152, 120, 5};
    static constexpr SpriteJoint kSplitRib{152, 120, 1};
    static constexpr SpriteJoint kClaw{200, 120, 6};
    static constexpr SpriteJoint kRaisedJoint{192, 16, 0};
    static constexpr SpriteJoint kBackJoint{168, 64, 11};
    static constexpr SpriteJoint kRaisedBack{0, 80, 3};
    static constexpr std::uint8_t kFrontSide = 1U;
    static constexpr std::uint8_t kBackSide = 2U;
    static constexpr SpriteContour kWings[] = {
        {kSpar, kSpur, {}, kFrontSide},
        {kSpar, kFringe, {}, kFrontSide},
        {kOpenJoint, kCrest.Parts(), {}, kFrontSide},
        {kOpenJoint, kRim, {}, kFrontSide},
        {kOpenJoint, kVeins, {}, kFrontSide},
        {kOpenJoint, kLowerRim, kShortRib, kFrontSide},
        {kLongRib, kRibRoot, {}, kFrontSide},
        {kSplitRib, kRibRoot, {}, kFrontSide},
        {kClaw, kKnuckle, {}, kFrontSide},
        {kRaisedJoint, kRaised.Parts(), {}, kFrontSide},
        {kFoldJoint, kBent.Parts(), kWingBase, kFrontSide},
        {kWebJoint, kWeb, {}, kFrontSide},
        {kBackJoint, kSpine.Parts(), kRaisedBack, kBackSide},
        {kBackJoint, kHinge, kRaisedBack, kBackSide},
        {kRaisedBack, kRaisedSpine.Parts(), {}, kBackSide},
    };
    // The open stance is the largest combination of simultaneous pieces.
    static_assert(std::size(kSpur) + std::size(kFringe) + kCrest.count + std::size(kRim) +
                      std::size(kVeins) + std::size(kLowerRim) + std::size(kRibRoot) +
                      std::size(kKnuckle) + kSpine.count + std::size(kHinge) <=
                  psx::kMaxSpriteAttachments);
    return kWings;
}

} // namespace

std::uint8_t FieldSceneryLimits(int extra) noexcept
{
    if (extra <= SceneWingUnit || !HasAdjacentRooms(g_GameArea.area_id))
    {
        return 0;
    }
    const auto* bundle = AREA_MAP_BUNDLE;
    if (bundle == nullptr)
    {
        return 0;
    }
    const int width = bundle->width, height = bundle->height;
    const int x = g_AreaCamera.scroll_x.part.integer, y = g_AreaCamera.scroll_y.part.integer;
    const auto count = static_cast<std::size_t>(width * height);
    const auto offset = bundle->grid_offset * sizeof(std::uint32_t);
    const auto focal = static_cast<float>(ReadGeomScreen());
    if (x < 0 || y < 0 || x >= width || y >= height || focal <= 0 ||
        offset < AREA_MAP_BUNDLE_SIZE + count * (sizeof(AreaCellCorners) + 1U) ||
        offset + count * sizeof(std::uint16_t) > kMapBytes)
    {
        return 0;
    }
    const std::span<const std::uint16_t> grid(AREA_MAP_GRID, count);
    RoomTiles room;
    if (!ConnectedRoom(room, grid, width, height, x, y))
    {
        return 0;
    }
    const auto* cells = AREA_MAP_CELLS;
    const float edge =
        static_cast<float>(SCREEN_HALF_WIDTH + extra + psx::kWidescreenRenderGuardCols);
    RoomExtent current, other;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (grid[i] != 0)
        {
            const int index = static_cast<int>(i);
            auto& extent = room[i] ? current : other;
            extent.Include(index % width, index / width, cells[i], focal, edge);
        }
    }
    return static_cast<std::uint8_t>(WingLimit(current.left, other.left) |
                                     (WingLimit(current.right, other.right) << SceneWingBits));
}

std::uint8_t FieldEnvironmentFlags(bool paused) noexcept
{
    std::uint8_t flags = SceneEnvFlagHasClock | (paused ? SceneEnvFlagPaused : 0);
    switch (g_GameArea.area_id)
    {
    case AREA_ID_DAUNA_MINE_WORKER:
    case AREA_ID_DAUNA_MINE_INTRO:
    case AREA_ID_DAUNA_MINE_WHELP:
        flags |= SceneEnvFlagChrysm;
        break;
    case AREA_ID_MYRIA_STATION_MYRIA_FIGHT:
        flags |= SceneEnvFlagLeftStage;
        break;
    case AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE:
    {
        // Scene_RunWakingCabin stages the bed and bedroom on adjacent parts of one map.
        constexpr int kWakingCabin = 2;
        constexpr int kBedroomEntry = 2;
        if (g_ScenarioState.step == kWakingCabin && g_ScenarioState.sub_step >= kBedroomEntry)
        {
            flags |= SceneEnvFlagBoundedStage;
        }
        break;
    }
    default:
        break;
    }
    return flags;
}

SceneEnvironment FieldRegion() noexcept
{
    if (g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP)
    {
        return SceneMap;
    }
    if (g_GameArea.request_flags & AREA_LOAD_FLAG_FISHING)
    {
        return SceneWater;
    }
    const auto area = static_cast<std::size_t>(g_GameArea.area_id);
    return LightRegionAt(area, COORD_INT(g_AreaCamera.scroll_x), COORD_INT(g_AreaCamera.scroll_y));
}

const WideBossFraming* BossFraming(std::uint16_t area) noexcept
{
    // Dragon Lord's folded pose contains the crest and both membranes.
    static constexpr SpriteGroup kFolded[] = {
        {{160, 216, 5}, {152, 200, 4}},
        {{8, 224, 1}, {0, 200, 1}},
        {{64, 200, 14}, {0, 200, 1}},
        {{64, 232, 6}, {32, 232, 7}},
    };
    static constexpr auto kStages = []
    {
        std::array<WideBossFraming, kFieldAreas> entries{};
        constexpr SpriteCompletion kDragonLord{
            .bank = SpriteBank::Field, .action = 2, .pose = 5, .groups = kFolded};
        entries[AREA_ID_EDEN_TEEPO_FIGHT] = {.sprite = kDragonLord, .left_extent = 156};

        // Bounds include the lunge and the two highest poses of the fire attack.
        constexpr WideBossFraming kGuardian{
            .sprite = {.bank = SpriteBank::Field, .contours = GuardianWings()},
            .top_extent = 139,
            .left_extent = 144};
        entries[AREA_ID_CLIFF_GAIST] = kGuardian;
        entries[AREA_ID_BOSS_LOOKALIKE_SAMPLE_9] = kGuardian;
        entries[AREA_ID_BOSS_LOOKALIKE_SAMPLE_9].wrap_party_panel = true;
        return entries;
    }();
    if (area >= kStages.size())
    {
        return nullptr;
    }
    const auto& stage = kStages[area];
    return stage.anchor != SceneAnchorCenter || !stage.sprite.groups.empty() ||
                   !stage.sprite.contours.empty()
               ? &stage
               : nullptr;
}

std::span<const std::uint8_t> SpriteScripts(SpriteBank bank) noexcept
{
    const auto id =
        bank == SpriteBank::Battle ? psx::ArenaID::BattleScripts : psx::ArenaID::AreaScripts;
    const auto& arena = psx::kArenaTable[static_cast<std::size_t>(id)];
    return {MEM_PTR(u8, arena.ps1_base), arena.size};
}

std::size_t FieldSpriteCells(std::uint16_t pose, const psx::SpriteCell& parent,
                             std::span<psx::SpriteCell> cells) noexcept
{
    return FieldSpriteCellsFiltered(pose, parent, cells, 0U);
}

std::size_t FieldSpriteCellsFiltered(std::uint16_t pose, const psx::SpriteCell& parent,
                                     std::span<psx::SpriteCell> cells,
                                     std::uint8_t suppress_sides) noexcept
{
    const auto* stage = BossFraming(g_GameArea.area_id);
    if (!stage)
    {
        return 0;
    }
    const auto& rule = stage->sprite;
    return CompleteSpritePose(rule, SpriteScripts(rule.bank), pose, parent, cells, suppress_sides);
}

psx::SpritePoseView QueryFieldSpritePose(std::uint16_t pose, const psx::SpriteCell& parent) noexcept
{
    const auto* stage = BossFraming(g_GameArea.area_id);
    if (!stage || stage->sprite.contours.empty())
    {
        return {};
    }
    const auto key = stage->sprite.contours.front().parent;
    constexpr std::uint8_t kUnit = 8U;
    constexpr std::uint8_t kRow = 4U;
    const std::uint8_t w = static_cast<std::uint8_t>(kUnit * (1U + key.size % kRow));
    const std::uint8_t h = static_cast<std::uint8_t>(kUnit * (1U + key.size / kRow));
    if (key.u != parent.u || key.v != parent.v || w != parent.w || h != parent.h)
    {
        return {};
    }
    const auto scripts = SpriteScripts(stage->sprite.bank);
    constexpr std::size_t kDirectoryWord = sizeof(std::uint32_t);
    const std::size_t entry = static_cast<std::size_t>(stage->sprite.section) * kDirectoryWord;
    const std::size_t header = entry + 2U * kDirectoryWord;
    if (scripts.size() < header)
    {
        return {};
    }
    const std::size_t start = core::endian::ReadLe32(scripts.data() + entry);
    const std::size_t end = core::endian::ReadLe32(scripts.data() + entry + kDirectoryWord);
    if (start < header || start > pose || end <= pose || end > scripts.size())
    {
        return {};
    }
    const std::size_t at = pose;
    constexpr std::size_t kCellBytes = 5U;
    if (at >= end || kCellBytes * scripts[at] > end - at - 1U)
    {
        return {};
    }
    const auto cells = scripts.subspan(at + 1U, kCellBytes * scripts[at]);
    for (std::size_t i = 0U; i + kCellBytes <= cells.size(); i += kCellBytes)
    {
        if (cells[i] == key.size && cells[i + 3U] == key.u && cells[i + 4U] == key.v)
        {
            return {.area = g_GameArea.area_id, .cells = cells, .origin_index = i};
        }
    }
    return {};
}

psx::ScenePackets FieldPackets() noexcept
{
    // Floor and wall lists append in arena order. The last tail across both
    // banks bounds the entire live prefix, including the pending draw.
    const std::span pairs(Area_GetExtendedPrims(), VIEWPORT_EXT_CELL_CAPACITY);
    const auto base = reinterpret_cast<std::uintptr_t>(pairs.data());
    constexpr auto kPairBytes = sizeof(pairs[0]);
    std::size_t active = 0;
    for (const auto& row : g_AreaCellPacketLists)
    {
        for (const auto& list : std::span(row).first<2 * GFX_BUFFER_COUNT>())
        {
            const auto offset = reinterpret_cast<std::uintptr_t>(list.tail) - base;
            if (list.head != nullptr && offset < pairs.size_bytes())
            {
                active = std::max(active, offset / kPairBytes + 1U);
            }
        }
    }
    return {.cell_keys = g_AreaWsCellPackets,
            .cell_count = &g_AreaWsCellPacketCount,
            .extended = std::as_writable_bytes(pairs),
            .active_bytes = active * kPairBytes};
}

void RestoreFieldTerrain() noexcept
{
    // A monitor change needs fresh terrain for both draw banks. Repainting
    // a stationary view on load would change the guest's scratchpad and timer.
    Viewport_InvalidateCellCache();
    if (FieldViewportChanged() &&
        (psx::WidescreenHostExtraCols() > 0 || FieldPackets().active_bytes != 0))
    {
        g_AreaCameraMotion.refresh_count =
            std::max<std::uint8_t>(g_AreaCameraMotion.refresh_count, GFX_BUFFER_COUNT);
    }
}

void* BuildFieldTable(std::span<const psx::NativeAsset> assets)
{
    // OnBoot clears the old table hook before rebuilding from the current disc.
    // The port projects only plain data into its native pointer-width AreaLoad.
    static std::array<AreaLoad*, kFieldAreas> s_entries;
    static std::array<NativeField, kFieldAreas> s_fields;
    std::ranges::copy(g_AreaLoads, s_entries.begin());
    for (const auto& asset : assets)
    {
        const auto area = asset.key % kFieldAreas;
        if (asset.key >= 2 * kFieldAreas || s_entries[area] == nullptr || asset.bytes.empty())
        {
            return nullptr;
        }
        auto& field = s_fields[area];
        if (s_entries[area] != &field.record)
        {
            field = {.record = *s_entries[area]};
            s_entries[area] = &field.record;
        }
        if (!field.Bind(asset))
        {
            return nullptr;
        }
    }
    return static_cast<void*>(s_entries.data());
}
} // namespace bof3
