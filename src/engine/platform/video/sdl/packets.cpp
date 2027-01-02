#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/psyq/precision.h"
#include "engine/core/clock.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/window/host.h"
#include "internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx
{
int Sdl3VideoBackend::PushPrim(const std::uint32_t* packets, int max_len)
{
    auto& gpu = detail::ActiveGPU();
    gpu.present.guest_draw_tick = CurrentVideoTick();
    auto owner = detail::ResolvePrimitiveOwner(packets);
    if (owner.anchored && gpu.textures)
    {
        owner.offset = gpu.textures->SpriteOffsetFor(packets);
    }
    gpu.motion_state.motion.owner = owner;
    // Item labels are tagged by packet address. A paused redraw copies the packet
    // and can enable replacements even if the original frame used native sprites.
    constexpr unsigned kShadedSprite8 = 0x74U;
    constexpr int kSpriteWords = 3;
    const std::uint16_t item_key = packets && max_len >= kSpriteWords &&
                                           (packets[0] >> detail::kTopByteShift) == kShadedSprite8
                                       ? psx::ItemIconKey(packets)
                                       : 0U;
    const int consumed = Draw_PushPrim(packets, max_len, item_key);
    if (consumed > 0)
    {
        gpu.motion_state.frame_replay.Record(
            detail::PrimCommand{.owner = owner, .item_key = item_key},
            std::span(packets, static_cast<std::size_t>(std::min(consumed, max_len))));
    }
    return consumed;
}

void HoldBattlePose(std::uint8_t actor_slot, std::uint32_t duration_ms) noexcept
{
    auto& gpu = detail::ActiveGPU();
    auto& holds = gpu.motion_state.motion.holds;
    if (duration_ms == 0U)
    {
        holds.clear();
        return;
    }
    if (actor_slot >= SCENE_MAX_BATTLE_COMBATANTS || gpu.present.light_controls.reduced_motion)
    {
        return;
    }
    const auto slot = static_cast<std::uint8_t>(actor_slot + 1U);
    auto it = std::ranges::find(holds, slot, &detail::BattlePose::slot);
    auto& pose = it == holds.end() ? holds.emplace_back() : *it;
    using core::clock::VideoStandard;
    const auto standard = gpu.present.display_pal ? VideoStandard::Pal : VideoStandard::Ntsc;
    const auto rate = core::clock::TickRateFor(standard);
    constexpr std::uint64_t kMsPerSecond = 1000U;
    const auto divisor = kMsPerSecond * static_cast<std::uint64_t>(rate.den);
    const auto scaled = duration_ms * static_cast<std::uint64_t>(rate.num);
    const auto now = CurrentVideoTick();
    const auto ticks = (scaled + divisor - 1U) / divisor;
    const auto age = now - pose.start;
    // Overlapping impacts share the held cel until the last deadline.
    if (age < pose.ticks)
    {
        pose.ticks = std::max(pose.ticks, age + ticks);
        return;
    }
    pose = {.slot = slot, .start = now, .ticks = ticks};
}
} // namespace platform::gfx

namespace platform::gfx::detail
{
void FieldMotion::BeginBattlePoses(const FieldEnvironment& field) noexcept
{
    if (holds.empty())
    {
        return;
    }
    if (!IsBattleRegion(field.region) || ActiveGPU().present.light_controls.reduced_motion)
    {
        holds.clear();
        return;
    }
    const auto now = CurrentVideoTick();
    std::erase_if(holds,
                  [&](const BattlePose& pose)
                  {
                      return now - pose.start >= pose.ticks || (pose.ready && !pose.emitted) ||
                             (pose.owner && pose.area != field.area_id);
                  });
    for (auto& pose : holds)
    {
        pose.area = field.area_id;
        pose.ready = !pose.cells.empty();
        pose.emitted = false;
    }
}

void FieldMotion::InvalidateBattlePoses(const SDL_Rect& dirty) noexcept
{
    // A flush may occur halfway through emitting a pose. Defer removal until
    // the next world submission so the current cell span remains valid.
    for (auto& pose : holds)
    {
        if (OverlapsTileBits(pose.atlas, dirty))
        {
            pose.ticks = 0;
        }
    }
}

void SpriteDraw::BindOwner(bool semi, bool quad) noexcept
{
    const auto& gpu = ActiveGPU();
    const auto& actor = gpu.motion_state.motion.owner;
    fade = actor.fade;
    const auto policy = gpu.present.texture_policy;
    if (!semi && !id && actor.anchored && quad && gpu.present.texture_scale > 1 &&
        (policy == TexturePolicy::All || policy == TexturePolicy::SpritesOnly))
    {
        owner = actor.name;
    }
}

std::size_t MatchActiveSpriteExtensions(const psx::SpriteCell& parent_cell,
                                        std::span<psx::SpriteExtensionTile> out,
                                        std::uint8_t& suppress_sides) noexcept
{
    suppress_sides = 0U;
    const GPUContext& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    if (!gpu.textures || !owner.pose)
    {
        return 0U;
    }
    const auto pose_view = psx::QuerySpritePose(owner.pose, parent_cell);
    return pose_view.cells.empty()
               ? 0U
               : gpu.textures->MatchSpriteExtensions(pose_view.area, pose_view.cells,
                                                     pose_view.origin_index, out, &suppress_sides);
}

void AppendBatchRun(std::uint32_t first_index, std::uint32_t index_count, PsxBlendMode blend,
                    std::uint16_t item_key, SpriteDraw sprite)
{
    auto& gpu = ActiveGPU();
    auto& batch = gpu.batch;
    auto& runs = batch.batch_runs;
    // Hidden retail quads cannot share the MMPX canvas of their replacement.
    if (sprite.owner)
    {
        const auto hidden = batch.vertices[batch.indices[first_index]].hidden;
        if (hidden.first == 1U && hidden.last == UINT8_MAX)
        {
            sprite.owner = 0;
        }
    }
    if (!runs.empty() && runs.back().blend == blend && runs.back().item_key == item_key &&
        !runs.back().sprite.id && !sprite.id && runs.back().sprite.owner == sprite.owner &&
        runs.back().sprite.fade == sprite.fade)
    {
        runs.back().index_count += index_count;
        return;
    }
    runs.push_back(BatchDrawRun{first_index, index_count, blend, item_key, sprite});
}

namespace
{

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
            (!psx::PrecisionEnabled() && !HasModernWorldLights(ActiveGPU().present.light_controls)))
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

} // namespace

SpriteFloorUbo BatchTargetSpec::ProjectFloors(const SDL_GPUViewport& viewport) const noexcept
{
    SpriteFloorUbo result{};
    const auto& gpu = ActiveGPU();
    if (canonical || gpu.present.scene_layer != psx::SceneLayer::World ||
        !gpu.present.light_controls.modern_shadows || gpu.present.soft_shadows == 0)
    {
        return result;
    }
    const auto& field = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment;
    if (!IsBattleRegion(field.region) || field.combatant_count >= SCENE_MAX_BATTLE_COMBATANTS)
    {
        return result;
    }
    // Apply the same origin and pixel grid as the vertices, including both display pages.
    const float sx = viewport.w / static_cast<float>(target_w);
    const float sy = viewport.h / static_cast<float>(target_h);
    const float ox = viewport.x + static_cast<float>(gpu.draw_offset_x + offset_x_extra) * sx;
    const float oy = viewport.y + static_cast<float>(gpu.draw_offset_y + offset_y_extra) * sy;
    const auto visible = std::span{field.combatants}.subspan(field.combatant_count);
    const auto count = std::min(visible.size(), result.planes.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& carrier = visible[i];
        if (!carrier.surface.half_width || !carrier.surface.half_height ||
            !carrier.surface.depth_delta || carrier.view_z <= carrier.surface.depth_delta)
        {
            break;
        }
        result.planes[i] = {ox + carrier.screen_x * sx, oy + carrier.screen_y * sy, carrier.view_z,
                            carrier.view_z - carrier.surface.depth_delta};
        result.inv_axes[i * 2U] = 1.0F / (carrier.surface.half_width * sx);
        result.inv_axes[i * 2U + 1U] = 1.0F / (carrier.surface.half_height * sy);
    }
    return result;
}

static std::uint16_t ClassifySpriteQuad(const std::array<GPUVertex, kQuadVertices>& verts,
                                        std::uint16_t tpage, bool composition) noexcept
{
    const auto& [tl, tr, bl, br] = verts;
    const int dx = tr.x - tl.x;
    const int du = tr.u - tl.u;
    // Bottom-first packets retain top-to-bottom UV orientation when
    // both axes descend. The exclusive bottom row is still outside the cell.
    const bool bottom_first =
        bl.y < tl.y && bl.v < tl.v &&
        (psx::PrecisionEnabled() || HasModernWorldLights(ActiveGPU().present.light_controls));
    const int dy = composition ? std::abs(bl.y - tl.y) : (bottom_first ? tl.y - bl.y : bl.y - tl.y);
    const int dv = composition ? std::abs(bl.v - tl.v) : (bottom_first ? tl.v - bl.v : bl.v - tl.v);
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

std::uint16_t SpriteQuadFlags(const std::array<GPUVertex, kQuadVertices>& verts,
                              std::uint16_t tpage) noexcept
{
    return ClassifySpriteQuad(verts, tpage, false);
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

// Only exterior edges are safe to taper. The two breath halves meet at
// U=64, the shadow and doom strips share V, and Kaiser wraps around U.
bool IsBreathSurface(const std::array<GPUVertex, kQuadVertices>& verts, std::uint16_t clut,
                     std::uint16_t tpage) noexcept
{
    constexpr auto kBreathClut = 0x7E80U;
    constexpr auto kBreathPage = 0x3EU;
    constexpr auto kShadowPage = 0x3DU;
    constexpr auto kWidePage = 0xBDU;
    if (clut != kBreathClut)
    {
        return false;
    }
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    const auto& lights = present.light_controls;
    if (present.flash_reduction || lights.reduced_motion ||
        !(present.field_effects.spell_particles || lights.spell_impact_fx ||
          lights.battle_modern_fx) ||
        gpu.cur_twin != kDefaultTwin)
    {
        return false;
    }
    const auto& [a, b, c, d] = verts;
    if (a.u != c.u || b.u != d.u || a.v != b.v || c.v != d.v)
    {
        return false;
    }
    constexpr auto kWhelp = 0x198U;
    constexpr int kMoteStart = 1;
    constexpr int kMoteEnd = 31;
    constexpr auto kFlame = 0x19AU;
    constexpr auto kShadow = 0x19EU;
    constexpr auto kKaiser = 0x1A1U;
    constexpr auto kDoom = 0x1A2U;
    constexpr int kHalfWidth = 64;
    constexpr int kStripHeight = 8;
    constexpr int kInset = 8;
    constexpr int kShadowRight = 87;
    constexpr int kDoomRight = 248;
    constexpr int kDoomStep = 16;
    constexpr int kKaiserEnd = 191;
    const auto page = tpage & kTpageMask;
    switch (present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment.active_bmagic_id)
    {
    case kFirebreathModule:
        // Firebreath and Icebreath share a scrolling stack of diamond motes.
        return page == kShadowPage && a.u == kMoteStart && b.u == kMoteEnd && a.v == kMoteStart &&
               c.v == kMoteEnd;
    case kWhelp:
    case kFlame:
        return page == kBreathPage && (a.u == 0 || a.u == kHalfWidth) && b.u - a.u == kHalfWidth &&
               static_cast<std::uint8_t>(c.v - a.v) == kStripHeight;
    case kShadow:
        return page == kShadowPage && a.u == kInset && b.u == kShadowRight;
    case kDoom:
        return page == kWidePage && a.u == kInset && b.u == kDoomRight && c.v - a.v == kDoomStep;
    case kKaiser:
        return page == kWidePage && (a.u == 0 || a.u == kHalfWidth) &&
               b.u - a.u == kHalfWidth - 1 && a.v == 0 && c.v == kKaiserEnd;
    default:
        return false;
    }
}

// Full-field glare and scrolling rays are independent passes in the battle
// renderer. Neither the actor palette nor the HUD is part of the effect.
bool IsSpellWash(const std::array<GPUVertex, kQuadVertices>& verts, const PolygonFlags& flags,
                 std::uint16_t clut, std::uint16_t tpage) noexcept
{
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrAdd = 1U;
    if (!flags.semi || ((tpage >> kAbrShift) & kTwoBitMask) != kAbrAdd)
    {
        return false;
    }
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    const auto& light = present.light_controls;
    const auto& field = present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment;
    if (present.scene_layer == psx::SceneLayer::Inactive || !IsBattleRegion(field.region))
    {
        return false;
    }
    if (present.scene_layer == psx::SceneLayer::World && flags.quad && flags.textured &&
        IsBreathSurface(verts, clut, tpage))
    {
        return true;
    }
    if (light.spell_impact_fx <= 0 && !present.flash_reduction && !BattleNeedsShadowMask(gpu))
    {
        return false;
    }
    // The bolt cores use quads. Their additive ground flashes use fans.
    // Blizzard, Divine Breath and Combustion layer both over the receivers.
    constexpr auto kRagnarok = 0x190U;
    constexpr auto kJolt = 0x183U;
    constexpr auto kLightning = 0x184U;
    constexpr auto kMyollnir = 0x185U;
    constexpr auto kThunderClap = 0x1A5U;
    constexpr auto kDivineBreath = 0x19DU;
    constexpr auto kKaiser = 0x1A1U;
    constexpr auto kCombustion = 0x1BBU;
    constexpr auto kFanPage = 0x35U;
    const auto module = field.active_bmagic_id;
    const bool screen_tint = module == kRagnarok && present.scene_layer == psx::SceneLayer::Overlay;
    if (!flags.textured && (tpage & kTpageMask) == kFanPage &&
        (present.scene_layer == psx::SceneLayer::World || screen_tint))
    {
        const bool bolt = module == kJolt || module == kLightning || module == kMyollnir ||
                          module == kThunderClap;
        if (flags.gouraud && ((bolt && !flags.quad) || module == kBlizzardModule ||
                              module == kDivineBreath || module == kCombustion))
        {
            return true;
        }
        // Ragnarok covers the screen with two uniform half-height quads.
        const auto& [a, b, c, d] = verts;
        if ((module == kRagnarok || module == kKaiser) && flags.quad && a.x == c.x && b.x == d.x &&
            a.y == b.y && c.y == d.y && b.x - a.x >= kWideBaseWidth - 1 &&
            c.y - a.y >= kWideBaseHeight / 4)
        {
            return true;
        }
    }
    if (!flags.quad)
    {
        return false;
    }
    const auto& [a, b, c, d] = verts;
    if (present.scene_layer != psx::SceneLayer::World)
    {
        // Strike flashes share the HUD layer. Their lower panel extends a half-screen
        // past the display so the gradient continues below the battle menu.
        constexpr int kMiddle = kWideBaseHeight / 4;
        constexpr int kBottom = 3 * kMiddle - 1;
        return present.scene_layer == psx::SceneLayer::Overlay &&
               present.draw_bucket == psx::DrawBucket::GameUI && !flags.textured && a.x == c.x &&
               b.x == d.x && a.y == b.y && c.y == d.y && a.x <= 0 &&
               b.x == kWideBaseWidth - 1 - a.x &&
               ((a.y == 0 && c.y == kMiddle) || (a.y == kMiddle && c.y == kBottom));
    }
    if (flags.textured)
    {
        // Chill and Corona span the entire page across the beam. Their strips
        // advance by three or four rows along it, sharing the interior edges.
        constexpr int kMaxRayRows = 4;
        return present.scene_layer == psx::SceneLayer::World && gpu.cur_twin == kDefaultTwin &&
               a.u == c.u && b.u == d.u && a.v == b.v && c.v == d.v &&
               std::abs(a.u - b.u) == static_cast<int>(kByteMask) && a.v != c.v &&
               std::abs(a.v - c.v) <= kMaxRayRows;
    }
    constexpr int kHeight = kWideBaseHeight / 2;
    // Elemental strikes split the UI flash at row 120. The lower half
    // extends beyond the viewport and both halves can be flat at the peak.
    constexpr int kMiddle = kHeight / 2;
    const int top = std::min(a.y, c.y);
    const int bottom = std::max(a.y, c.y);
    return a.x == c.x && b.x == d.x && a.y == b.y && c.y == d.y && std::min(a.x, b.x) <= 0 &&
           std::max(a.x, b.x) >= kWideBaseWidth - 1 &&
           ((top <= 0 && bottom >= kMiddle - 1) || (top == kMiddle && bottom >= kHeight - 1));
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
    const auto wash = column || IsSpellWash(verts, flags, clut, tpage) ? kTpageSpellWashMask : 0U;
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

constexpr float kProjectionTolerance = 1.5F;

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
        const bool valid = finite &&
                           std::fabs(clamped_x - static_cast<float>(v.x)) < kProjectionTolerance &&
                           std::fabs(clamped_y - static_cast<float>(v.y)) < kProjectionTolerance;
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

struct LineVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint32_t color = 0;
};

struct LineProjection
{
    core::math::Vec2 start{};
    core::math::Vec2 step{};
    float origin = 0.0F;
    bool horizontal = false;

    static LineProjection FromSegment(const LineVertex& first, int dx, int dy,
                                      const PreciseVertex* pair) noexcept
    {
        constexpr float kCenter = 0.5F;
        const bool along_x = std::abs(dx) >= std::abs(dy);
        const float span = static_cast<float>(along_x ? dx : dy);
        const core::math::Vec2 a{pair[0].x, pair[0].y};
        const core::math::Vec2 b{pair[1].x, pair[1].y};
        return {.start = a + (along_x ? core::math::Vec2{kCenter, 0.0F}
                                      : core::math::Vec2{0.0F, kCenter}),
                .step = (b - a) * (1.0F / span),
                .origin = (along_x ? first.x : first.y) + kCenter,
                .horizontal = along_x};
    }

    void Apply(std::span<GPUVertex> run) const noexcept
    {
        // Keep the guest DDA runs and colors intact. Adjacent runs share the same
        // projected edge on the scaled target, with one source pixel of coverage.
        const auto& first = run.front();
        for (auto& vertex : run)
        {
            const float axis = horizontal ? vertex.x : vertex.y;
            const auto corner = start + step * (axis - origin);
            vertex.projected = {corner.x + (horizontal ? 0 : vertex.x - first.x),
                                corner.y + (horizontal ? vertex.y - first.y : 0), -1.0F};
        }
    }
};

struct LineEmitContext
{
    std::uint16_t lt = 0;
    bool is_semi = false;
    PsxBlendMode blend = PsxBlendMode::Opaque;
    int off_x = 0;
    int off_y = 0;
    int wide_extra = 0;
    SDL_Rect wide_clip{0, 0, 0, 0};
    LineProjection projection{};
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
    if (ctx.projection.step.x != 0.0F || ctx.projection.step.y != 0.0F)
    {
        ctx.projection.Apply(q);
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

void EmitLineSegment(LineVertex first, LineVertex last, bool is_semi, const PreciseVertex* pair)
{
    const auto [x0, y0, c0] = first;
    const auto [x1, y1, c1] = last;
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
    LineEmitContext ctx = MakeLineEmitContext(is_semi, blend);
    const int steps = std::max(std::abs(dx), std::abs(dy));
    if (steps == 0)
    {
        EmitLineQuad(x0, y0, x0 + 1, y0 + 1, c0, ctx);
        return;
    }
    if (pair)
    {
        ctx.projection = LineProjection::FromSegment(first, dx, dy, pair);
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
    std::uint16_t tpage = 0;
    std::uint16_t clut = 0;
    std::uint32_t color_word = 0;
    bool textured = false;
    bool semi = false;
    bool shade = false;
    std::uint16_t item_key = 0U;
    BattlePose* capture = nullptr;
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
    // Visible paint still belongs to the floor in the shadow mask.
    const auto& present = ActiveGPU().present;
    if (!owner.painted_shadow.Empty() && present.soft_shadows != 0)
    {
        for (auto& vertex : quad)
        {
            if (present.HidesPaintedShadows())
            {
                vertex.hidden = owner.painted_shadow;
            }
            else if (present.light_controls.modern_shadows)
            {
                vertex.shadow = owner.painted_shadow;
            }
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
    const bool joined =
        !owner.edges.Empty() &&
        (psx::PrecisionEnabled() || ActiveGPU().present.light_controls.diorama_details) &&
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

using SpriteQuad = std::array<GPUVertex, kQuadVertices>;
constexpr std::array<std::uint16_t, kQuadIndices> kSpriteIndices = {0, 1, 2, 2, 1, 3};

void EmitTileQuad(const TileSpec& tile, bool extra_cell);
bool TrySubmitSprite(const SpriteQuad& quad, TileSpec tile);

BattlePose* ActiveBattlePose(GPUContext& gpu) noexcept
{
    auto& motion = gpu.motion_state.motion;
    const auto& owner = motion.owner;
    if (motion.holds.empty() || !owner.anchored || !owner.name || !gpu.WorldPackets())
    {
        return nullptr;
    }
    const auto it = std::ranges::find(motion.holds, owner.combatant_slot, &BattlePose::slot);
    if (it == motion.holds.end() || (!it->ticks && !it->emitted))
    {
        return nullptr;
    }
    if (!it->owner)
    {
        it->owner = owner.name;
        it->encounter = owner.sprite.encounter;
    }
    if (it->owner != owner.name || it->encounter != owner.sprite.encounter)
    {
        it->ticks = 0;
        return nullptr;
    }
    return &*it;
}

void CaptureBattleCell(const SpriteQuad& quad, const TileSpec& tile, SpriteDraw sprite)
{
    const auto& [a, b, c, d] = quad;
    const auto& owner = ActiveGPU().motion_state.motion.owner;
    auto& pose = *tile.capture;
    auto origin = a;
    origin.x = static_cast<std::int16_t>(a.x - owner.anchor_x);
    origin.y = static_cast<std::int16_t>(a.y - owner.anchor_y);
    origin.projected.x = a.projected.depth == 0.0F ? static_cast<float>(origin.x)
                                                   : a.projected.x - owner.anchor_x - owner.sub_x;
    origin.projected.y = a.projected.depth == 0.0F ? static_cast<float>(origin.y)
                                                   : a.projected.y - owner.anchor_y - owner.sub_y;
    origin.tpage = (a.tpage & kTpageMask) | kTpageExtraCellBit;
    if (!sprite.id)
    {
        // FT4 and SPRT use different inclusive edges. Save one half-open cell
        // in atlas space, including its original direction on both axes.
        origin.u_min = static_cast<std::int16_t>(tile.tu);
        origin.v_min = static_cast<std::int16_t>(tile.tv);
        origin.u_max = static_cast<std::int16_t>(tile.tu + tile.w - 1);
        origin.v_max = static_cast<std::int16_t>(tile.tv + tile.h - 1);
        // A window or a wrapping UV range cannot be protected by one atlas rectangle.
        const auto rect = IsolatedSpriteRect(origin);
        if (rect.w == 0)
        {
            pose.ticks = 0;
            return;
        }
        constexpr int kPageUnit = 64;
        constexpr unsigned kPageXMask = 15U;
        constexpr unsigned kPageYShift = 4U;
        constexpr unsigned kBppShift = 7U;
        const int page_x = static_cast<int>(a.tpage & kPageXMask) * kPageUnit;
        const int page_y = static_cast<int>((a.tpage >> kPageYShift) & 1U) * kUvWrapPeriod;
        const int per_word = 4 >> std::min((a.tpage >> kBppShift) & kTwoBitMask, 2U);
        const int left = rect.x / per_word;
        const int right = (rect.x + rect.w - 1) / per_word;
        MarkTileBitsWrappedX(pose.atlas,
                             {page_x + left, page_y + rect.y, right - left + 1, rect.h});
    }
    origin.u = static_cast<std::int16_t>(b.u < a.u ? origin.u_max + 1 : origin.u_min);
    origin.v = static_cast<std::int16_t>(c.v < a.v ? origin.v_max + 1 : origin.v_min);
    pose.cells.push_back(
        {origin, static_cast<std::int16_t>(b.x - a.x), static_cast<std::int16_t>(c.y - a.y),
         a.projected.depth == 0.0F ? static_cast<float>(b.x - a.x) : b.projected.x - a.projected.x,
         a.projected.depth == 0.0F ? static_cast<float>(c.y - a.y) : c.projected.y - a.projected.y,
         sprite, tile.semi});
}

void EmitBattlePose(std::span<const BattlePose::Cell> cells, float live_depth)
{
    const auto& owner = ActiveGPU().motion_state.motion.owner;
    for (const auto& cell : cells)
    {
        const auto& a = cell.origin;
        const int x = owner.anchor_x + a.x;
        const int y = owner.anchor_y + a.y;
        SpriteQuad quad{a, a, a, a};
        FillQuadCorners(quad, x, x + cell.width, y, y + cell.height, a.u,
                        a.u_min + a.u_max + 1 - a.u, a.v, a.v_min + a.v_max + 1 - a.v);
        if (a.projected.depth != 0.0F || live_depth != 0.0F)
        {
            const float depth = live_depth != 0.0F ? live_depth : -1.0F;
            const float left = owner.anchor_x + owner.sub_x;
            const float top = owner.anchor_y + owner.sub_y;
            const std::array xs{left, left + cell.projected_width};
            const std::array ys{top, top + cell.projected_height};
            for (std::size_t i = 0; i < quad.size(); ++i)
            {
                quad[i].projected = {a.projected.x + xs[i % 2U], a.projected.y + ys[i / 2U], depth};
            }
        }
        CommitPrimitive(quad, quad.size(), kSpriteIndices.data(), kSpriteIndices.size(), true,
                        cell.semi, a.tpage & kTpageMask, a.clut, 0U, cell.sprite);
    }
}

void EmitTileQuad(const TileSpec& tile, bool extra_cell = false)
{
    GPUContext& gpu = ActiveGPU();
    const int u0 = tile.tu + static_cast<int>(gpu.tex_flip_x);
    const int u1 = u0 + (gpu.tex_flip_x ? -tile.w : tile.w);
    const int v0 = tile.tv + static_cast<int>(gpu.tex_flip_y);
    const int v1 = v0 + (gpu.tex_flip_y ? -tile.h : tile.h);

    GPUVertex tmpl{};
    tmpl.clut = tile.clut;
    tmpl.tpage = tile.textured
                     ? static_cast<std::uint16_t>(tile.tpage & kTpageMask)
                     : static_cast<std::uint16_t>((tile.tpage & kTpageMask) | kTpageNoTextureBit);
    // Disembowel flashes with a full-screen tile instead of a polygon.
    constexpr auto kDisembowel = 0x150U;
    constexpr auto kFlashPage = 0x35U;
    if (!tile.textured && tile.semi && tile.w >= kWideBaseWidth && tile.h >= kWideBaseHeight / 2 &&
        (tile.tpage & kTpageMask) == kFlashPage &&
        gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment.active_bmagic_id ==
            kDisembowel)
    {
        tmpl.tpage |= kTpageSpellWashMask;
    }
    if (extra_cell)
    {
        tmpl.tpage |= kTpageExtraCellBit;
    }
    tmpl.twin = gpu.cur_twin;
    tmpl.u_min = static_cast<std::int16_t>(std::min(u0, u1));
    tmpl.u_max = static_cast<std::int16_t>(std::max(u0, u1) - 1);
    tmpl.v_min = static_cast<std::int16_t>(std::min(v0, v1));
    tmpl.v_max = static_cast<std::int16_t>(std::max(v0, v1) - 1);
    SetVertexColor(tmpl, tile.color_word, tile.shade, tile.semi);

    std::array<GPUVertex, kQuadVertices> q = {tmpl, tmpl, tmpl, tmpl};
    FillQuadCorners(q, tile.x, tile.x + tile.w, tile.y, tile.y + tile.h, u0, u1, v0, v1);

    ApplySpriteOffset(q);
    if (!extra_cell && tile.textured)
    {
        auto cell = tile;
        cell.tu = tmpl.u_min;
        cell.tv = tmpl.v_min;
        if (TrySubmitSprite(q, cell))
        {
            return;
        }
    }
    if (tile.capture)
    {
        CaptureBattleCell(q, tile, {});
    }
    CommitPrimitive(q, q.size(), kSpriteIndices.data(), kSpriteIndices.size(), tile.textured,
                    tile.semi, tile.tpage, tile.clut, tile.item_key);
}

// A joint shares the parent's corrected edges and fractional translation. Rounding the
// child and parent independently opens a crack when the pose crosses a half-pixel.
void EmitSpriteLayer(const SpriteQuad& parent, const psx::SpriteCell& cell,
                     const psx::SpriteExtensionTile& tile, const TileSpec& source)
{
    const auto& [a, b, c, d] = parent;
    const bool flip_x = (b.u < a.u) != (b.x < a.x);
    const bool flip_y = (c.v < a.v) != (c.y < a.y);
    const int dx = psx::SpriteAnchor(cell.w, tile.rel_x, tile.w, flip_x);
    const int dy = psx::SpriteAnchor(cell.h, tile.rel_y, tile.h, flip_y);
    auto quad = parent;
    for (std::size_t i = 0; i < quad.size(); ++i)
    {
        auto& v = quad[i];
        const bool right = (i & 1U) != 0;
        const bool bottom = i >= 2U;
        const float fx = static_cast<float>(dx + (right ? tile.w : 0)) / cell.w;
        const float fy = static_cast<float>(dy + (bottom ? tile.h : 0)) / cell.h;
        const auto at = [](float start, float end, float t)
        { return std::lerp(std::min(start, end), std::max(start, end), t); };
        const float x = at(a.x, b.x, fx);
        const float y = at(a.y, c.y, fy);
        if (std::abs(x) > INT16_MAX || std::abs(y) > INT16_MAX)
        {
            return;
        }
        v.x = static_cast<std::int16_t>(std::lround(x));
        v.y = static_cast<std::int16_t>(std::lround(y));
        if (a.projected.depth != 0.0F)
        {
            v.projected.x = at(a.projected.x, b.projected.x, fx);
            v.projected.y = at(a.projected.y, c.projected.y, fy);
        }
        v.tpage = static_cast<std::uint16_t>((a.tpage & kTpageMask) | kTpageExtraCellBit);
        v.twin = kDefaultTwin;
        v.u = static_cast<std::int16_t>(right != flip_x ? tile.w : 0);
        v.v = static_cast<std::int16_t>(bottom != flip_y ? tile.h : 0);
        v.u_min = v.v_min = 0;
        v.u_max = static_cast<std::int16_t>(tile.w - 1);
        v.v_max = static_cast<std::int16_t>(tile.h - 1);
    }
    const SpriteDraw art{.id = tile.id, .parent = cell, .indexed = tile.indexed};
    if (source.capture)
    {
        CaptureBattleCell(quad, source, art);
    }
    CommitPrimitive(quad, quad.size(), kSpriteIndices.data(), kSpriteIndices.size(), true,
                    source.semi, a.tpage & kTpageMask, a.clut, source.item_key, art);
}

void CompleteSpritePose(const TileSpec& parent, const SpriteQuad& quad, const psx::SpriteCell& cell,
                        std::uint8_t covered)
{
    const auto& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    if (!owner.pose || parent.w != quad[1].x - quad[0].x || parent.h != quad[2].y - quad[0].y ||
        !gpu.present.light_controls.wide_boss_framing || psx::WidescreenVisibleExtraCols() <= 0 ||
        !gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].light)
    {
        return;
    }
    std::array<psx::SpriteExtensionTile, psx::kMaxSpriteExtensions> exts{};
    std::uint8_t legacy = 0;
    const auto count = MatchActiveSpriteExtensions(cell, exts, legacy);
    for (const auto& ext : std::span(exts).first(count))
    {
        if (!(ext.side & covered))
        {
            EmitSpriteLayer(quad, cell, ext, parent);
        }
    }
    covered |= legacy;
    if (gpu.tex_flip_x || gpu.tex_flip_y || (covered & 3U) == 3U)
    {
        return;
    }
    std::array<psx::SpriteCell, psx::kMaxSpriteAttachments> cells;
    const auto pieces = covered ? psx::CompleteSpriteFiltered(owner.pose, cell, cells, covered)
                                : psx::CompleteSprite(owner.pose, cell, cells);
    for (const auto& piece : std::span(cells).first(pieces))
    {
        auto tile = parent;
        tile.x += piece.x;
        tile.y += piece.y;
        tile.tu = piece.u;
        tile.tv = piece.v;
        tile.w = piece.w;
        tile.h = piece.h;
        EmitTileQuad(tile, true);
    }
}

void SubmitRetailCell(SpriteQuad retail, const TileSpec& tile, bool suppress)
{
    if (suppress)
    {
        for (auto& vertex : retail)
        {
            vertex.hidden = {.first = 1U, .last = UINT8_MAX};
        }
    }
    else if (tile.capture)
    {
        CaptureBattleCell(retail, tile, {});
    }
    CommitPrimitive(retail, retail.size(), kSpriteIndices.data(), kSpriteIndices.size(), true,
                    tile.semi, tile.tpage, tile.clut, tile.item_key);
}

bool SubmitHeldPose(GPUContext& gpu, const SpriteQuad& quad, TileSpec& tile)
{
    auto& motion = gpu.motion_state.motion;
    if (gpu.motion_state.replaying)
    {
        if (!motion.replay_suppress)
        {
            return false;
        }
        if (const auto* pose = motion.replay_pose)
        {
            EmitBattlePose(pose->cells, pose->depth);
        }
    }
    else
    {
        tile.capture = ActiveBattlePose(gpu);
        if (!tile.capture || !tile.capture->ready)
        {
            return false;
        }
        const float depth = quad.front().projected.depth;
        gpu.motion_state.frame_replay.RecordSubstitution(*tile.capture, depth,
                                                         gpu.spell_source.revision);
        if (!tile.capture->emitted)
        {
            tile.capture->emitted = true;
            EmitBattlePose(tile.capture->cells, depth);
        }
    }
    SubmitRetailCell(quad, tile, true);
    return true;
}

bool TrySubmitSprite(const SpriteQuad& quad, TileSpec tile)
{
    auto& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    if (SubmitHeldPose(gpu, quad, tile))
    {
        return true;
    }
    if (!tile.capture && (gpu.present.scene_layer != psx::SceneLayer::World ||
                          (!owner.pose && !owner.sprite.active)))
    {
        return false;
    }
    const psx::SpriteCell cell{.u = static_cast<std::uint8_t>(tile.tu),
                               .v = static_cast<std::uint8_t>(tile.tv),
                               .w = static_cast<std::uint8_t>(tile.w),
                               .h = static_cast<std::uint8_t>(tile.h)};
    const auto plan =
        gpu.textures && owner.sprite.active && tile.w <= UINT8_MAX && tile.h <= UINT8_MAX
            ? gpu.textures->ComposeSprite(owner.sprite, cell)
            : psx::SpriteComposition{};
    const auto emit = [&](psx::SpriteLayer layer)
    {
        for (const auto& art : plan.tiles)
        {
            if (art.layer == layer)
            {
                EmitSpriteLayer(quad, cell, art, tile);
            }
        }
    };
    emit(psx::SpriteLayer::Behind);
    SubmitRetailCell(quad, tile, plan.suppress);
    emit(psx::SpriteLayer::Replace);
    emit(psx::SpriteLayer::Front);
    CompleteSpritePose(tile, quad, cell, plan.covered_sides);
    emit(psx::SpriteLayer::Overlay);
    return true;
}

// A mirrored FT4 can reverse either the geometry or the UVs. Both describe the same joint.
bool TrySubmitSpriteQuad(const SpriteQuad& quad, const PolygonFlags& flags, std::uint16_t tpage,
                         std::uint32_t color)
{
    if (!flags.textured || flags.gouraud)
    {
        return false;
    }
    const auto& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    // A vertically mirrored joint can still compose without changing its retail raster flags.
    auto sprite_flags = quad.front().tpage;
    if (!(sprite_flags & kTpageSpriteQuadBit) && owner.sprite.active &&
        gpu.cur_twin == kDefaultTwin)
    {
        sprite_flags = ClassifySpriteQuad(quad, tpage, true);
    }
    if (!(sprite_flags & kTpageSpriteQuadBit) && !gpu.motion_state.motion.replay_suppress)
    {
        return false;
    }
    const auto& [a, b, c, d] = quad;
    const bool clipped = (sprite_flags & kTpageSpriteQuadClippedBit) != 0;
    const bool mirrored = (sprite_flags & kTpageSpriteQuadFlipUBit) != 0;
    const auto offset = owner.offset;
    return TrySubmitSprite(quad, {.x = a.x - offset.x,
                                  .y = a.y - offset.y,
                                  .w = std::abs(b.u - a.u) + clipped,
                                  .h = std::abs(c.v - a.v) + clipped,
                                  .tu = a.u_min + (mirrored && !clipped),
                                  .tv = a.v_min + (!clipped && ((c.v < a.v) != (c.y < a.y))),
                                  .tpage = tpage,
                                  .clut = a.clut,
                                  .color_word = color,
                                  .textured = true,
                                  .semi = flags.semi,
                                  .shade = flags.shade});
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
        if (n_idx == kQuadIndices && TrySubmitSpriteQuad(verts, flags, tpage, packets[0]))
        {
            return at;
        }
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
    std::array<LineVertex, kQuadVertices> vertices{};
    std::array<const void*, kQuadVertices> addresses{};
    auto color = packets[0];
    int at = 1;
    int parsed = 0;
    for (int i = 0; i < points && at < max_len; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        addresses[idx] = &packets[at];
        const auto xy = static_cast<std::uint32_t>(packets[at++]);
        vertices[idx] = {
            static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy)),
            static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift)), color};
        parsed = i + 1;
        if (is_gouraud && i + 1 < points && at < max_len)
        {
            color = packets[at++];
        }
    }
    if (has_pad && at < max_len)
    {
        ++at;
    }
    std::array<PreciseVertex, kQuadVertices> projected{};
    const auto count = static_cast<std::size_t>(parsed);
    bool precise = psx::PrecisionEnabled() &&
                   ActiveGPU().present.scene_layer != psx::SceneLayer::Overlay &&
                   psx::FindProjectedVertices(addresses.data(), count, projected.data());
    for (std::size_t i = 0; precise && i < count; ++i)
    {
        precise = projected[i].packed == *static_cast<const GPUPacketWord*>(addresses[i]) &&
                  std::abs(projected[i].x - vertices[i].x) < kProjectionTolerance &&
                  std::abs(projected[i].y - vertices[i].y) < kProjectionTolerance;
    }
    for (int s = 0; s + 1 < parsed; ++s)
    {
        const auto idx = static_cast<std::size_t>(s);
        EmitLineSegment(vertices[idx], vertices[idx + 1], is_semi,
                        precise ? &projected[idx] : nullptr);
    }
    return at;
}

int PushTile(const GPUPacketWord* packets, int max_len, std::uint8_t code, std::uint16_t item_key)
{
    TileSpec tile{};
    tile.tpage = ActiveGPU().cur_tpage;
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
        ExtendMenuBackdrop(tile);
    }
    return at;
}

}
