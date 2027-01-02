#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx::detail
{
namespace
{

constexpr auto kFlamePage = 0x1BU;
constexpr std::array<int, 4> kStreetWick{240, 8, 247, 15};

// Only these atlas windows read their light state from the active lamp palette.
FixtureKind LampPanel(const GPUVertex& v) noexcept
{
    constexpr auto kLampPage = 0x95U;
    constexpr auto kLampClut = 0x7900U;
    constexpr auto kPlatformClut = 0x7940U;
    constexpr std::array<int, 4> kFlameFront{240, 20, 248, 31};
    constexpr std::array<int, 4> kFlameSide{240, 8, 248, 19};
    constexpr std::array<int, 4> kPlatformLeft{192, 128, 207, 175};
    constexpr std::array<int, 4> kPlatformRight{208, 128, 223, 175};
    constexpr std::array<int, 4> kLeft{96, 128, 111, 175};
    constexpr std::array<int, 4> kRight{112, 128, 127, 175};
    const auto page = v.tpage & kTpageMask;
    if (page != kFlamePage && page != kLampPage)
    {
        return FixtureKind::None;
    }
    const std::array<int, 4> bounds{v.u_min, v.v_min, v.u_max, v.v_max};
    if (page == kFlamePage)
    {
        // The small street lamp has one front wick. Its adjacent side and
        // metal cap must not reserve additional shadow slots.
        if (v.clut != kFlameClut)
        {
            return FixtureKind::None;
        }
        if (bounds == kStreetWick)
        {
            return FixtureKind::Wick;
        }
        return (bounds == kFlameFront || bounds == kFlameSide) ? FixtureKind::Cage
                                                               : FixtureKind::None;
    }
    if (v.clut == kPlatformClut)
    {
        return bounds == kPlatformLeft || bounds == kPlatformRight ? FixtureKind::Lamp
                                                                   : FixtureKind::None;
    }
    return v.clut == kLampClut && (bounds == kLeft || bounds == kRight) ? FixtureKind::Lamp
                                                                        : FixtureKind::None;
}

bool UsesLampPalette(FixtureKind kind) noexcept
{
    return kind == FixtureKind::Lamp || kind == FixtureKind::Wick || kind == FixtureKind::Cage;
}

// A field fire and the furnace share a row of eight animated cells.
// Manor candles occupy only the wick in an otherwise opaque wall panel.
FixtureKind WallFixture(const GPUVertex& v, std::uint16_t atlas) noexcept
{
    constexpr auto kHearthClut = 0x78C2U;
    constexpr auto kManorPage = 0x99U;
    constexpr auto kSconceClut = 0x7A40U;
    const auto page = v.tpage & kTpageMask;
    if ((atlas == SceneAtlasHearth || atlas == SceneAtlasForge || atlas == SceneAtlasTableLights) &&
        page == kFlamePage && v.clut == kHearthClut && v.u_min >= 0 && v.u_max <= 255 &&
        v.u_min % 32 == 0 && v.u_max - v.u_min == 31 && v.v_min == 64 && v.v_max == 79)
    {
        return FixtureKind::Hearth;
    }
    if (atlas == SceneAtlasManor && page == kManorPage && v.clut == kSconceClut && v.u_min == 64 &&
        v.u_max == 79 && v.v_min == 96 && v.v_max == 143)
    {
        return FixtureKind::Sconce;
    }
    constexpr auto kMarketPage = 0x95U;
    constexpr auto kMarketClut = 0x79C0U;
    if (atlas == SceneAtlasMarket && page == kMarketPage && v.clut == kMarketClut &&
        v.u_max - v.u_min == 15)
    {
        const bool front = (v.u_min == 80 || v.u_min == 96) && v.v_min == 168 && v.v_max == 199;
        const bool side = v.v_min == 144 && ((v.u_min == 160 && v.v_max == 183) ||
                                             (v.u_min == 176 && v.v_max == 167));
        if (front || side)
        {
            return FixtureKind::SplitSconce;
        }
    }
    return FixtureKind::None;
}

// Fractions across and down the emitting quad. Both halves of a
// Syn City lamp share the same wick, even where one face ends at the awning.
struct FixtureMount
{
    float across;
    float down;
};

FixtureMount WickPosition(FixtureKind kind, const GPUVertex& v, std::uint16_t atlas) noexcept
{
    if (kind == FixtureKind::SplitSconce)
    {
        const float u = (v.u_min == 80 || v.u_min == 160) ? 1.0F : 0.0F;
        const float wick = v.v_min == 168 ? 174.5F : 159.5F;
        return {u, (wick - static_cast<float>(v.v_min)) / static_cast<float>(v.v_max - v.v_min)};
    }
    constexpr float kFixtureCenterAcross = 0.5F;
    constexpr int kSingleWickRow = 232;
    constexpr int kGlassLampColumn = 192;
    constexpr float kCandleWick = 0.196F;
    constexpr float kOilFlame = 0.50F;
    constexpr float kThreeWickCenter = 0.24F;
    constexpr float kManorSconceWickDown = 0.277F;
    constexpr float kDefaultFixtureWickDown = 0.62F;
    if (kind == FixtureKind::Sconce)
    {
        if (v.v_min == kSingleWickRow)
        {
            // Momo's tower mounts a short oil lamp in the ordinary candle cell.
            const bool oil = v.u_min == kGlassLampColumn || atlas == SceneAtlasOilLamp;
            return {kFixtureCenterAcross, oil ? kOilFlame : kCandleWick};
        }
        // Three wicks share a mount so a turning camera never splits the cast.
        constexpr int kCandelabraRow = 192;
        return {kFixtureCenterAcross,
                v.v_min == kCandelabraRow ? kThreeWickCenter : kManorSconceWickDown};
    }
    return {kFixtureCenterAcross, kDefaultFixtureWickDown};
}

FixtureKind IdentifyFixture(const GPUVertex& v, const FieldEnvironment& env, bool wick) noexcept
{
    // Match the exact retail masks in bof3_light_sources. Pigment alone cannot
    // distinguish a beacon from a costume, or a crystal from a plant spark.
    constexpr auto kPropPage = 0x9BU;
    constexpr auto kCampClut = 0x7A40U;
    constexpr auto kMeshPage = 0x3BU;
    constexpr auto kMeshClutFirst = 0x78C3U;
    constexpr auto kMeshClutLast = 0x78C5U;
    constexpr auto kStationPage = 0x99U;
    constexpr auto kShardPage = 0xBBU;
    constexpr auto kSealPage = 0xB7U;
    constexpr auto kSealClut = 0x7980U;
    constexpr auto kPropClut = 0x7B00U;
    if (wick)
    {
        if (const auto wall = WallFixture(v, env.light_atlas); wall != FixtureKind::None)
        {
            return wall;
        }
        return LampPanel(v);
    }
    const auto page = v.tpage & kTpageMask;
    using Bounds = std::array<int, 4>;
    const Bounds bounds{v.u_min, v.v_min, v.u_max, v.v_max};
    // The sealed pyramid uses mirrored strips. During the awakening its
    // rotating faces alternate between the full facet and a flash cell.
    if (env.light_atlas == SceneAtlasAngelTower && page == kSealPage && v.clut == kSealClut &&
        ((v.a == kSemiAlpha + 1U && bounds == Bounds{96, 64, 111, 95}) ||
         (v.a == kSemiAlpha &&
          (bounds == Bounds{0, 0, 95, 95} || bounds == Bounds{240, 0, 255, 15}))))
    {
        return FixtureKind::Seal;
    }
    if (v.a == kSemiAlpha && page == kPropPage && !IsBattleRegion(env.region))
    {
        constexpr auto kFirstTableClut = 0x79C0U;
        constexpr auto kLastTableClut = 0x7AC0U;
        constexpr auto kTableBankStride = 64U;
        constexpr auto kCastleClut = 0x7A00U;
        constexpr auto kTowerClut = 0x7A80U;
        constexpr Bounds kCandle{128, 232, 143, 255};
        constexpr Bounds kCandelabra{128, 192, 159, 231};
        constexpr Bounds kGlassLamp{192, 232, 207, 255};
        const auto atlas = env.light_atlas;
        const bool wall =
            (atlas == SceneAtlasWyndia || atlas == SceneAtlasMagma) && v.clut == kPropClut;
        const bool tower = atlas == SceneAtlasOilLamp && v.clut == kTowerClut;
        const bool bank =
            v.clut >= kFirstTableClut && v.clut <= kLastTableClut && v.clut % kTableBankStride == 0;
        const bool table = atlas == SceneAtlasTableLights && bank;
        const bool inn = bank && (atlas == SceneAtlasHearth || atlas == SceneAtlasForge ||
                                  atlas == SceneAtlasRelay);
        if (((wall || tower || table || inn) && bounds == kCandle) ||
            (table && (bounds == kGlassLamp || (v.clut == kCastleClut && bounds == kCandelabra))))
        {
            return FixtureKind::Sconce;
        }
    }
    // The solid shell also emits, but the two intersecting planes alone
    // give a stable point at the centre of the Plant's crystal.
    constexpr auto kPlantPage = 0xB5U;
    constexpr auto kPlantClut = 0x79C0U;
    const bool raised_effect = v.a == kSemiAlpha + 1U || v.a == kLightGlassAlpha;
    if (env.light_atlas == SceneAtlasPlant && raised_effect && page == kPlantPage &&
        v.clut == kPlantClut && bounds == Bounds{0, 240, 15, 255})
    {
        return FixtureKind::Chrysm;
    }
    if (v.a == kLightRaisedAlpha && page == kFlamePage && v.clut == kFlameClut &&
        (bounds == Bounds{252, 0, 255, 39} || bounds == Bounds{248, 0, 251, 39}))
    {
        return FixtureKind::Post;
    }
    // The top rim of a raised panel has a measured mount. Flat walkway
    // tiles which reuse this material contribute only diffuse radiance.
    const bool sanctuary = env.light_atlas == SceneAtlasSanctuary;
    constexpr auto kTrimPage = 0x97U;
    // The centre of the seven-cell reactor is a ground receiver. Register
    // just its core as a point source, without tagging the floor as raised.
    constexpr Bounds kReactorCore{128, 144, 143, 159};
    if (sanctuary && v.a == kOpaqueAlpha && page == kTrimPage && v.clut == kEnamelClut &&
        bounds == kReactorCore)
    {
        return FixtureKind::Chrysm;
    }
    if (sanctuary && v.a == kLightRaisedAlpha && page == kTrimPage && v.clut == kEnamelClut &&
        v.v_min == 192 && v.v_max == 207 && v.u_min >= 0 && v.u_min < 64 && v.u_min % 16 == 0 &&
        v.u_max == v.u_min + 15)
    {
        return FixtureKind::Lantern;
    }
    if ((sanctuary || env.light_atlas == SceneAtlasStation) && v.a == kLightRaisedAlpha &&
        page == kStationPage && v.clut == kBeaconClut && bounds == Bounds{64, 16, 79, 31})
    {
        return FixtureKind::Beacon;
    }
    if (env.region == SceneCamp && page == kPropPage && v.clut == kCampClut &&
        bounds == Bounds{128, 216, 143, 255})
    {
        return FixtureKind::Camp;
    }
    if (v.a == kLightFlameAlpha)
    {
        return FixtureKind::Brazier;
    }
    if ((env.flags & SceneEnvFlagChrysm) != 0U && raised_effect)
    {
        if (page == kMeshPage && v.clut >= kMeshClutFirst && v.clut <= kMeshClutLast &&
            bounds != Bounds{224, 48, 255, 79})
        {
            return FixtureKind::Chrysm;
        }
        if (page == kShardPage && v.clut == kPropClut &&
            (bounds == Bounds{168, 0, 207, 39} || bounds == Bounds{208, 0, 239, 23} ||
             bounds == Bounds{208, 24, 231, 47}))
        {
            return FixtureKind::Shard;
        }
    }
    return FixtureKind::None;
}

int FixtureTexel(int coordinate, std::uint32_t window) noexcept
{
    return static_cast<int>(
        ((static_cast<unsigned>(coordinate) & window) | (window >> kHalfWordShift)) & kByteMask);
}

// A pack mask or rule may relight an extinguished face. Without overrides,
// skip measuring and queuing dark faces.
bool LampNeedsMaterial(const GPUContext& gpu) noexcept
{
    return gpu.present.render_overrides_any || gpu.textures != nullptr;
}

// Unlit cages and lit wicks share the same 4-bit palette. The 8-bit glass
// panels also occur on timber. Only texels used by the face can cast light.
bool NativeLampIsLit(const GPUContext& gpu, const GPUVertex& v, FixtureKind kind) noexcept
{
    constexpr int kWickPageX = 11 * 64;
    constexpr int kPanelPageX = 5 * 64;
    constexpr int kPageY = 256;
    constexpr int kPanelGlassRows = 16;
    constexpr unsigned kClutShiftY = 6U;
    constexpr unsigned kClutMaskX = 63U;
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    const bool wick = kind == FixtureKind::Wick || kind == FixtureKind::Cage;
    const auto& targets = gpu.targets;
    const SDL_Rect palette{static_cast<int>(v.clut & kClutMaskX) * 16, v.clut >> kClutShiftY,
                           wick ? 16 : 256, 1};
    if (targets.rgb24_shadow.size() != kVRAMPixels ||
        !AreTileBitsSet(targets.shadow_valid_tiles, palette))
    {
        return false;
    }

    // Sample every tiny flame texel. The panel test retains its sparse
    // three-sample threshold over the glass above the wooden base.
    const auto* words = targets.rgb24_shadow.data();
    const auto* colors = words + palette.y * kVRAMWidth + palette.x;
    const int page = wick ? kWickPageX : kPanelPageX;
    const int step = wick ? 1 : 2;
    const int end = wick ? v.v_max + 1 : v.v_min + kPanelGlassRows;
    const int first = page + FixtureTexel(v.u_min, v.twin) / (wick ? 4 : 2);
    // RGB555 lower bounds of the warm and white ramps in the light mask.
    const int minRed = wick ? 19 : 23;
    const int minGreen = wick ? 9 : 12;
    const int minAmber = wick ? 4 : 8;
    const int minWhite = wick ? 26 : 27;
    int needed = wick ? 1 : 3;
    for (int y = v.v_min + step - 1; y < end; y += step)
    {
        const int row = kPageY + FixtureTexel(y, v.twin >> kByteShift);
        // All recognized faces fit in one horizontal VRAM tile, even
        // when a texture window redirects the lamp to a neighbouring cell.
        if (!AreTileBitsSet(targets.shadow_valid_tiles, {first, row, 1, 1}))
        {
            continue;
        }
        const auto* line = words + row * kVRAMWidth + page;
        for (int x = v.u_min; x <= v.u_max; x += step)
        {
            const unsigned u = static_cast<unsigned>(FixtureTexel(x, v.twin));
            const auto idx = wick ? (line[u / 4U] >> (4U * (u % 4U))) & 15U
                                  : (line[u / 2U] >> (8U * (u % 2U))) & kByteMask;
            const auto color = colors[idx];
            const int r = color & kChannel5Max;
            const int g = (color >> kGreenShift) & kChannel5Max;
            const int b = (color >> kBlueShift) & kChannel5Max;
            const bool warm = r >= minRed && g >= minGreen && r - b >= minAmber;
            if ((warm || std::min({r, g, b}) >= minWhite) && --needed == 0)
            {
                return true;
            }
        }
    }
    return false;
}

// Batch indices order both streams. A run can cover several fixture
// faces, and a missing sprite extension can leave a gap between runs.
const BatchTexRun* FixtureMask(std::span<const BatchTexRun>& runs, std::uint32_t index) noexcept
{
    while (!runs.empty() && runs.front().first_index + runs.front().index_count <= index)
    {
        runs = runs.subspan(1);
    }
    if (runs.empty())
    {
        return nullptr;
    }
    const auto& run = runs.front();
    return run.first_index <= index && !run.emission.empty() ? &run : nullptr;
}

// Read exactly the native texels addressed by the light-mask pass. A sheet can
// hold several lamps and unused bright padding. STP is independent of emission.
bool ApplyFixtureEmission(ProjectedFixture& source, const GPUVertex& v, const BatchTexRun& run)
{
    const auto& rect = run.texel_rect;
    if (rect.w <= 0 || rect.h <= 0 ||
        run.emission.size() != static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h))
    {
        return false;
    }
    const auto address = [](int coordinate, std::uint32_t window, int origin, int extent)
    { return std::clamp(FixtureTexel(coordinate, window) - origin, 0, extent - 1); };
    constexpr unsigned kFullMask = 127U;
    constexpr unsigned kPeak = kFullMask * kByteMask * kByteMask;
    unsigned peak = 0;
    std::array<std::uint64_t, 3> flux{};
    for (int y = v.v_min; y <= v.v_max; ++y)
    {
        const int row = address(y, v.twin >> kByteShift, rect.y, rect.h) * rect.w;
        for (int x = v.u_min; x <= v.u_max; ++x)
        {
            const int column = address(x, v.twin, rect.x, rect.w);
            const auto rgba = run.emission[static_cast<std::size_t>(row + column)];
            const auto weight = (rgba >> kTopByteShift) & kFullMask;
            if (weight == 0U)
            {
                continue;
            }
            for (unsigned c = 0; c < flux.size(); ++c)
            {
                const auto value = (rgba >> (c * kByteShift)) & kByteMask;
                const auto power = value * value * weight;
                flux[c] += power;
                peak = std::max(peak, power);
            }
        }
    }
    if (peak == 0U)
    {
        return false;
    }
    // Normalizing the integrated hue keeps a white-hot center from hiding
    // colored glass. Only the strongest sample sets the shadow ray's weight.
    const float max_flux = static_cast<float>(std::ranges::max(flux));
    source.color = 0U;
    for (const auto energy : flux)
    {
        const auto value = std::sqrt(static_cast<float>(energy) / max_flux);
        source.color = (source.color << kByteShift) |
                       static_cast<std::uint32_t>(std::lround(value * kByteMask));
    }
    source.strength *= static_cast<float>(peak) / static_cast<float>(kPeak);
    return true;
}

void AddFixture(FixtureList& list, const ProjectedFixture& candidate) noexcept
{
    // Two panels of the same lantern and overlapping facets of one crystal
    // share one local shadow ray. Never merge across a large depth discontinuity.
    constexpr float kMergeRadius = 12.0F;
    constexpr float kMergeDepthFraction = 0.035F;
    for (auto& f : std::span{list.lights}.first(list.count))
    {
        const float dx = f.x - candidate.x;
        const float dy = f.y - candidate.y;
        if (f.native_color == candidate.native_color &&
            dx * dx + dy * dy < kMergeRadius * kMergeRadius &&
            std::abs(f.view_z - candidate.view_z) <
                std::min(f.view_z, candidate.view_z) * kMergeDepthFraction)
        {
            if (candidate.strength > f.strength ||
                (candidate.strength == f.strength && candidate.color > f.color))
            {
                f = candidate;
            }
            return;
        }
    }
    if (list.count < list.lights.size())
    {
        list.lights[list.count++] = candidate;
    }
}

struct MeasuredFixture
{
    FixturePose pose{};
    float energy = 0.0F;
};

using ViewPoint = std::array<float, 3>;
using Face = std::array<ViewPoint, kQuadVertices>;

// The two visible panes of a hanging glass cube share an optical centre.
// The inward normal points away from the eye on either visible face.
MeasuredFixture MeasureCage(const Face& face, const DisplayPageState& page,
                            std::span<const GPUVertex> vertices) noexcept
{
    ViewPoint centre{}, side{}, down{};
    float tint = 0.0F;
    for (std::size_t j = 0; j < centre.size(); ++j)
    {
        centre[j] = (face[0][j] + face[1][j] + face[2][j] + face[3][j]) * 0.25F;
        side[j] = face[1][j] - face[0][j];
        down[j] = face[2][j] - face[0][j];
    }
    const ViewPoint normal{side[1] * down[2] - side[2] * down[1],
                           side[2] * down[0] - side[0] * down[2],
                           side[0] * down[1] - side[1] * down[0]};
    const auto dot = [](const ViewPoint& a, const ViewPoint& b)
    { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float area2 = dot(normal, normal);
    if (!(area2 > 0.0F))
    {
        return {};
    }
    const float half = std::sqrt(dot(side, side)) * 0.5F;
    const float scale = std::copysign(half / std::sqrt(area2), dot(centre, normal));
    for (std::size_t j = 0; j < centre.size(); ++j)
    {
        centre[j] += scale * normal[j];
    }
    for (const auto& v : vertices)
    {
        tint += static_cast<float>(std::max({v.r, v.g, v.b}));
    }
    const float focal = page.projection_focal / centre[2];
    const ProjectedPoint source{page.projection_cx + centre[0] * focal,
                                page.projection_cy + centre[1] * focal, centre[2]};
    return {{source, {}, kCageRange * half * focal},
            std::min(1.0F, tint / static_cast<float>(kQuadVertices * kNeutralTint))};
}

MeasuredFixture MeasureSolid(const DisplayPageState& page, const FixtureMotion& binding,
                             std::span<const GPUVertex> vertices, float units) noexcept
{
    const float focal = page.projection_focal;
    if (!page.projection_valid || !(focal > 0) || vertices.size() != kQuadVertices)
    {
        return {};
    }
    Face face{};
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        const auto& p = vertices[i].projected;
        if (!(p.depth > 0.0F) || !std::isfinite(p.depth))
        {
            return {};
        }
        face[i] = {(p.x * units + static_cast<float>(binding.offset_x) - page.projection_cx) *
                       p.depth / focal,
                   (p.y * units + static_cast<float>(binding.offset_y) - page.projection_cy) *
                       p.depth / focal,
                   p.depth};
    }
    if (binding.kind == FixtureKind::Cage)
    {
        return MeasureCage(face, page, vertices);
    }
    // The seal's faces share one light on its vertical axis. A projected
    // triangle centroid would orbit Deis and jump whenever a face turns away.
    // The apex height is 3/2 of the apothem (Area_AngelTowerSpinDrawImage).
    using Point = ViewPoint;
    const bool strip = vertices.front().a != kSemiAlpha;
    Point apex{}, mid{}, axis{}, toTip{};
    for (std::size_t j = 0; j < apex.size(); ++j)
    {
        // The lowest strip spans one third of the ridge and one sixth of the base.
        const float corner = strip ? face[0][j] : face[2][j];
        apex[j] = strip ? 3.0F * face[1][j] - 2.0F * corner : face[0][j];
        axis[j] = (face[3][j] - corner) * (strip ? 3.0F : 0.5F);
        mid[j] = corner + axis[j];
        toTip[j] = apex[j] - mid[j];
    }
    const float halfEdge = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (!(halfEdge > 0.0F))
    {
        return {};
    }
    const Point normal{axis[1] * toTip[2] - axis[2] * toTip[1],
                       axis[2] * toTip[0] - axis[0] * toTip[2],
                       axis[0] * toTip[1] - axis[1] * toTip[0]};
    // Rotate the slant height toward the floor in the section perpendicular
    // to the base edge. The mirrored strips have opposite winding.
    constexpr float kSlope = 1.5F;
    constexpr float kCoreHeight = 0.40F;
    const float scale = (strip && normal[1] < 0.0F ? -kSlope : kSlope) / halfEdge;
    Point base{}, core{};
    for (std::size_t j = 0; j < base.size(); ++j)
    {
        base[j] = mid[j] + (toTip[j] + scale * normal[j]) / (1.0F + kSlope * kSlope);
        core[j] = std::lerp(base[j], apex[j], kCoreHeight);
    }
    if (!(core[2] > 0.0F && base[2] > 0.0F))
    {
        return {};
    }
    const auto project = [&](const Point& p)
    {
        return ProjectedPoint{page.projection_cx + p[0] * focal / p[2],
                              page.projection_cy + p[1] * focal / p[2], p[2]};
    };
    // The seal's faces rotate through half to full tint. Only the scripted
    // dissolve drops below half tint. Reflections should not pulse the room.
    constexpr float kFacetFloor = 0.5F * kNeutralTint;
    const float energy = vertices.front().r / kFacetFloor;
    return {{project(core), project(base), halfEdge * focal / core[2]}, std::min(energy, 1.0F)};
}

// Use the exact corners that carry the mask's depth. Midpoint XY is in
// half pixels, but projection depth stays in camera units at every rate.
MeasuredFixture MeasureFixture(const DisplayPageState& page, const FixtureMotion& binding,
                               std::span<const GPUVertex> vertices, float units) noexcept
{
    const auto kind = binding.kind;
    if (kind == FixtureKind::Seal || kind == FixtureKind::Cage)
    {
        return MeasureSolid(page, binding, vertices, units);
    }
    const auto& v = vertices.front();
    const float ox = static_cast<float>(binding.offset_x);
    const float oy = static_cast<float>(binding.offset_y);
    // A lantern's two mirrored panels meet at the wick. The atlas edge
    // identifies the seam even when the camera rotates behind the model.
    const bool lantern = kind == FixtureKind::Lantern;
    const bool beacon = kind == FixtureKind::Beacon || lantern;
    const bool panel = kind == FixtureKind::Lamp || kind == FixtureKind::Post || beacon;
    auto seam = v.u_min == 96 || v.u_min == 192 || v.u_min == 248 ? v.u_max : v.u_min;
    if (beacon)
    {
        // Both visible faces meet at the nearest edge of the glowing rim.
        // Following that edge keeps the emitter outside its own occluder.
        seam = std::ranges::min_element(vertices, {}, [](const GPUVertex& corner)
                                        { return corner.projected.depth; })
                   ->u;
    }
    const bool candle = kind == FixtureKind::Sconce || kind == FixtureKind::SplitSconce;
    const bool campfire = kind == FixtureKind::Campfire;
    const bool mounted = kind == FixtureKind::Hearth || candle || campfire;
    const auto mount =
        campfire ? FixtureMount{0.5F, 0.5F} : WickPosition(kind, v, page.environment.light_atlas);
    ProjectedPoint foot{};
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float tint = 0.0F;
    float weight = 0.0F;
    for (const auto& vert : vertices)
    {
        auto p = vert.projected;
        if (binding.sprite_depth > 0.0F)
        {
            p = {static_cast<float>(vert.x), static_cast<float>(vert.y), binding.sprite_depth};
        }
        p.x *= units;
        p.y *= units;
        if (!(p.depth > 0.0F) || !std::isfinite(p.depth))
        {
            return {};
        }
        if (panel && std::abs(vert.u - seam) > 1)
        {
            continue;
        }
        if (panel && vert.v == v.v_max)
        {
            foot = {p.x + ox, p.y + oy, p.depth};
            if (beacon)
            {
                continue;
            }
        }
        // A wall cell carries both the wick and its support. Interpolate
        // in view space, so rotating the camera never detaches the flame.
        float w = (kind == FixtureKind::Lamp || kind == FixtureKind::Camp) && vert.v <= v.v_min + 1
                      ? 3.0F
                      : 1.0F;
        if (mounted)
        {
            const float column = vert.u == v.u_max ? mount.across : 1.0F - mount.across;
            const float depth = column * p.depth;
            const bool bottom = vert.v == v.v_max;
            if (bottom)
            {
                foot.x += (p.x + ox) * depth;
                foot.y += (p.y + oy) * depth;
                foot.depth += depth;
            }
            w = (bottom ? mount.down : 1.0F - mount.down) * depth;
        }
        x += w * p.x;
        y += w * p.y;
        z += w * p.depth;
        tint += w * static_cast<float>(std::max({vert.r, vert.g, vert.b}));
        weight += w;
    }
    if (mounted)
    {
        if (vertices.size() != kQuadVertices || foot.depth <= 0.0F)
        {
            return {};
        }
        foot.x /= foot.depth;
        foot.y /= foot.depth;
    }

    if (kind == FixtureKind::Post)
    {
        return {.pose = {.foot = foot}};
    }
    if (weight <= 0.0F)
    {
        return {};
    }
    const ProjectedPoint source{x / weight + ox, y / weight + oy, mounted ? weight : z / weight};
    const bool small = kind == FixtureKind::Wick || kind == FixtureKind::Shard || candle;
    float radius = small ? 46.0F : (lantern ? 122.0F : 64.0F);
    // Two flame heights from the logs. Measure the actual size here so
    // a restored frame needs only its projected lamp and radius.
    if (campfire)
    {
        const float h = LampHeightPx(source, foot, page.projection_cx, page.projection_cy,
                                     page.projection_focal);
        if (h >= 4.0F && h <= static_cast<float>(kWideBaseHeight / 2))
        {
            radius = h * 4.0F;
        }
    }
    return {{source, foot, radius},
            std::min(1.0F, tint / (weight * static_cast<float>(kNeutralTint)))};
}

// Texture selection happens before the mask shader. Only a primitive wholly
// inside an authored glass cell may inherit the material's normal sampling.
bool IsGlassCell(const GPUVertex& v, const FieldEnvironment& field) noexcept
{
    constexpr auto kGlass = SceneRuleFlagGlassFacet | SceneRuleFlagRequireSemi;
    const auto rules = std::span{field.emitter_rules}.first(
        std::min<std::size_t>(field.emitter_rule_count, SCENE_MAX_EMITTER_RULES));
    return std::ranges::any_of(rules,
                               [&](const SceneEmitterRule& rule)
                               {
                                   const auto& uv = rule.uv_rect;
                                   return (rule.match[2] & kGlass) == kGlass &&
                                          rule.match[0] == static_cast<int>(v.tpage & kTpageMask) &&
                                          rule.match[1] == v.clut && v.u_min >= uv[0] &&
                                          v.v_min >= uv[1] && v.u_max <= uv[2] && v.v_max <= uv[3];
                               });
}

} // namespace

std::uint8_t RaisedEffectTag(const GPUContext& gpu, const GPUVertex& v) noexcept
{
    if (gpu.present.light_controls.diorama_details && (v.tpage & kTpageNoTextureBit) == 0U &&
        IsMainDisplayScissor(gpu.batch.scissor))
    {
        const auto& page = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)];
        if (page.light && !IsBattleRegion(page.environment.region) &&
            IsGlassCell(v, page.environment))
        {
            return kLightGlassAlpha;
        }
    }
    // A fire is two crossing additive cells. The battle effect atlas reuses
    // this page, so its highlights must keep their spell treatment.
    constexpr auto kFirePage = 0x3BU;
    constexpr auto kFireClut = 0x78CFU;
    if (v.clut == kFireClut && (v.tpage & kTpageMask) == kFirePage &&
        HasModernWorldLights(gpu.present.light_controls) &&
        gpu.present.LightMode() != RadianceLightMode::Off && v.v_min == 80 && v.v_max == 111 &&
        v.u_min >= 0 && v.u_max <= 255 && v.u_min % 32 == 0 && v.u_max - v.u_min == 31 &&
        IsMainDisplayScissor(gpu.batch.scissor))
    {
        const auto page = DisplayPageIndex(gpu.batch.scissor.y);
        if (!IsBattleRegion(gpu.present.pages[page].environment.region))
        {
            return kLightFlameAlpha;
        }
    }
    return kSemiAlpha + 1U;
}

bool IsLantern(const GPUVertex& v) noexcept
{
    if (LampPanel(v) != FixtureKind::None)
    {
        return true;
    }
    const auto& gpu = ActiveGPU();
    if (!HasModernWorldLights(gpu.present.light_controls) ||
        !IsMainDisplayScissor(gpu.batch.scissor))
    {
        return false;
    }
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    return WallFixture(v, gpu.present.pages[page].environment.light_atlas) != FixtureKind::None;
}

bool IsProjectedLightMesh(const GPUContext& gpu, const GPUVertex& v) noexcept
{
    // A rotating face can cross the size limit for a fullscreen wash. Only
    // a known material on measured geometry can claim the larger footprint.
    if (!(v.projected.depth > 0.0F) || !IsMainDisplayScissor(gpu.batch.scissor) ||
        !HasModernWorldLights(gpu.present.light_controls))
    {
        return false;
    }
    const auto& page = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)];
    return page.projection_valid && page.light &&
           IdentifyFixture(v, page.environment, false) == FixtureKind::Seal;
}

FixturePose SampleFixture(const DisplayPageState& page, const FieldMotion& frame,
                          const FixtureMotion& binding) noexcept
{
    if (binding.count == 0U || binding.draw_tick != frame.draw_tick)
    {
        return {};
    }
    if (frame.target_is_midpoint)
    {
        return binding.midpoint;
    }
    const auto& frac = frame.fractional;
    const auto first = static_cast<std::size_t>(binding.first_vertex);
    if (!frac.valid || first + binding.count > frac.scratch_vertices.size())
    {
        return {};
    }
    const auto corners = std::span{frac.scratch_vertices}.subspan(first, binding.count);
    return MeasureFixture(page, binding, corners, 1.0F).pose;
}

static void RecordFieldCaster(GPUContext& gpu, std::span<const GPUVertex> vertices) noexcept
{
    const auto& frame = gpu.motion_state.motion;
    const auto& owner = frame.owner;
    const auto index = DisplayPageIndex(gpu.batch.scissor.y);
    auto& page = gpu.present.pages[index];
    if (IsBattleRegion(page.environment.region) || page.caster_count > page.casters.size())
    {
        return;
    }
    auto records = std::span{page.casters}.first(page.caster_count);
    auto found = std::ranges::find(records, owner.name, &FieldCaster::owner);
    if (found == records.end())
    {
        const auto& v = vertices.front();
        const float z = -v.projected.depth;
        if (owner.name == 0U || z <= 1.0F || records.size() == page.casters.size())
        {
            // A partial roster would drop shadows. Use the mask search for this page.
            page.caster_count = page.casters.size() + 1U;
            return;
        }
        const auto x = static_cast<float>(gpu.draw_offset_x + owner.anchor_x) + owner.sub_x;
        const auto y = static_cast<float>(gpu.draw_offset_y + owner.anchor_y -
                                          static_cast<int>(index) * (kWideBaseHeight / 2)) +
                       owner.sub_y;
        auto& caster = page.casters[page.caster_count++];
        caster = {.owner = owner.name, .foot = {x, y, z}};
        const auto first = gpu.batch.vertex_count;
        if (frame.rendering && frame.vertices.size() > first)
        {
            const auto& mid = frame.vertices[first].projected;
            caster.dx = x - v.projected.x;
            caster.dy = y - v.projected.y;
            caster.midpoint = {caster.dx + 0.5F * mid.x, caster.dy + 0.5F * mid.y, -mid.depth};
            caster.draw_tick = frame.draw_tick;
            caster.first_vertex = frame.fractional.vertices.size() + first;
        }
        records = std::span{page.casters}.first(page.caster_count);
        found = records.end() - 1;
    }
    // Foot rows alone cannot distinguish adjacent party members walking
    // abreast. Keep the span of the cells belonging to this owner.
    for (const auto& v : vertices)
    {
        const auto width = static_cast<std::uint16_t>(std::abs(v.x - owner.anchor_x));
        const auto height = static_cast<std::uint16_t>(std::max(0, owner.anchor_y - v.y));
        found->half_width = std::max(found->half_width, width);
        found->height = std::max(found->height, height);
    }
}

void RecordLightGeometry(GPUContext& gpu, std::span<const GPUVertex> verts, bool textured,
                         bool semi) noexcept
{
    if (verts.empty() || verts.front().a == 0U || !IsMainDisplayScissor(gpu.batch.scissor))
    {
        return;
    }
    const auto& present = gpu.present;
    const bool shadows = present.light_controls.modern_shadows && present.soft_shadows != 0;
    if (shadows && gpu.motion_state.motion.owner.anchored)
    {
        RecordFieldCaster(gpu, verts);
    }
    if (!textured || (!shadows && !HasModernWorldLights(present.light_controls)))
    {
        return;
    }
    const auto& v = verts.front();
    const bool raised = v.a == kLightRaisedAlpha &&
                        (v.clut == kFlameClut || v.clut == kBeaconClut || v.clut == kEnamelClut);
    if (semi || v.a == kLightLampAlpha || raised || (v.a == kOpaqueAlpha && v.clut == kEnamelClut))
    {
        QueueFixture(gpu, verts, v.a == kLightLampAlpha);
    }
}

static ProjectedPoint CasterFoot(const FieldCaster& caster, const FieldMotion& frame,
                                 bool interpolated)
{
    if (!interpolated || frame.draw_tick != caster.draw_tick || caster.midpoint.depth <= 1.0F)
    {
        return caster.foot;
    }
    if (frame.target_is_midpoint)
    {
        return caster.midpoint;
    }
    const auto& frac = frame.fractional;
    if (!frac.valid || caster.first_vertex >= frac.scratch_vertices.size())
    {
        return caster.foot;
    }
    const auto& p = frac.scratch_vertices[caster.first_vertex].projected;
    return p.depth < -1.0F ? ProjectedPoint{p.x + caster.dx, p.y + caster.dy, -p.depth}
                           : caster.foot;
}

void SetFieldCasters(LightAoModUbo& out, const GPUContext& gpu, const LightView& view,
                     const FieldEnvironment& field) noexcept
{
    const auto& page = gpu.present.pages[DisplayPageIndex(static_cast<int>(view.ubo.tex_h))];
    if (field.region == SceneMap || IsBattleRegion(field.region) || page.caster_count == 0U ||
        page.caster_count > page.casters.size())
    {
        return;
    }
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    for (std::size_t i = 0; i < page.caster_count; ++i)
    {
        const auto& caster = page.casters[i];
        const auto foot = CasterFoot(caster, gpu.motion_state.motion, view.interpolated);
        const auto pos = ProjectScreenToLightView(foot.x, foot.y, margin, view.ubo);
        // Sixteen bits of half-width plus eight of height fit exactly in a
        // float. The source mask itself stores at most 141 rows above the feet.
        constexpr int kRadix = FieldCaster::kExtentRadix;
        const auto bounds = caster.half_width * kRadix + std::min<int>(caster.height, kRadix - 1);
        out.casters[i] = {pos.x, pos.y, foot.depth, static_cast<float>(bounds)};
    }
    const auto& axis = field.camera.world_from_view[2];
    const float magnitude = std::hypot(axis[0], axis[1], axis[2]);
    // The field's fixed-point camera is orthonormal up to rounding. Painted
    // backdrops and older snapshots supply no reliable ground normal.
    if (magnitude > 0.99F && magnitude < 1.01F)
    {
        out.ground_axis_count = {axis[0] / magnitude, axis[1] / magnitude, axis[2] / magnitude,
                                 static_cast<float>(page.caster_count)};
    }
}

// Ground spread follows the measured mount in camera space. Screen distance
// alone shortens the shaft as the camera tilts toward the floor.
std::array<float, kVec4Count> ProjectLampFoot(const DisplayPageState& page,
                                              std::uint32_t post_owner, ProjectedPoint foot,
                                              const LightView& view, int margin,
                                              RenderDynamicLight& light)
{
    // Wall wicks can lack a separate floor anchor. Scale their direct range
    // even when there is no support plane for a reflected pool.
    const float native_radius = light.radius;
    light.radius *= view.reach;
    if (post_owner != 0U)
    {
        const auto posts = std::span{page.posts}.first(page.post_count);
        const auto post = std::ranges::find(posts, post_owner, &DisplayPageState::LampPost::id);
        if (post != posts.end())
        {
            foot = post->foot;
            if (view.interpolated)
            {
                const auto pose =
                    SampleFixture(page, ActiveGPU().motion_state.motion, post->motion);
                if (pose.foot.depth > 0.0F)
                {
                    foot = pose.foot;
                }
            }
        }
    }
    if (!(foot.depth > 0.0F) || !(light.view_z > 0.0F))
    {
        return {};
    }
    const auto xy = ProjectScreenToLightView(foot.x, foot.y, margin, view.ubo);
    const auto& camera = view.lights.view;
    const float height = LampHeightPx({light.x, light.y, light.view_z}, {xy.x, xy.y, foot.depth},
                                      camera[0], camera[1], camera[2]);
    if (!(height >= 4.0F && height <= view.ubo.dst_h))
    {
        return {};
    }
    constexpr std::uint32_t kGlassAmber = 0xFF801CU; // wickLight glass tint in bof3_light_sources.
    // A broad fire can sit low in its hearth. Both the height and the spread of
    // the source constrain the pool of light on the supporting plane.
    const float spread = std::max(height * 0.72F, native_radius * 0.4F);
    const float radius = std::clamp(spread * view.reach, 4.0F, 80.0F);
    light.radius = std::max(light.radius, std::sqrt(height * height + radius * radius));
    if (light.color_rgb == kWarmFixture)
    {
        light.color_rgb = kGlassAmber;
    }
    return {xy.x, xy.y, foot.depth, radius};
}

void QueueFixture(GPUContext& gpu, std::span<const GPUVertex> vertices, bool wick) noexcept
{
    auto& batch = gpu.batch;
    if (vertices.empty() || vertices.front().a == 0U ||
        gpu.present.LightMode() == RadianceLightMode::Off || !IsMainDisplayScissor(batch.scissor))
    {
        return;
    }
    const auto page = DisplayPageIndex(batch.scissor.y);
    const auto& v = vertices.front();
    const auto& env = gpu.present.pages[page].environment;
    auto kind = IdentifyFixture(v, env, wick);
    // Campfires and raised torches have identical texture cells.
    if (kind == FixtureKind::Brazier && env.region == SceneCamp)
    {
        kind = FixtureKind::Campfire;
    }
    if (kind == FixtureKind::None)
    {
        return;
    }
    if (UsesLampPalette(kind))
    {
        if (!LampNeedsMaterial(gpu) && !NativeLampIsLit(gpu, v, kind))
        {
            return;
        }
        // A 2D capture has no glass volume. Keep its original point wick.
        if (kind == FixtureKind::Cage && (env.light_atlas != SceneAtlasWhelp ||
                                          !HasModernWorldLights(gpu.present.light_controls) ||
                                          !gpu.present.pages[page].projection_valid))
        {
            kind = FixtureKind::Wick;
        }
    }
    constexpr std::uint32_t kFixtureId = 0xC0000000U;
    constexpr int kPageHeight = kWideBaseHeight / 2;
    constexpr unsigned kOwnerShift = 32U;
    const auto owner =
        static_cast<std::uint32_t>(gpu.motion_state.motion.owner.name >> kOwnerShift);
    const auto id = owner != 0U ? owner | kFixtureId : 0U;
    const auto& frame = gpu.motion_state.motion;
    const auto& display = gpu.present.pages[page];
    FixtureMotion binding{.draw_tick = frame.draw_tick,
                          .kind = kind,
                          .sprite_depth = frame.owner.anchored ? 0.0F : frame.pending_sprite_depth,
                          .offset_x = gpu.draw_offset_x,
                          .offset_y = gpu.draw_offset_y - static_cast<int>(page) * kPageHeight};
    const auto sample = MeasureFixture(display, binding, vertices, 1.0F);
    const auto& foot = sample.pose.foot;
    if (frame.rendering && frame.vertices.size() >= batch.vertex_count + vertices.size())
    {
        const auto mid = std::span{frame.vertices}.subspan(batch.vertex_count, vertices.size());
        binding.midpoint = MeasureFixture(display, binding, mid, 0.5F).pose;
        binding.first_vertex =
            static_cast<std::uint32_t>(frame.fractional.vertices.size() + batch.vertex_count);
        binding.count = static_cast<std::uint16_t>(vertices.size());
    }
    if (kind == FixtureKind::Post)
    {
        // The small glass and its post can arrive in either order, in separate draws.
        // Match their object identity on this display page, never a nearby sprite.
        auto& dst = gpu.present.pages[page];
        auto posts = std::span{dst.posts}.first(dst.post_count);
        if (owner != 0U && foot.depth > 0.0F && dst.post_count < dst.posts.size() &&
            std::ranges::find(posts, owner, &DisplayPageState::LampPost::id) == posts.end())
        {
            dst.posts[dst.post_count++] = {owner, foot, binding};
        }
        return;
    }
    if (sample.energy == 0.0F)
    {
        return;
    }
    // Discard the lab's guard-band pylons before they can exhaust the page
    // budget and displace the reactor directly beneath the party.
    if (env.light_atlas == SceneAtlasSanctuary)
    {
        const auto& source = sample.pose.source;
        const float margin = static_cast<float>((WideLogicalWidth() - kWideBaseWidth) / 2);
        if (source.x < -margin || source.x >= kWideBaseWidth + margin || source.y < 0 ||
            source.y >= kPageHeight)
        {
            return;
        }
    }
    constexpr std::uint32_t kViolet = 0xC5A3FFU;
    constexpr std::uint32_t kTeal = 0x33E8FFU;
    const bool street = kind == FixtureKind::Wick &&
                        std::array<int, 4>{v.u_min, v.v_min, v.u_max, v.v_max} == kStreetWick;
    const bool crystal = kind == FixtureKind::Chrysm || kind == FixtureKind::Shard;
    const bool lantern = kind == FixtureKind::Lantern;
    const bool beacon = kind == FixtureKind::Beacon || lantern;
    const bool candle = kind == FixtureKind::Sconce || kind == FixtureKind::SplitSconce;
    const bool soft = (beacon && !lantern) || candle;
    constexpr float kCrystalGain = 0.88F;
    constexpr float kCandleGain = 0.76F;
    constexpr float kFireGain = 1.25F;
    float gain = crystal ? kCrystalGain : (soft ? kCandleGain : kFireGain);
    auto color = crystal ? kViolet : (beacon ? kTeal : kWarmFixture);
    if (kind == FixtureKind::Cage)
    {
        constexpr std::uint32_t kAmberGlass = 0xFFA449U;
        color = kAmberGlass;
    }
    else if (kind == FixtureKind::Seal)
    {
        constexpr std::uint32_t kTurquoise = 0x4FFFE6U;
        constexpr float kSealGain = 0.94F;
        color = kTurquoise;
        gain = kSealGain;
    }
    else if (lantern)
    {
        // One 16px cell per bank, in lamp, vessel, pylon, terminal order.
        struct Glass
        {
            std::uint32_t tint;
            float gain;
        };

        constexpr std::array glass{Glass{0xFF932BU, 1.28F}, Glass{0xAC5BFFU, 1.8F},
                                   Glass{0x22DFFFU, 1.55F}, Glass{0x60BBCDU, 0.48F}};
        const auto& pane = glass[static_cast<std::size_t>(v.u_min) / 16U];
        color = pane.tint;
        gain = pane.gain;
    }
    else if (kind == FixtureKind::Chrysm && env.light_atlas == SceneAtlasSanctuary)
    {
        constexpr float kCoreGain = 1.2F;
        color = kTeal;
        gain = kCoreGain;
    }
    batch.fixtures.push_back({
        .id = id,
        .first_index = static_cast<std::uint32_t>(batch.index_count),
        .x = sample.pose.source.x,
        .y = sample.pose.source.y,
        .view_z = sample.pose.source.depth,
        .radius = sample.pose.radius,
        .strength = sample.energy * gain,
        .color = color,
        .native_color = color,
        .foot = foot,
        .post_owner = street ? owner : 0U,
        .motion = binding,
    });
}

void CollectFixtures(GPUContext& gpu, std::span<const RenderVRAMLightRule> rules) noexcept
{
    auto& batch = gpu.batch;
    auto& page = gpu.present.pages[DisplayPageIndex(batch.scissor.y)];
    auto runs = batch.ActiveTexRuns();
    for (const auto& source : batch.fixtures)
    {
        // A replacement owns its texels before VRAM rules, just as in light_mask.
        if (const auto* mask = FixtureMask(runs, source.first_index))
        {
            if (source.first_index < batch.index_count)
            {
                auto tinted = source;
                const auto& vertex = batch.vertices[batch.indices[source.first_index]];
                if (ApplyFixtureEmission(tinted, vertex, *mask))
                {
                    AddFixture(page.fixtures, tinted);
                }
            }
            continue;
        }
        // A whole-cell rule owns its light, even when it asks for darkness.
        // Partial UV edits and brightness tests apply only to individual texels.
        if (!rules.empty() && source.first_index < batch.index_count)
        {
            const auto& v = batch.vertices[batch.indices[source.first_index]];
            const bool battle = IsBattleRegion(page.environment.region);
            const auto match = std::ranges::find_if(
                rules,
                [&](const RenderVRAMLightRule& rule)
                {
                    return rule.page == (v.tpage & kTpageMask) &&
                           (rule.clut < 0 || rule.clut == v.clut) && !(rule.field_only && battle) &&
                           !(rule.battle_only && !battle) && rule.threshold <= 0.0F &&
                           rule.u0 <= v.u_min && rule.u1 >= v.u_max && rule.v0 <= v.v_min &&
                           rule.v1 >= v.v_max;
                });
            if (match != rules.end())
            {
                if (match->gain > 0.0F && match->color_rgb != 0U)
                {
                    auto tinted = source;
                    tinted.color = match->color_rgb;
                    tinted.strength *= match->gain;
                    AddFixture(page.fixtures, tinted);
                }
                continue;
            }
        }
        const auto kind = source.motion.kind;
        if (UsesLampPalette(kind) && LampNeedsMaterial(gpu) &&
            (source.first_index >= batch.index_count ||
             !NativeLampIsLit(gpu, batch.vertices[batch.indices[source.first_index]], kind)))
        {
            continue;
        }
        AddFixture(page.fixtures, source);
    }
    batch.fixtures.clear();
}

} // namespace platform::gfx::detail
