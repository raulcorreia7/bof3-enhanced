#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/psyq/precision.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/math.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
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

void SetVertexColor(GPUVertex& v, std::uint32_t word, bool shade_tex, bool is_semi)
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    if (shade_tex)
    {
        v.r = static_cast<std::uint8_t>(word);
        v.g = static_cast<std::uint8_t>(word >> kShiftG);
        v.b = static_cast<std::uint8_t>(word >> kShiftB);
    }
    else
    {
        v.r = v.g = v.b = kNeutralTint;
    }
    v.a = is_semi ? kSemiAlpha : kOpaqueAlpha;
}

struct PolygonFlags
{
    bool textured = false;
    bool gouraud = false;
    bool semi = false;
    bool quad = false;
    bool shade = false;
};

void DecodeVertexUv(GPUVertex& v, std::uint32_t uv, std::size_t index, std::uint16_t& clut,
                    std::uint16_t& tpage)
{
    v.u = static_cast<std::int16_t>(uv & kByteMask);
    v.v = static_cast<std::int16_t>((uv >> kByteShift) & kByteMask);
    if (index == 0)
    {
        clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    else if (index == 1)
    {
        tpage = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
}

int ParsePolygonVertices(const GPUPacketWord* packets, int max_len, const PolygonFlags& flags,
                         std::size_t n_verts, std::array<GPUVertex, kQuadVertices>& verts,
                         std::array<const void*, kQuadVertices>& xy_addrs, std::uint16_t& clut,
                         std::uint16_t& tpage)
{
    auto color_word = static_cast<std::uint32_t>(packets[0]);
    int at = 1;
    for (std::size_t i = 0; i < n_verts && at < max_len; ++i)
    {
        SetVertexColor(verts[i], color_word, flags.shade, flags.semi);
        xy_addrs[i] = &packets[at];
        const auto xy = static_cast<std::uint32_t>(packets[at++]);
        verts[i].x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        verts[i].y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        if (flags.textured && at < max_len)
        {
            DecodeVertexUv(verts[i], static_cast<std::uint32_t>(packets[at++]), i, clut, tpage);
        }
        if (flags.gouraud && i + 1 < n_verts && at < max_len)
        {
            color_word = static_cast<std::uint32_t>(packets[at++]);
        }
    }
    return at;
}

constexpr int kMaxCellSize = 32;
constexpr int kCellUnit = 8;
constexpr int kMaxProjectedUnit = 15;
constexpr std::int16_t kUvWrapHalf = 128;
constexpr std::int16_t kUvWrapPeriod = 256;

// Area_DrawObjectSprite uses 8, 16, 24 or 32 texels per cell axis. Up to
// 1.875x the trailing UV is exclusive. Larger projections clip the last UV.
bool IsUnclippedCell(int pixels, int texels) noexcept
{
    return pixels > 0 && texels > 0 && texels <= kMaxCellSize && texels % kCellUnit == 0 &&
           pixels * kCellUnit <= texels * kMaxProjectedUnit;
}

bool MayWrapAxisUv(std::int16_t first, std::int16_t low, std::int16_t high) noexcept
{
    // An increasing range is an atlas strip even if projected onto a tiny quad.
    // Inferno's 64 -> 255 covers 191 flame rows. Wrapping to 320 -> 255 instead
    // samples the unrelated top of the atlas. Mirrored sprite cells are the
    // exception: up to 32 texels, with an exclusive -1 encoded as 255.
    const bool mirrored_cell = high == static_cast<std::int16_t>(kByteMask) && low < kMaxCellSize;
    return high - low > kUvWrapHalf && (first != low || mirrored_cell);
}

void UnwrapAxisUv(std::array<GPUVertex, kQuadVertices>& verts, std::size_t n_verts,
                  std::int16_t GPUVertex::* uv_member, std::int16_t GPUVertex::* pos_member,
                  std::int16_t& uv_min, std::int16_t& uv_max)
{
    if (!MayWrapAxisUv(verts[0].*uv_member, uv_min, uv_max))
    {
        // Reversed geometry can put the exclusive end at vertex zero. A
        // 248..256 cell then arrives as 0..248, just like a long FX strip.
        // Only accept descending, rectangular cells on an unwindowed page.
        if (uv_min != 0 || uv_max < kUvWrapPeriod - kMaxCellSize || n_verts != kQuadVertices ||
            ActiveGPU().cur_twin != kDefaultTwin ||
            !HasModernWorldLights(ActiveGPU().present.light_controls))
        {
            return;
        }
        const bool horizontal = pos_member == &GPUVertex::x;
        const auto& across = verts[horizontal ? 1U : 2U];
        const auto& other = verts[horizontal ? 2U : 1U];
        const auto& first = verts.front();
        const int other_uv = std::abs(horizontal ? first.v - other.v : first.u - other.u);
        const int other_pos = std::abs(horizontal ? first.y - other.y : first.x - other.x);
        if (first.*uv_member != 0 || across.*uv_member != uv_max || other.*uv_member != 0 ||
            verts.back().*uv_member != uv_max || first.*pos_member != other.*pos_member ||
            across.*pos_member != verts.back().*pos_member ||
            !IsUnclippedCell(first.*pos_member - across.*pos_member, kUvWrapPeriod - uv_max) ||
            !IsUnclippedCell(other_pos, std::min(other_uv, kUvWrapPeriod - other_uv)))
        {
            return;
        }
    }
    std::int16_t pos_min = verts[0].*pos_member;
    std::int16_t pos_max = verts[0].*pos_member;
    std::int16_t wrap_min = kUvWrapPeriod * 2;
    std::int16_t wrap_max = 0;
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        pos_min = std::min(pos_min, verts[i].*pos_member);
        pos_max = std::max(pos_max, verts[i].*pos_member);
        const std::int16_t raw = verts[i].*uv_member;
        const auto unwrapped =
            static_cast<std::int16_t>(raw < kUvWrapHalf ? raw + kUvWrapPeriod : raw);
        wrap_min = std::min(wrap_min, unwrapped);
        wrap_max = std::max(wrap_max, unwrapped);
    }
    const int raw_span = uv_max - uv_min;
    const int wrap_span = wrap_max - wrap_min;
    const int pos_span = pos_max - pos_min;
    if (wrap_span == 1 && pos_span > 2)
    {
        return;
    }
    const bool accept_wrap =
        wrap_span < raw_span && (wrap_span <= kUvWrapHalf ||
                                 std::abs(wrap_span - pos_span) < std::abs(raw_span - pos_span));
    if (!accept_wrap)
    {
        return;
    }
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        if (verts[i].*uv_member < kUvWrapHalf)
        {
            verts[i].*uv_member = static_cast<std::int16_t>(verts[i].*uv_member + kUvWrapPeriod);
        }
    }
    uv_min = wrap_min;
    uv_max = wrap_max;
}

std::uint16_t PackPolygonTpage(const PolygonFlags& flags, std::uint16_t tpage) noexcept
{
    auto packed = static_cast<std::uint16_t>(
        flags.textured
            ? ((tpage & kTpageMask) | kTpagePolygonBit)
            : ((ActiveGPU().cur_tpage & kTpageMask) | kTpageNoTextureBit | kTpagePolygonBit));
    if (flags.shade && (flags.gouraud || flags.textured))
    {
        packed = static_cast<std::uint16_t>(packed | kTpageCanDitherBit);
        if (ActiveGPU().dither_flag)
        {
            packed = static_cast<std::uint16_t>(packed | kTpageDitherBit);
        }
    }
    return packed;
}

enum class ProjectedCellKind : std::uint8_t
{
    None = 0U,
    Unclipped,
    Clipped,
};

ProjectedCellKind ProjectedCellAxis(int pixels, int texels) noexcept
{
    if (IsUnclippedCell(pixels, texels))
    {
        return ProjectedCellKind::Unclipped;
    }
    const int clipped_cell = texels + 1;
    if (texels > 0 && clipped_cell <= kMaxCellSize && clipped_cell % kCellUnit == 0 &&
        pixels * kCellUnit > clipped_cell * kMaxProjectedUnit)
    {
        return ProjectedCellKind::Clipped;
    }
    return ProjectedCellKind::None;
}

bool IsPanelOrWick(const GPUVertex& v) noexcept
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
        return false;
    }
    const std::array<int, 4> bounds{v.u_min, v.v_min, v.u_max, v.v_max};
    if (page == kFlamePage)
    {
        // The small street lamp has one front wick. Its adjacent side and
        // metal cap must not reserve additional shadow slots.
        return v.clut == kFlameClut &&
               (bounds == kFlameFront || bounds == kFlameSide || bounds == kStreetWick);
    }
    if (v.clut == kPlatformClut)
    {
        return bounds == kPlatformLeft || bounds == kPlatformRight;
    }
    return v.clut == kLampClut && (bounds == kLeft || bounds == kRight);
}

// A field fire and the furnace share a row of eight animated cells.
// Manor candles occupy only the wick in an otherwise opaque wall panel.
FixtureKind WallFixture(const GPUVertex& v, std::uint16_t atlas) noexcept
{
    constexpr auto kHearthClut = 0x78C2U;
    constexpr auto kManorPage = 0x99U;
    constexpr auto kSconceClut = 0x7A40U;
    const auto page = v.tpage & kTpageMask;
    if (atlas == SceneAtlasHearth && page == kFlamePage && v.clut == kHearthClut && v.u_min >= 0 &&
        v.u_max <= 255 && v.u_min % 32 == 0 && v.u_max - v.u_min == 31 && v.v_min == 64 &&
        v.v_max == 79)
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

FixtureMount WickPosition(FixtureKind kind, const GPUVertex& v) noexcept
{
    if (kind == FixtureKind::SplitSconce)
    {
        const float u = (v.u_min == 80 || v.u_min == 160) ? 1.0F : 0.0F;
        const float wick = v.v_min == 168 ? 174.5F : 159.5F;
        return {u, (wick - static_cast<float>(v.v_min)) / static_cast<float>(v.v_max - v.v_min)};
    }
    constexpr float kFixtureCenterAcross = 0.5F;
    constexpr int kWyndiaCandleVMin = 232;
    constexpr float kWyndiaCandleWickDown = 0.196F;
    constexpr float kManorSconceWickDown = 0.277F;
    constexpr float kDefaultFixtureWickDown = 0.62F;
    if (kind == FixtureKind::Sconce)
    {
        const float down =
            v.v_min == kWyndiaCandleVMin ? kWyndiaCandleWickDown : kManorSconceWickDown;
        return {kFixtureCenterAcross, down};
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
    constexpr auto kPropClut = 0x7B00U;
    if (wick)
    {
        if (const auto wall = WallFixture(v, env.light_atlas); wall != FixtureKind::None)
        {
            return wall;
        }
        return v.clut == kFlameClut ? FixtureKind::Wick : FixtureKind::Lamp;
    }
    const auto page = v.tpage & kTpageMask;
    using Bounds = std::array<int, 4>;
    const Bounds bounds{v.u_min, v.v_min, v.u_max, v.v_max};
    if (env.light_atlas == SceneAtlasWyndia && v.a == kSemiAlpha && page == kPropPage &&
        v.clut == kPropClut && bounds == Bounds{128, 232, 143, 255})
    {
        return FixtureKind::Sconce;
    }
    // The solid shell also emits, but the two intersecting planes alone
    // give a stable point at the centre of the Plant's crystal.
    constexpr auto kPlantPage = 0xB5U;
    constexpr auto kPlantClut = 0x79C0U;
    if (env.light_atlas == SceneAtlasPlant && v.a == kSemiAlpha + 1U && page == kPlantPage &&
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
    if ((env.flags & SceneEnvFlagChrysm) != 0U && v.a == kSemiAlpha + 1U)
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

// The same 8-bit panel geometry is reused for timber, lit pillars and unlit
// pillars. Test the actual indexed glass, never just the palette or UV range.
// Unknown or GPU-written tiles retain per-pixel mask lighting only.
bool PanelIsLit(const GPUContext& gpu, const GPUVertex& v) noexcept
{
    constexpr int kPanelPageX = 5 * 64;
    constexpr int kPanelPageY = 256;
    constexpr int kWordsPerPanel = 8;
    constexpr int kGlassHeight = 16;
    constexpr int kPaletteSize = 256;
    constexpr unsigned kClutShiftY = 6U;
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    constexpr unsigned kMinLitSamples = 3U;
    const auto& targets = gpu.targets;
    const SDL_Rect glass{kPanelPageX + v.u_min / 2, kPanelPageY + v.v_min, kWordsPerPanel,
                         kGlassHeight};
    const SDL_Rect palette{0, v.clut >> kClutShiftY, kPaletteSize, 1};
    if (targets.rgb24_shadow.size() != kVRAMPixels ||
        !AreTileBitsSet(targets.shadow_valid_tiles, glass) ||
        !AreTileBitsSet(targets.shadow_valid_tiles, palette))
    {
        return false;
    }
    const auto* words = targets.rgb24_shadow.data();
    const auto* colors = words + palette.y * kVRAMWidth;
    unsigned lit = 0U;
    for (int y = 1; y < glass.h; y += 2)
    {
        const auto* row = words + (glass.y + y) * kVRAMWidth + glass.x;
        for (int x = 0; x < glass.w; ++x)
        {
            const auto color = colors[row[x] & kByteMask];
            const int red = color & kChannel5Max;
            const int green = (color >> kGreenShift) & kChannel5Max;
            const int blue = (color >> kBlueShift) & kChannel5Max;
            if (((red >= 23 && green >= 12 && red - blue >= 8) ||
                 std::min({red, green, blue}) >= 27) &&
                ++lit >= kMinLitSamples)
            {
                return true;
            }
        }
    }
    return false;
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
    {
        const auto texel =
            ((static_cast<unsigned>(coordinate) & window) | (window >> kHalfWordShift)) & kByteMask;
        return std::clamp(static_cast<int>(texel) - origin, 0, extent - 1);
    };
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

// Use the exact corners that carry the mask's depth. Midpoint XY is in
// half pixels, but projection depth stays in camera units at every rate.
MeasuredFixture MeasureFixture(const DisplayPageState& page, const FixtureMotion& binding,
                               std::span<const GPUVertex> vertices, float units) noexcept
{
    const auto kind = binding.kind;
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
    const auto mount = campfire ? FixtureMount{0.5F, 0.5F} : WickPosition(kind, v);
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

} // namespace

std::uint8_t RaisedEffectTag(const GPUContext& gpu, const GPUVertex& v) noexcept
{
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
    if (IsPanelOrWick(v))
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
    if (kind == FixtureKind::None ||
        (kind == FixtureKind::Lamp && (!IsPanelOrWick(v) || !PanelIsLit(gpu, v))))
    {
        return;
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
    if (sample.energy == 0.0F || batch.fixtures.count == batch.fixtures.lights.size())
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
    constexpr float kCrystalGain = 1.05F;
    constexpr float kCandleGain = 0.76F;
    constexpr float kFireGain = 1.25F;
    float gain = crystal ? kCrystalGain : (soft ? kCandleGain : kFireGain);
    auto color = crystal ? kViolet : (beacon ? kTeal : kWarmFixture);
    if (lantern)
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
    batch.fixtures.lights[batch.fixtures.count++] = {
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
    };
}

void CollectFixtures(GPUContext& gpu, std::span<const RenderVRAMLightRule> rules) noexcept
{
    auto& batch = gpu.batch;
    auto& page = gpu.present.pages[DisplayPageIndex(batch.scissor.y)];
    const auto runs = batch.ActiveTexRuns();
    for (const auto& source : std::span{batch.fixtures.lights}.first(batch.fixtures.count))
    {
        // A replacement owns its texels before VRAM rules, just as in light_mask.
        const auto mask =
            std::ranges::find_if(runs,
                                 [&](const BatchTexRun& run)
                                 {
                                     return !run.emission.empty() &&
                                            source.first_index >= run.first_index &&
                                            source.first_index - run.first_index < run.index_count;
                                 });
        if (mask != runs.end())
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
        AddFixture(page.fixtures, source);
    }
    batch.fixtures.count = 0U;
}

std::uint16_t SpriteQuadFlags(const std::array<GPUVertex, kQuadVertices>& verts,
                              std::uint16_t tpage) noexcept
{
    const auto& [tl, tr, bl, br] = verts;
    const int dx = tr.x - tl.x;
    const int du = tr.u - tl.u;
    // Bottom-first packets retain top-to-bottom UV orientation when
    // both axes descend. The exclusive bottom row is still outside the cell.
    const bool bottom_first =
        bl.y < tl.y && bl.v < tl.v && HasModernWorldLights(ActiveGPU().present.light_controls);
    const int dy = bottom_first ? tl.y - bl.y : bl.y - tl.y;
    const int dv = bottom_first ? tl.v - bl.v : bl.v - tl.v;
    if (tl.x != bl.x || tr.x != br.x || tl.y != tr.y || bl.y != br.y || tl.u != bl.u ||
        tr.u != br.u || tl.v != tr.v || bl.v != br.v || dx == 0 || dy <= 0)
    {
        return 0;
    }
    // Projected paletted cells keep their atlas bounds as the camera moves.
    constexpr std::uint16_t kDirectColor = 0x100U;
    const bool one_to_one = std::abs(dx) == std::abs(du) && dy == dv;
    bool clipped = false;
    if (!one_to_one)
    {
        if ((tpage & kDirectColor) != 0U)
        {
            return 0;
        }
        const ProjectedCellKind kind_u = ProjectedCellAxis(std::abs(dx), std::abs(du));
        const ProjectedCellKind kind_v = ProjectedCellAxis(dy, dv);
        if (kind_u == ProjectedCellKind::None || kind_v == ProjectedCellKind::None ||
            kind_u != kind_v)
        {
            return 0;
        }
        clipped = kind_u == ProjectedCellKind::Clipped;
    }
    return static_cast<std::uint16_t>(kTpageSpriteQuadBit |
                                      ((dx > 0) != (du > 0) ? kTpageSpriteQuadFlipUBit : 0U) |
                                      (clipped ? kTpageSpriteQuadClippedBit : 0U));
}

namespace
{

// Inferno uses one 8-bit atlas rectangle for the rising body and a separate
// 16-row cap. Only the body meets the floor (BMagic_InfernoFlameSparkDraw).
bool IsInfernoColumn(const std::array<GPUVertex, kQuadVertices>& verts, const PolygonFlags& flags,
                     std::uint16_t clut, std::uint16_t tpage) noexcept
{
    constexpr auto kColumnPage = 0xBDU;
    constexpr auto kColumnClut = 0x7E80U;
    constexpr int kLeft = 64;
    constexpr int kRight = 192;
    constexpr int kTop = 64;
    constexpr int kFloor = 255;
    if (clut != kColumnClut || (tpage & kTpageMask) != kColumnPage || !flags.textured ||
        !flags.quad || !flags.semi || !flags.gouraud)
    {
        return false;
    }
    const auto& gpu = ActiveGPU();
    const auto& env = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment;
    const auto& [a, b, c, d] = verts;
    return gpu.present.scene_layer == psx::SceneLayer::World && IsBattleRegion(env.region) &&
           env.active_bmagic_id == kInfernoModule && a.u == kLeft && b.u == kRight && a.v == kTop &&
           c.v == kFloor && a.u == c.u && b.u == d.u && c.v == d.v && a.v == b.v && a.y < c.y;
}

// A column can comprise many overlapping quads. Limit light and ember emission
// to one floor contact per guest frame, independent of the number of layers.
void IlluminateColumn(const std::array<GPUVertex, kQuadVertices>& verts) noexcept
{
    auto& gpu = ActiveGPU();
    auto& present = gpu.present;
    auto& page = present.pages[DisplayPageIndex(gpu.batch.scissor.y)];
    const auto particles = present.field_effects.spell_particles;
    const int level = std::max<int>(particles, present.light_controls.spell_impact_fx);
    if (!level || present.flash_reduction || present.light_controls.reduced_motion ||
        page.column_emitted || IsWeatherVanillaDisabled())
    {
        return;
    }
    constexpr float kHalf = 0.5F;
    const auto& [a, b, c, d] = verts;
    const auto foot = MapScreenToVisualCoord(kHalf * (c.x + d.x), c.y);
    if (!foot.in_view)
    {
        return;
    }
    page.column_emitted = true;
    EmitInfernoColumn(foot, c.y - a.y, a.r, level, particles);
}

// Full-field glare and scrolling rays are independent passes in the battle
// renderer. Neither the actor palette nor the HUD is part of the effect.
bool IsSpellWash(const std::array<GPUVertex, kQuadVertices>& verts, const PolygonFlags& flags,
                 std::uint16_t tpage) noexcept
{
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrAdd = 1U;
    if (!flags.quad || !flags.semi || !flags.gouraud ||
        ((tpage >> kAbrShift) & kTwoBitMask) != kAbrAdd)
    {
        return false;
    }
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    const auto& light = present.light_controls;
    if ((light.spell_impact_fx <= 0 && !present.flash_reduction) ||
        present.scene_layer != psx::SceneLayer::World ||
        !IsBattleRegion(present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment.region))
    {
        return false;
    }
    const auto& [a, b, c, d] = verts;
    if (flags.textured)
    {
        // Chill and Corona span the entire page across the beam. Their strips
        // advance by three or four rows along it, sharing the interior edges.
        constexpr int kMaxRayRows = 4;
        return gpu.cur_twin == kDefaultTwin && a.u == c.u && b.u == d.u && a.v == b.v &&
               c.v == d.v && std::abs(a.u - b.u) == static_cast<int>(kByteMask) && a.v != c.v &&
               std::abs(a.v - c.v) <= kMaxRayRows;
    }
    constexpr int kHeight = kWideBaseHeight / 2;
    return a.x == c.x && b.x == d.x && a.y == b.y && c.y == d.y && std::min(a.x, b.x) <= 0 &&
           std::max(a.x, b.x) >= kWideBaseWidth - 1 && std::min(a.y, c.y) <= 0 &&
           std::max(a.y, c.y) >= kHeight - 1 &&
           std::ranges::any_of(verts, [&a](const GPUVertex& v)
                               { return v.r != a.r || v.g != a.g || v.b != a.b; });
}

void FinalizePolygonAttributes(std::array<GPUVertex, kQuadVertices>& verts, std::size_t n_verts,
                               const PolygonFlags& flags, std::uint16_t clut, std::uint16_t tpage)
{
    std::int16_t u_min = verts[0].u;
    std::int16_t u_max = verts[0].u;
    std::int16_t v_min = verts[0].v;
    std::int16_t v_max = verts[0].v;
    for (std::size_t i = 1; i < n_verts; ++i)
    {
        u_min = std::min(u_min, verts[i].u);
        u_max = std::max(u_max, verts[i].u);
        v_min = std::min(v_min, verts[i].v);
        v_max = std::max(v_max, verts[i].v);
    }
    if (flags.textured)
    {
        if ((ActiveGPU().cur_twin & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GPUVertex::u, &GPUVertex::x, u_min, u_max);
        }
        if (((ActiveGPU().cur_twin >> kByteShift) & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GPUVertex::v, &GPUVertex::y, v_min, v_max);
        }
    }
    const bool sprite_candidate =
        flags.textured && flags.quad && ActiveGPU().cur_twin == kDefaultTwin;
    const auto sprite_flags = sprite_candidate ? SpriteQuadFlags(verts, tpage) : 0U;
    const bool column = IsInfernoColumn(verts, flags, clut, tpage);
    if (column)
    {
        IlluminateColumn(verts);
    }
    const auto wash = column || IsSpellWash(verts, flags, tpage) ? kTpageSpellWashMask : 0U;
    const auto packed_tpage =
        static_cast<std::uint16_t>(PackPolygonTpage(flags, tpage) | sprite_flags | wash);
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        verts[i].clut = clut;
        verts[i].tpage = packed_tpage;
        verts[i].twin = ActiveGPU().cur_twin;
        verts[i].u_min = u_min;
        verts[i].v_min = v_min;
        verts[i].u_max = u_max;
        verts[i].v_max = v_max;
    }
}

void PackTileSeamUv(std::array<GPUVertex, kQuadVertices>& verts) noexcept
{
    constexpr int kMaxUv = static_cast<int>(kByteMask);
    const auto& [top_l, top_r, bottom_l, bottom_r] = verts;
    if (top_l.x != top_r.x || top_l.y != top_r.y || top_l.u != bottom_l.u ||
        top_r.u != bottom_r.u || top_l.v != top_r.v || bottom_l.v != bottom_r.v ||
        top_l.u == top_r.u || top_l.v == bottom_l.v || top_l.twin != kDefaultTwin ||
        top_l.u_max > kMaxUv || top_l.v_max > kMaxUv)
    {
        return;
    }

    const int dx_l = bottom_l.x - top_l.x;
    const int dy_l = bottom_l.y - top_l.y;
    const int dx_r = bottom_r.x - top_r.x;
    const int dy_r = bottom_r.y - top_r.y;
    const int len_l = (dx_l * dx_l) + (dy_l * dy_l);
    const int len_r = (dx_r * dx_r) + (dy_r * dy_r);
    const int dot = (dx_l * dx_r) + (dy_l * dy_r);
    const auto cross = static_cast<std::int64_t>((dx_l * dy_r) - (dx_r * dy_l));
    // Keep the edge UV even when the wedge closes completely. A nonzero
    // triangle can still be visible on the way to this endpoint.
    if (dot <= 0 || cross * cross > std::max(len_l, len_r))
    {
        return;
    }

    // Field tiles fill projection gaps with a collapsed FT4. Its remaining triangle is at most
    // one native pixel wide. Continue the shorter wall edge's UVs across the wedge so high-res
    // samples follow the wall planks instead of squeezing the entire tile across the gap.
    const bool left_is_shorter = len_l <= len_r;
    const int edge_u = left_is_shorter ? bottom_l.u : bottom_r.u;
    const auto edge_fraction = static_cast<double>(dot) / std::min(len_l, len_r);
    const auto long_v = std::lround(top_l.v + ((bottom_l.v - top_l.v) * edge_fraction));
    if (long_v < 0 || long_v > kMaxUv)
    {
        return;
    }
    const auto end_v = static_cast<int>(long_v);
    const std::array<int, kQuadVertices> seam_v = {top_l.v, top_r.v,
                                                   left_is_shorter ? bottom_l.v : end_v,
                                                   left_is_shorter ? end_v : bottom_r.v};
    for (std::size_t i = 0; i < verts.size(); ++i)
    {
        // Keep the original UV bytes for canonical VRAM and reuse the same vertex buffer.
        verts[i].tpage |= kTpageTileSeamBit;
        verts[i].u = static_cast<std::int16_t>(verts[i].u | (edge_u << kByteShift));
        verts[i].v = static_cast<std::int16_t>(verts[i].v | (seam_v[i] << kByteShift));
    }
}

int MaxPrimitiveSpanX() noexcept
{
    return psx::WidescreenHostExtraCols() > 0 ? std::max(kVRAMWidth, WideLogicalWidth() + 1)
                                              : kVRAMWidth;
}

bool ValidTriangleSpan(const GPUVertex& a, const GPUVertex& b, const GPUVertex& c)
{
    const int dx = std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x});
    const int dy = std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y});
    return dx < MaxPrimitiveSpanX() && dy < kVRAMHeight;
}

void StorePendingPreProj(FieldMotion& motion, std::size_t index, const PreciseVertex& point)
{
    motion.sources[index] = point.source;
    const bool has_preproj = point.focal > 0.0F && point.depth > 0.0F &&
                             std::isfinite(point.view_x) && std::isfinite(point.view_y);
    motion.pending_preproj[index] = has_preproj ? FieldMotion::PreProjVertex{.view_x = point.view_x,
                                                                             .view_y = point.view_y,
                                                                             .view_z = point.depth,
                                                                             .focal = point.focal,
                                                                             .cx = point.cx,
                                                                             .cy = point.cy,
                                                                             .valid = true}
                                                : FieldMotion::PreProjVertex{};
}

void ApplyProjection(const GPUPacketWord* packets,
                     const std::array<const void*, kQuadVertices>& xy_addrs,
                     std::span<GPUVertex> vertices)
{
    auto& gpu = ActiveGPU();
    const bool precise = psx::PrecisionEnabled();
    const bool depth_only = !precise && (gpu.LightingEnabled() || gpu.present.PostNeedsDepth());
    if (!precise && !depth_only && gpu.motion_state.motion_interpolation_mode == 0)
    {
        return;
    }
    std::array<PreciseVertex, kQuadVertices> fallback_points{};
    const bool layer = !gpu.motion_state.motion.owner.anchored &&
                       vertices.size() == kQuadVertices && vertices.front().a != kOpaqueAlpha &&
                       !gpu.motion_state.motion.in_overlay_layer &&
                       gpu.present.light_controls.diorama_details;
    psx::FieldProjection projection{};
    const PreciseVertex* points = psx::FindProjection(packets, layer ? &projection : nullptr);
    if (projection.sprite_depth > 0.0F)
    {
        gpu.motion_state.motion.pending_sprite_depth = projection.sprite_depth;
        return;
    }
    if (!points &&
        psx::FindProjectedVertices(xy_addrs.data(), vertices.size(), fallback_points.data()))
    {
        points = fallback_points.data();
    }
    if (!points)
    {
        return;
    }
    constexpr float kTolerance = 1.5F;
    constexpr float kMaxCoord = 4096.0F;
    constexpr float kClampMin = -1024.0F;
    constexpr float kClampMax = 1023.0F;
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        const auto& v = vertices[i];
        const auto& point = points[i];
        const auto packed =
            static_cast<std::uint16_t>(v.x) | (static_cast<std::uint32_t>(v.y) << kHalfWordShift);
        const bool finite = point.depth > 0.0F && std::isfinite(point.depth) &&
                            std::isfinite(point.x) && std::isfinite(point.y) &&
                            std::fabs(point.x) <= kMaxCoord && std::fabs(point.y) <= kMaxCoord;
        const float clamped_x = std::clamp(point.x, kClampMin, kClampMax);
        const float clamped_y = std::clamp(point.y, kClampMin, kClampMax);
        const bool valid = finite && std::fabs(clamped_x - static_cast<float>(v.x)) < kTolerance &&
                           std::fabs(clamped_y - static_cast<float>(v.y)) < kTolerance;
        if (point.packed != packed || !valid)
        {
            return;
        }
    }
    if (gpu.present.scene_layer == psx::SceneLayer::World && points[0].focal > 0.0F &&
        std::isfinite(points[0].focal) && std::isfinite(points[0].cx) &&
        std::isfinite(points[0].cy))
    {
        auto& page = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)];
        if (!page.projection_valid)
        {
            page.projection_focal = points[0].focal;
            page.projection_cx = points[0].cx;
            page.projection_cy = points[0].cy;
            page.projection_valid = true;
        }
    }
    auto& motion = gpu.motion_state.motion;
    // The guest draws integer UVs. The upper bytes carry the missing portion
    // of the current texel and its advance since the previous field update.
    const bool scrolling =
        projection.step != 0U &&
        (vertices.front().tpage & (kTpageNoTextureBit | kTpageSpriteQuadBit)) == 0U &&
        vertices.front().u_max <= static_cast<int>(kByteMask) &&
        vertices.front().v_max <= static_cast<int>(kByteMask);
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        if (scrolling)
        {
            auto& v = vertices[i];
            v.tpage |= kTpageDecalMask;
            v.u = static_cast<std::int16_t>(v.u | (projection.phase << kByteShift));
            v.v = static_cast<std::int16_t>(v.v | (projection.step << kByteShift));
        }
        if (precise)
        {
            vertices[i].projected = {points[i].x, points[i].y, points[i].depth};
        }
        else if (depth_only)
        {
            vertices[i].projected = {static_cast<float>(vertices[i].x),
                                     static_cast<float>(vertices[i].y), points[i].depth};
        }
        StorePendingPreProj(motion, i, points[i]);
    }
}

SDL_Rect ActiveLineClipRect() noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra > 0 && IsFullWidthMainDisplayScissor(ActiveGPU().batch.scissor))
    {
        return {-extra, ActiveGPU().batch.scissor.y, WideLogicalWidth(),
                ActiveGPU().batch.scissor.h};
    }
    return ActiveGPU().batch.scissor;
}

SDL_Rect ClipAxisAlignedBox(int x0, int y0, int x1, int y1, const SDL_Rect& clip) noexcept
{
    const int cx0 = std::max(x0, clip.x);
    const int cy0 = std::max(y0, clip.y);
    const int cx1 = std::min(x1 + 1, clip.x + clip.w);
    const int cy1 = std::min(y1 + 1, clip.y + clip.h);
    return (cx1 > cx0 && cy1 > cy0) ? SDL_Rect{cx0, cy0, cx1 - cx0, cy1 - cy0}
                                    : SDL_Rect{0, 0, 0, 0};
}

struct LineEmitContext
{
    std::uint16_t lt = 0;
    bool is_semi = false;
    PsxBlendMode blend = PsxBlendMode::Opaque;
    int off_x = 0;
    int off_y = 0;
    int wide_extra = 0;
    SDL_Rect wide_clip{0, 0, 0, 0};
};

void EmitLineQuad(int x0, int y0, int x1, int y1, std::uint32_t color, const LineEmitContext& ctx)
{
    const SDL_Rect box = ClipAxisAlignedBox(x0 + ctx.off_x, y0 + ctx.off_y, x1 + ctx.off_x,
                                            y1 + ctx.off_y, ActiveGPU().batch.scissor);
    const SDL_Rect wide_box =
        ctx.wide_extra > 0
            ? ClipAxisAlignedBox(x0 + ctx.off_x + ctx.wide_extra, y0 + ctx.off_y,
                                 x1 + ctx.off_x + ctx.wide_extra, y1 + ctx.off_y, ctx.wide_clip)
            : SDL_Rect{0, 0, 0, 0};
    if (box.w <= 0 && wide_box.w <= 0)
    {
        return;
    }
    if (ActiveGPU().batch.vertex_count + kQuadVertices > kMaxVertices ||
        ActiveGPU().batch.index_count + kQuadIndices > kMaxIndices)
    {
        Draw_FlushBuffer();
    }
    std::array<GPUVertex, kQuadVertices> q{};
    constexpr std::size_t kV3 = 3U;
    q[0].x = static_cast<std::int16_t>(x0);
    q[0].y = static_cast<std::int16_t>(y0);
    q[1].x = static_cast<std::int16_t>(x1);
    q[1].y = static_cast<std::int16_t>(y0);
    q[2].x = static_cast<std::int16_t>(x1);
    q[2].y = static_cast<std::int16_t>(y1);
    q[kV3].x = static_cast<std::int16_t>(x0);
    q[kV3].y = static_cast<std::int16_t>(y1);
    for (GPUVertex& v : q)
    {
        SetVertexColor(v, color, true, ctx.is_semi);
        v.tpage = ctx.lt;
        v.twin = ActiveGPU().cur_twin;
    }
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 0, 2, 3};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), false, ctx.is_semi, ctx.blend, box,
                   wide_box);
}

void EmitFlatLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t color,
                     const LineEmitContext& ctx)
{
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const bool horiz = std::abs(dx) >= std::abs(dy);
    const std::int64_t step_x = (static_cast<std::int64_t>(dx) * kDdaOne) / steps;
    const std::int64_t step_y = (static_cast<std::int64_t>(dy) * kDdaOne) / steps;
    std::int64_t cx = (static_cast<std::int64_t>(x0) * kDdaOne) + kDdaHalf - (dx < 0 ? 1 : 0);
    std::int64_t cy = (static_cast<std::int64_t>(y0) * kDdaOne) + kDdaHalf - (dy < 0 ? 1 : 0);

    int run_x0 = static_cast<int>(cx >> kDdaShift);
    int run_y0 = static_cast<int>(cy >> kDdaShift);
    int run_x1 = run_x0;
    int run_y1 = run_y0;
    for (int i = 1; i <= steps; ++i)
    {
        cx += step_x;
        cy += step_y;
        const int px = static_cast<int>(cx >> kDdaShift);
        const int py = static_cast<int>(cy >> kDdaShift);
        if (horiz ? (py == run_y0) : (px == run_x0))
        {
            run_x1 = px;
            run_y1 = py;
            continue;
        }
        EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1),
                     std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, color, ctx);
        run_x0 = run_x1 = px;
        run_y0 = run_y1 = py;
    }
    EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1), std::max(run_x0, run_x1) + 1,
                 std::max(run_y0, run_y1) + 1, color, ctx);
}

std::uint32_t PackDdaColor(std::int64_t vr, std::int64_t vg, std::int64_t vb) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kDdaShift = 32U;
    const auto r =
        static_cast<std::uint32_t>(core::Clamp<std::int64_t>(vr >> kDdaShift, 0, kChannel8Max));
    const auto g =
        static_cast<std::uint32_t>(core::Clamp<std::int64_t>(vg >> kDdaShift, 0, kChannel8Max));
    const auto b =
        static_cast<std::uint32_t>(core::Clamp<std::int64_t>(vb >> kDdaShift, 0, kChannel8Max));
    return r | (g << kShiftG) | (b << kShiftB);
}

struct GouraudColorStepper
{
    std::int64_t vr = 0;
    std::int64_t vg = 0;
    std::int64_t vb = 0;
    std::int64_t inc_r = 0;
    std::int64_t inc_g = 0;
    std::int64_t inc_b = 0;

    static GouraudColorStepper Make(std::uint32_t c0, std::uint32_t c1, int steps) noexcept
    {
        constexpr unsigned kShiftG = 8U;
        constexpr unsigned kShiftB = 16U;
        constexpr unsigned kDdaShift = 32U;
        constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
        constexpr std::int64_t kDdaHalf = kDdaOne / 2;
        const auto ch = [](std::uint32_t c, unsigned shift) noexcept -> std::int64_t
        { return static_cast<std::int64_t>((c >> shift) & kByteMask); };
        return {
            .vr = (ch(c0, 0U) * kDdaOne) + kDdaHalf,
            .vg = (ch(c0, kShiftG) * kDdaOne) + kDdaHalf,
            .vb = (ch(c0, kShiftB) * kDdaOne) + kDdaHalf,
            .inc_r = ((ch(c1, 0U) - ch(c0, 0U)) * kDdaOne) / steps,
            .inc_g = ((ch(c1, kShiftG) - ch(c0, kShiftG)) * kDdaOne) / steps,
            .inc_b = ((ch(c1, kShiftB) - ch(c0, kShiftB)) * kDdaOne) / steps,
        };
    }

    void Advance() noexcept
    {
        vr += inc_r;
        vg += inc_g;
        vb += inc_b;
    }

    [[nodiscard]] std::uint32_t Pack() const noexcept { return PackDdaColor(vr, vg, vb); }
};

void EmitGouraudLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t c0,
                        std::uint32_t c1, const LineEmitContext& ctx)
{
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const bool horiz = std::abs(dx) >= std::abs(dy);
    const std::int64_t step_x = (static_cast<std::int64_t>(dx) * kDdaOne) / steps;
    const std::int64_t step_y = (static_cast<std::int64_t>(dy) * kDdaOne) / steps;
    std::int64_t cx = (static_cast<std::int64_t>(x0) * kDdaOne) + kDdaHalf - (dx < 0 ? 1 : 0);
    std::int64_t cy = (static_cast<std::int64_t>(y0) * kDdaOne) + kDdaHalf - (dy < 0 ? 1 : 0);
    GouraudColorStepper color = GouraudColorStepper::Make(c0, c1, steps);

    int run_x0 = static_cast<int>(cx >> kDdaShift);
    int run_y0 = static_cast<int>(cy >> kDdaShift);
    int run_x1 = run_x0;
    int run_y1 = run_y0;
    std::uint32_t run_col = color.Pack();
    for (int i = 1; i <= steps; ++i)
    {
        cx += step_x;
        cy += step_y;
        color.Advance();
        const int px = static_cast<int>(cx >> kDdaShift);
        const int py = static_cast<int>(cy >> kDdaShift);
        const std::uint32_t col = color.Pack();
        if (col == run_col && (horiz ? (py == run_y0) : (px == run_x0)))
        {
            run_x1 = px;
            run_y1 = py;
            continue;
        }
        EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1),
                     std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, run_col, ctx);
        run_x0 = run_x1 = px;
        run_y0 = run_y1 = py;
        run_col = col;
    }
    EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1), std::max(run_x0, run_x1) + 1,
                 std::max(run_y0, run_y1) + 1, run_col, ctx);
}

SDL_Rect ClipLineBoxToWide(const SDL_Rect& raw) noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || !IsMainDisplayScissor(ActiveGPU().batch.scissor))
    {
        return {0, 0, 0, 0};
    }
    const SDL_Rect raw_wide{raw.x + extra, raw.y, raw.w, raw.h};
    const SDL_Rect wide_sc = BatchWideClip(extra);
    SDL_Rect clipped{};
    return SDL_GetRectIntersection(&raw_wide, &wide_sc, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
}

LineEmitContext MakeLineEmitContext(bool is_semi, PsxBlendMode blend) noexcept
{
    auto lt = static_cast<std::uint16_t>((ActiveGPU().cur_tpage & kTpageMask) | kTpageNoTextureBit |
                                         kTpageCanDitherBit);
    if (ActiveGPU().dither_flag)
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    const int extra =
        IsMainDisplayScissor(ActiveGPU().batch.scissor) ? psx::WidescreenHostExtraCols() : 0;
    return {
        .lt = lt,
        .is_semi = is_semi,
        .blend = blend,
        .off_x = ActiveGPU().draw_offset_x,
        .off_y = ActiveGPU().draw_offset_y,
        .wide_extra = extra,
        .wide_clip = extra > 0 ? BatchWideClip(extra) : SDL_Rect{0, 0, 0, 0},
    };
}

void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                     std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = static_cast<int>(x1) - static_cast<int>(x0);
    const int dy = static_cast<int>(y1) - static_cast<int>(y0);
    if (std::abs(dx) >= MaxPrimitiveSpanX() || std::abs(dy) >= kVRAMHeight)
    {
        return;
    }
    const int min_x = std::min(static_cast<int>(x0), static_cast<int>(x1));
    const int min_y = std::min(static_cast<int>(y0), static_cast<int>(y1));
    const int max_x = std::max(static_cast<int>(x0), static_cast<int>(x1));
    const int max_y = std::max(static_cast<int>(y0), static_cast<int>(y1));
    const SDL_Rect raw{min_x + ActiveGPU().draw_offset_x, min_y + ActiveGPU().draw_offset_y,
                       max_x - min_x + 1, max_y - min_y + 1};
    const SDL_Rect line_clip = ActiveLineClipRect();
    SDL_Rect seg_clip{};
    if (!SDL_GetRectIntersection(&raw, &line_clip, &seg_clip))
    {
        return;
    }
    SDL_Rect seg_box{0, 0, 0, 0};
    (void)SDL_GetRectIntersection(&raw, &ActiveGPU().batch.scissor, &seg_box);
    const SDL_Rect seg_wide_box = ClipLineBoxToWide(raw);
    const PsxBlendMode blend = ResolveBlendMode(false, is_semi, ActiveGPU().cur_tpage, 0U, seg_box);
    FlushForHazard(false, blend, seg_box, seg_wide_box, kQuadVertices, kQuadIndices);
    if (IsHwBlendMode(blend))
    {
        RecordHwBlendDepth(seg_box, seg_wide_box);
    }
    const LineEmitContext ctx = MakeLineEmitContext(is_semi, blend);
    const int steps = std::max(std::abs(dx), std::abs(dy));
    if (steps == 0)
    {
        EmitLineQuad(x0, y0, x0 + 1, y0 + 1, c0, ctx);
        return;
    }
    constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
    if ((c0 & kRgbMask) == (c1 & kRgbMask))
    {
        EmitFlatLineDda(x0, y0, dx, dy, steps, c0, ctx);
        return;
    }
    EmitGouraudLineDda(x0, y0, dx, dy, steps, c0, c1, ctx);
}

int DecodeTileSize(std::uint8_t code, const GPUPacketWord* packets, int& at, int max_len, int& w,
                   int& h)
{
    constexpr std::uint8_t kTileVar = 0x60U;
    constexpr std::uint8_t kSprtVar = 0x64U;
    constexpr std::uint8_t kTile1 = 0x68U;
    constexpr std::uint8_t kSprt1 = 0x6CU;
    constexpr std::uint8_t kTile8 = 0x70U;
    constexpr std::uint8_t kSprt8 = 0x74U;
    constexpr int kSize8 = 8;
    constexpr int kSize16 = 16;

    switch (static_cast<unsigned>(code) & ~kTwoBitMask)
    {
    case kTileVar:
    case kSprtVar:
    {
        if (at >= max_len)
        {
            w = 0;
            h = 0;
            return 0;
        }
        const auto wh = static_cast<std::uint32_t>(packets[at++]);
        constexpr std::uint32_t kWideTileWidthMask = 0x7FFU;
        const std::uint32_t width_mask =
            psx::WidescreenHostExtraCols() > 0 ? kWideTileWidthMask : kTileWidthMask;
        w = static_cast<int>(wh & width_mask);
        h = static_cast<int>((wh >> kHalfWordShift) & kTileHeightMask);
        return 0;
    }
    case kTile1:
    case kSprt1:
        w = h = 1;
        return 0;
    case kTile8:
    case kSprt8:
        w = h = kSize8;
        return 0;
    default:
        w = h = kSize16;
        return 0;
    }
}

struct TileSpec
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int tu = 0;
    int tv = 0;
    std::uint16_t clut = 0;
    std::uint32_t color_word = 0;
    bool textured = false;
    bool semi = false;
    bool shade = false;
    std::uint16_t item_key = 0U;
};

void FillQuadCorners(std::array<GPUVertex, kQuadVertices>& q, int x0, int x1, int y0, int y1,
                     int u0, int u1, int v0, int v1) noexcept
{
    constexpr std::size_t kV3 = 3U;
    q[0].x = q[2].x = static_cast<std::int16_t>(x0);
    q[1].x = q[kV3].x = static_cast<std::int16_t>(x1);
    q[0].y = q[1].y = static_cast<std::int16_t>(y0);
    q[2].y = q[kV3].y = static_cast<std::int16_t>(y1);
    q[0].u = q[2].u = static_cast<std::int16_t>(u0);
    q[1].u = q[kV3].u = static_cast<std::int16_t>(u1);
    q[0].v = q[1].v = static_cast<std::int16_t>(v0);
    q[2].v = q[kV3].v = static_cast<std::int16_t>(v1);
}

std::uint16_t ResolveItemIcon(const TileSpec& tile, std::uint16_t item_key)
{
    constexpr int kSprite8 = 8;
    constexpr int kItemRow = 248;
    constexpr int kReplacementScale = 4;
    const auto& gpu = ActiveGPU();
    if (item_key && tile.textured && tile.w == kSprite8 && tile.h == kSprite8 &&
        tile.tv == kItemRow && gpu.cur_twin == kDefaultTwin &&
        gpu.present.texture_scale == kReplacementScale && gpu.textures &&
        gpu.textures->HasItemIcons())
    {
        return item_key;
    }
    return 0;
}

// Translate all the cells belonging to one pose together. The game retains
// its original actor coordinates, culling, packet order and collision shape.
void ApplySpriteOffset(std::array<GPUVertex, kQuadVertices>& quad)
{
    const auto& owner = ActiveGPU().motion_state.motion.owner;
    // A cast shadow replaces the one painted into the sheet. Without it the paint is all there is.
    if (const auto& present = ActiveGPU().present; present.HidesPaintedShadows())
    {
        for (auto& vertex : quad)
        {
            vertex.hidden = owner.painted_shadow;
        }
    }
    const auto offset = owner.offset;
    const auto& first = quad.front();
    const float depth = first.projected.depth;
    // A flat sprite cell follows the same origin as its SPRT neighbours, even
    // when it carries a cached projection. Models retain per-vertex perspective.
    const bool pose =
        owner.anchored && psx::PrecisionEnabled() &&
        (depth == 0.0F ? (owner.sub_x != 0.0F || owner.sub_y != 0.0F)
                       : (first.tpage & kTpageSpriteQuadBit) != 0U &&
                             std::ranges::all_of(quad, [depth](const GPUVertex& v)
                                                 { return v.projected.depth == depth; }));
    const bool joined = !owner.edges.Empty() &&
                        ActiveGPU().present.light_controls.diorama_details &&
                        ActiveGPU().present.scene_layer != psx::SceneLayer::Overlay;
    const float footZ = ActiveGPU().motion_state.motion.pending_sprite_depth;
    const bool foot = owner.anchored && footZ > 1.0F && depth == 0.0F;
    if (!joined && !pose && !foot && offset.x == 0 && offset.y == 0)
    {
        return;
    }
    for (std::size_t i = 0; i < quad.size(); ++i)
    {
        auto& vertex = quad[i];
        vertex.x = static_cast<std::int16_t>(vertex.x + offset.x);
        vertex.y = static_cast<std::int16_t>(vertex.y + offset.y);
        if (pose || joined || foot)
        {
            // FT4 corners are ordered top-left, top-right, bottom-left, bottom-right.
            // Keep the command's integer coordinates for the canonical VRAM draw.
            const float dx = joined ? ((i & 1U) ? owner.edges.right : owner.edges.left) : 0;
            const float dy = joined && i >= 2U ? owner.edges.bottom : 0;
            const float z = foot ? -footZ : -1.0F;
            vertex.projected = {static_cast<float>(vertex.x) + owner.sub_x + dx,
                                static_cast<float>(vertex.y) + owner.sub_y + dy,
                                depth > 0.0F ? depth : z};
        }
        else if (vertex.projected.depth != 0.0F)
        {
            vertex.projected.x += offset.x;
            vertex.projected.y += offset.y;
        }
    }
}

void EmitTileQuad(const TileSpec& tile, bool extra_cell = false)
{
    GPUContext& gpu = ActiveGPU();
    const int u0 = gpu.tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = gpu.tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = gpu.tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = gpu.tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);

    GPUVertex tmpl{};
    tmpl.clut = tile.clut;
    tmpl.tpage =
        tile.textured
            ? static_cast<std::uint16_t>(gpu.cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);
    if (extra_cell)
    {
        tmpl.tpage |= kTpageExtraCellBit;
    }
    tmpl.twin = gpu.cur_twin;
    tmpl.u_min = static_cast<std::int16_t>(gpu.tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    tmpl.u_max = static_cast<std::int16_t>(gpu.tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    tmpl.v_min = static_cast<std::int16_t>(gpu.tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    tmpl.v_max = static_cast<std::int16_t>(gpu.tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));
    SetVertexColor(tmpl, tile.color_word, tile.shade, tile.semi);

    std::array<GPUVertex, kQuadVertices> q = {tmpl, tmpl, tmpl, tmpl};
    FillQuadCorners(q, tile.x, tile.x + tile.w, tile.y, tile.y + tile.h, u0, u1, v0, v1);

    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 2, 1, 3};
    ApplySpriteOffset(q);
    CommitPrimitive(q, q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi, gpu.cur_tpage,
                    tile.clut, tile.item_key);
}

void CompleteSpritePose(const TileSpec& parent)
{
    const auto& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    if (!owner.pose || !parent.textured || gpu.tex_flip_x || gpu.tex_flip_y ||
        gpu.present.scene_layer != psx::SceneLayer::World ||
        !gpu.present.light_controls.wide_boss_framing ||
        !gpu.present.light_controls.diorama_details || psx::WidescreenHostExtraCols() <= 0 ||
        !gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].light)
    {
        return;
    }
    constexpr std::size_t kMaxAttachments = 16;
    std::array<psx::SpriteCell, kMaxAttachments> cells;
    const auto count = psx::CompleteSprite(owner.pose,
                                           {.u = static_cast<std::uint8_t>(parent.tu),
                                            .v = static_cast<std::uint8_t>(parent.tv),
                                            .w = static_cast<std::uint8_t>(parent.w),
                                            .h = static_cast<std::uint8_t>(parent.h)},
                                           cells);
    for (const auto& cell : std::span(cells).first(count))
    {
        auto tile = parent;
        tile.x += cell.x;
        tile.y += cell.y;
        tile.tu = cell.u;
        tile.tv = cell.v;
        tile.w = cell.w;
        tile.h = cell.h;
        EmitTileQuad(tile, true);
    }
}

// Menu_DrawClutStrip repeats a pair of 32-pixel columns five times. Only
// continue its opaque wallpaper sprites, leaving the foreground at retail coordinates.
void ExtendMenuBackdrop(TileSpec tile)
{
    constexpr int kColumn = 32;
    constexpr int kRow = 16;
    constexpr int kPage = 0x1D; // 4-bit (832, 256)
    constexpr int kFirstPalette = (482U << 6U) + 3U;
    constexpr int kLastPalette = kFirstPalette + 3;
    const auto& gpu = ActiveGPU();
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || !tile.textured || tile.semi || tile.w != kColumn ||
        (tile.h != kRow && tile.h != kColumn) || tile.clut < kFirstPalette ||
        tile.clut > kLastPalette || (gpu.cur_tpage & kTpageMask) != kPage || tile.x < 0 ||
        tile.x >= kWideBaseWidth || tile.x % kColumn != 0 || tile.y < 0 ||
        tile.y >= kWideBaseHeight / 2 || tile.y % kRow != 0 || tile.tu % kColumn != 0 ||
        tile.tv % kRow != 0 || gpu.draw_offset_x != 0 ||
        !IsFullWidthMainDisplayScissor(gpu.batch.scissor))
    {
        return;
    }
    const int base_x = tile.x;
    for (int shifted_x = base_x + kWideBaseWidth; shifted_x < kWideBaseWidth + extra;
         shifted_x += kWideBaseWidth)
    {
        tile.x = shifted_x;
        EmitTileQuad(tile);
    }
    for (int shifted_x = base_x - kWideBaseWidth; shifted_x + tile.w > -extra;
         shifted_x -= kWideBaseWidth)
    {
        tile.x = shifted_x;
        EmitTileQuad(tile);
    }
}

}

int PushPolygon(const GPUPacketWord* packets, int max_len, std::uint8_t code)
{
    const PolygonFlags flags{
        .textured = (code & kPrimTextured) != 0,
        .gouraud = (code & kPrimGouraud) != 0,
        .semi = (code & kPrimSemiTrans) != 0,
        .quad = (code & kPrimExtraVertex) != 0,
        .shade = (code & 1U) == 0 || (code & kPrimTextured) == 0,
    };
    const std::size_t n_verts = flags.quad ? kQuadVertices : kTriVertices;
    std::array<GPUVertex, kQuadVertices> verts{};
    std::uint16_t clut = 0;
    std::uint16_t tpage = ActiveGPU().cur_tpage;
    std::array<const void*, kQuadVertices> xy_addrs{};
    const int at =
        ParsePolygonVertices(packets, max_len, flags, n_verts, verts, xy_addrs, clut, tpage);
    FinalizePolygonAttributes(verts, n_verts, flags, clut, tpage);
    ApplyProjection(packets, xy_addrs, std::span{verts}.first(n_verts));
    if (flags.textured && flags.quad && !flags.gouraud &&
        (verts.front().tpage & kTpageSpriteQuadFlipUBit) == 0U &&
        (!flags.semi || ActiveGPU().motion_state.motion.sources.front() != 0))
    {
        PackTileSeamUv(verts);
    }
    std::array<std::uint16_t, kQuadIndices> indices{};
    std::size_t n_idx = 0;
    if (ValidTriangleSpan(verts[0], verts[1], verts[2]))
    {
        indices[n_idx++] = 0;
        indices[n_idx++] = 1;
        indices[n_idx++] = 2;
    }
    constexpr std::size_t kQuadV3 = 3U;
    constexpr std::uint16_t kQuadI3 = 3U;
    if (flags.quad && ValidTriangleSpan(verts[2], verts[1], verts[kQuadV3]))
    {
        indices[n_idx++] = 2;
        indices[n_idx++] = 1;
        indices[n_idx++] = kQuadI3;
    }
    if (n_idx > 0U)
    {
        ApplySpriteOffset(verts);
        CommitPrimitive(verts, n_verts, indices.data(), n_idx, flags.textured, flags.semi, tpage,
                        clut);
    }
    return at;
}

int PushLine(const GPUPacketWord* packets, int max_len, std::uint8_t code)
{
    const bool is_gouraud = (code & kPrimGouraud) != 0;
    const bool is_semi = (code & kPrimSemiTrans) != 0;
    int points = static_cast<int>((static_cast<unsigned>(code) >> 2U) & kTwoBitMask) + 1;
    const bool has_pad = points != 1;
    if (points == 1)
    {
        points = 2;
    }
    std::array<std::int16_t, kQuadVertices> px{};
    std::array<std::int16_t, kQuadVertices> py{};
    std::array<std::uint32_t, kQuadVertices> colors{};
    colors.fill(static_cast<std::uint32_t>(packets[0]));
    int at = 1;
    int parsed = 0;
    for (int i = 0; i < points && at < max_len; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const auto xy = static_cast<std::uint32_t>(packets[at++]);
        px[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        py[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        parsed = i + 1;
        if (is_gouraud && i + 1 < points && at < max_len)
        {
            colors[idx + 1U] = static_cast<std::uint32_t>(packets[at++]);
        }
    }
    if (has_pad && at < max_len)
    {
        ++at;
    }
    for (int s = 0; s + 1 < parsed; ++s)
    {
        const auto idx = static_cast<std::size_t>(s);
        EmitLineSegment(px[idx], py[idx], px[idx + 1], py[idx + 1], colors[idx], colors[idx + 1],
                        is_semi);
    }
    return at;
}

int PushTile(const GPUPacketWord* packets, int max_len, std::uint8_t code, std::uint16_t item_key)
{
    TileSpec tile{};
    tile.textured = (code & kPrimTextured) != 0;
    tile.semi = (code & kPrimSemiTrans) != 0;
    tile.shade = (code & 1U) == 0 || !tile.textured;
    tile.color_word = static_cast<std::uint32_t>(packets[0]);
    int at = 1;
    if (at >= max_len)
    {
        return at;
    }
    const auto xy = static_cast<std::uint32_t>(packets[at++]);
    tile.x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
    tile.y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
    if (tile.textured && at < max_len)
    {
        const auto uv = static_cast<std::uint32_t>(packets[at++]);
        tile.tu = static_cast<int>(uv & kByteMask);
        tile.tv = static_cast<int>((uv >> kByteShift) & kByteMask);
        tile.clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    if (at <= max_len)
    {
        DecodeTileSize(code, packets, at, max_len, tile.w, tile.h);
    }
    if (tile.w > 0 && tile.h > 0)
    {
        tile.item_key = ResolveItemIcon(tile, item_key);
        EmitTileQuad(tile);
        CompleteSpritePose(tile);
        ExtendMenuBackdrop(tile);
    }
    return at;
}

}
