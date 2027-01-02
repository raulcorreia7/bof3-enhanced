#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/endian.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/video.h"
#include <lz4.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace platform::gfx
{
using namespace detail;

namespace
{
constexpr std::size_t kPageInfoBytes = 32;
constexpr std::size_t kMaskSizeOffset = 2 * kPageInfoBytes;
constexpr std::size_t kSceneHeader = kMaskSizeOffset + sizeof(std::uint32_t);
constexpr std::size_t kWalkingOffset = 3;
// The old boolean occupies bit zero. Older pages select the common atlas.
constexpr unsigned kAtlasShift = 1U;
static_assert(SceneAtlasCount - 1 <= (UINT8_MAX >> kAtlasShift));
constexpr std::size_t kFrameOffset = 4;
constexpr std::size_t kFootXOffset = 8;
constexpr std::size_t kFootYOffset = 10;
constexpr std::size_t kCamXOffset = 12;
constexpr std::size_t kCamYOffset = 16;
constexpr std::size_t kCamYawOffset = 20;
constexpr std::size_t kClockTickOffset = 24;
constexpr std::size_t kEnvFlagsOffset = 28;
constexpr std::size_t kAreaIdOffset = 29;
constexpr std::size_t kSceneryLimitsOffset = 31;
// Off-screen sentinel for actor positions that the scene header does not carry.
constexpr std::int16_t kNoActorPosition = -1000;

void SavePage(std::uint8_t* info, std::size_t page)
{
    const auto& page_state = ActiveGPU().present.pages[page];
    const auto& field = page_state.environment;
    if (!page_state.light)
    {
        return;
    }
    info[0] = page_state.light;
    info[1] = page_state.light_sources;
    info[2] = static_cast<std::uint8_t>(field.region);
    info[kWalkingOffset] = static_cast<std::uint8_t>(
        (field.walking != 0 ? 1U : 0U) | (static_cast<unsigned>(field.light_atlas) << kAtlasShift));
    core::endian::WriteLe32(info + kFrameOffset, field.frame);
    core::endian::WriteLe16(info + kFootXOffset, static_cast<std::uint16_t>(field.foot_x));
    core::endian::WriteLe16(info + kFootYOffset, static_cast<std::uint16_t>(field.foot_y));
    core::endian::WriteLe32(info + kCamXOffset, std::bit_cast<std::uint32_t>(field.cam_x));
    core::endian::WriteLe32(info + kCamYOffset, std::bit_cast<std::uint32_t>(field.cam_y));
    core::endian::WriteLe32(info + kCamYawOffset, std::bit_cast<std::uint32_t>(field.cam_yaw));
    core::endian::WriteLe32(info + kClockTickOffset, field.clock_tick);
    info[kEnvFlagsOffset] = field.flags;
    core::endian::WriteLe16(info + kAreaIdOffset, field.area_id);
    info[kSceneryLimitsOffset] = field.scenery_limits;
}

void DecodePage(const std::uint8_t* info, DisplayPageState& page_state)
{
    page_state.light = info[0] != 0 && info[2] <= SceneOutdoorBattle;
    page_state.light_sources = info[1] != 0;
    if (page_state.light)
    {
        FieldEnvironment env{};
        env.region = static_cast<SceneEnvironment>(info[2]);
        env.frame = core::endian::ReadLe32(info + kFrameOffset);
        env.foot_x = static_cast<std::int16_t>(core::endian::ReadLe16(info + kFootXOffset));
        env.foot_y = static_cast<std::int16_t>(core::endian::ReadLe16(info + kFootYOffset));
        env.walking = info[kWalkingOffset] & 1U;
        const auto atlas = info[kWalkingOffset] >> kAtlasShift;
        if (atlas < SceneAtlasCount)
        {
            env.light_atlas = static_cast<std::uint16_t>(atlas);
        }
        env.cam_x = std::bit_cast<float>(core::endian::ReadLe32(info + kCamXOffset));
        env.cam_y = std::bit_cast<float>(core::endian::ReadLe32(info + kCamYOffset));
        env.cam_yaw = std::bit_cast<float>(core::endian::ReadLe32(info + kCamYawOffset));
        env.clock_tick = core::endian::ReadLe32(info + kClockTickOffset);
        env.flags = info[kEnvFlagsOffset];
        env.area_id = core::endian::ReadLe16(info + kAreaIdOffset);
        env.scenery_limits = info[kSceneryLimitsOffset];
        env.active_actor_x = env.active_actor_y = kNoActorPosition;
        env.target_actor_x = env.target_actor_y = kNoActorPosition;
        page_state.SetEnvironment(env);
    }
}

// Canonical VRAM includes the center and its game UI. The visible side
// columns live in a separate render target. Keep the two draw banks at one
// logical pixel per dot so a save can cross render scales and GPU adapters.
constexpr auto kPackedScene = std::uint32_t{1} << 31U;
constexpr auto kPackedDepth = std::uint32_t{1} << 30U;
constexpr auto kPackedWorld = std::uint32_t{1} << 29U;
constexpr int kProjectionWords = 3;
constexpr std::size_t kDepthViewBytes = kProjectionWords * sizeof(float);
constexpr std::size_t kDepthHeader = kDepthViewBytes * 2;
constexpr int kMaxWidth = kWideBaseWidth + 2 * psx::kMaxWidescreenRenderExtraCols;

std::size_t SceneBytes(int width)
{
    return static_cast<std::size_t>(width) * kWideBaseHeight * kRgbaBytesPerPixel;
}

// The page can be shown before the first guest redraw. Record the world
// anchors which cannot be inferred from its flat mask, including lamps
// whose glass and mount arrived in different texture batches. Counts on
// disk use one byte. Never persist host pointers, padding or draw offsets.
constexpr auto kPackedAnchors = std::uint32_t{1} << 28U;
using PagePair = std::array<DisplayPageState, 2>;
// Wire bounds in bytes. A light and its separate post take at most 60 bytes.
constexpr std::size_t kAnchorBudget =
    2U * (32U + 16U * SCENE_MAX_BATTLE_COMBATANTS + 60U * FixtureList::kCapacity + 13U +
          16U * FieldCaster::kCapacity);

template <std::integral T> bool AnchorValue(std::vector<std::uint8_t>& bytes, T value)
{
    core::endian::AppendLe(bytes, value);
    return true;
}

bool AnchorValue(std::vector<std::uint8_t>& bytes, float value)
{
    return AnchorValue(bytes, std::bit_cast<std::uint32_t>(value));
}

template <std::integral T> bool AnchorValue(core::endian::ByteReader& reader, T& value)
{
    return reader.ReadLe(value);
}

bool AnchorValue(core::endian::ByteReader& reader, float& value)
{
    return reader.ReadF32Le(value) && std::isfinite(value);
}

// One wire order for both directions. Fixtures are already collected into
// the display page, so their original batch indices have no meaning here.
template <class Stream, class Page> bool TransferAnchors(Stream& stream, Page& page)
{
    if (!page.light)
    {
        return true;
    }
    const auto fields = [&](auto&... values) { return (AnchorValue(stream, values) && ...); };
    auto& env = page.environment;
    auto count = static_cast<std::uint8_t>(page.fixtures.count);
    auto posts = static_cast<std::uint8_t>(page.post_count);
    if (!fields(env.foot_view_z, env.active_bmagic_id, env.active_actor_x, env.active_actor_y,
                env.active_actor_view_z, env.target_actor_x, env.target_actor_y,
                env.target_actor_view_z, env.active_ability_id, env.active_element_mask,
                env.battle_visual_flags, env.combatant_count, count, posts) ||
        env.combatant_count > SCENE_MAX_BATTLE_COMBATANTS || count > page.fixtures.lights.size() ||
        posts > page.posts.size())
    {
        return false;
    }
    for (auto& actor : std::span{env.combatants}.first(env.combatant_count))
    {
        if (!fields(actor.screen_x, actor.screen_y, actor.status_flags, actor.aura_flags,
                    actor.form_or_stat_hint, actor.view_z))
        {
            return false;
        }
    }
    for (auto& light : std::span{page.fixtures.lights}.first(count))
    {
        if (!fields(light.id, light.x, light.y, light.view_z, light.radius, light.strength,
                    light.color, light.foot.x, light.foot.y, light.foot.depth, light.post_owner))
        {
            return false;
        }
    }
    for (auto& post : std::span{page.posts}.first(posts))
    {
        if (!fields(post.id, post.foot.x, post.foot.y, post.foot.depth))
        {
            return false;
        }
    }
    if constexpr (std::same_as<Stream, core::endian::ByteReader>)
    {
        page.fixtures.count = count;
        page.post_count = posts;
    }
    return true;
}

// Optional tail after both pages' original anchors. Motion indices are only
// meaningful during a draw. A restored mask corresponds to the settled pose.
template <class Stream, class Pages> bool TransferCasters(Stream& stream, Pages& pages)
{
    for (auto& page : pages)
    {
        if (!page.light)
        {
            continue;
        }
        auto count = static_cast<std::uint8_t>(
            page.caster_count <= page.casters.size() ? page.caster_count : 0U);
        auto& axis = page.environment.camera.world_from_view[2];
        if (!AnchorValue(stream, count) || count > page.casters.size() ||
            !AnchorValue(stream, axis[0]) || !AnchorValue(stream, axis[1]) ||
            !AnchorValue(stream, axis[2]))
        {
            return false;
        }
        for (auto& caster : std::span{page.casters}.first(count))
        {
            auto& foot = caster.foot;
            if (!AnchorValue(stream, foot.x) || !AnchorValue(stream, foot.y) ||
                !AnchorValue(stream, foot.depth) || !AnchorValue(stream, caster.half_width) ||
                !AnchorValue(stream, caster.height) || foot.depth <= 1.0F)
            {
                return false;
            }
        }
        if constexpr (std::same_as<Stream, core::endian::ByteReader>)
        {
            page.caster_count = count;
        }
    }
    return true;
}

enum class FieldTransfer : std::uint8_t
{
    Capture,
    Restore
};

bool CopyFieldColor(FieldTransfer transfer, int width, bool full)
{
    auto& targets = ActiveGPU().targets;
    const int scale = static_cast<int>(targets.wide_target_scale);
    if (scale <= 0 || !targets.wide_target || !targets.wide_dst ||
        !std::cmp_equal(targets.wide_target_w, width * scale) ||
        !std::cmp_equal(targets.wide_target_h, kWideBaseHeight * scale))
    {
        return false;
    }
    // A separate guest HUD owns the center. In that case the saved sides
    // are contiguous, and neither restore blit may discard the other side.
    const int strips = full ? 1 : 2;
    const int span = full ? width : (width - kWideBaseWidth) / 2;
    for (int i = 0; i < strips; ++i)
    {
        const SDL_Rect wide{i * (width - span) * scale, 0, span * scale, kWideBaseHeight * scale};
        const SDL_Rect packed{i * span, 0, span, kWideBaseHeight};
        if (transfer == FieldTransfer::Restore)
        {
            BlitTexture(targets.wide_dst.Get(), packed, targets.wide_target.Get(), wide, full,
                        true);
        }
        else
        {
            BlitTexture(targets.wide_target.Get(), wide, targets.wide_dst.Get(), packed, i == 0,
                        true);
        }
    }
    return true;
}

// A restored scene has no new geometry until the next draw. Keep the two
// depth pages and their own lens, independent of the current UI camera.
std::size_t DepthBytes(int width)
{
    return kDepthHeader + static_cast<std::size_t>(width) * kWideBaseHeight * sizeof(std::uint16_t);
}

bool SaveDepth(std::size_t offset, int width)
{
    auto& gpu = ActiveGPU();
    const auto& depth = PostPass(PostSlot::SceneDepth);
    const auto valid = [](const auto& page)
    {
        return page.light && page.scene_depth && page.projection_valid &&
               page.projection_focal > 0.0F;
    };
    if (!depth.target || depth.target_format != SDL_GPU_TEXTUREFORMAT_R16_FLOAT ||
        !std::cmp_equal(depth.target_w, width) ||
        !std::cmp_equal(depth.target_h, kWideBaseHeight) ||
        !(valid(gpu.present.pages[0]) || valid(gpu.present.pages[1])))
    {
        return false;
    }
    auto& raw = gpu.targets.vram_rgba_scratch;
    raw.resize(offset + DepthBytes(width));
    auto* head = raw.data() + offset;
    if (!DownloadTextureRegion(depth.target.Get(), 0, 0, width, kWideBaseHeight,
                               head + kDepthHeader, sizeof(std::uint16_t)))
    {
        raw.resize(offset);
        return false;
    }
    const auto page_bytes = (DepthBytes(width) - kDepthHeader) / 2;
    for (std::size_t page = 0; page < gpu.present.pages.size(); ++page)
    {
        auto* p = head + page * kDepthViewBytes;
        const auto& view = gpu.present.pages[page];
        if (!valid(view))
        {
            std::memset(p, 0, kDepthViewBytes);
            std::memset(head + kDepthHeader + page * page_bytes, 0, page_bytes);
            continue;
        }
        core::endian::WriteLe32(p, std::bit_cast<std::uint32_t>(view.projection_focal));
        core::endian::WriteLe32(p + sizeof(float),
                                std::bit_cast<std::uint32_t>(view.projection_cx));
        core::endian::WriteLe32(p + 2 * sizeof(float),
                                std::bit_cast<std::uint32_t>(view.projection_cy));
    }
    return true;
}

bool SavePresentation(std::vector<std::uint8_t>& out, std::size_t mask_bytes)
{
    auto& gpu = ActiveGPU();
    const int width = WideLogicalWidth();
    const int side_width = width - kWideBaseWidth;
    auto& raw = gpu.targets.vram_rgba_scratch;
    const bool full = side_width > 0 && !gpu.present.pages[0].HasOverlayLayers() &&
                      !gpu.present.pages[1].HasOverlayLayers();
    if (side_width > 0)
    {
        if (!WidePresentActive() || !EnsureWideDst())
        {
            return false;
        }
        auto* cmd = static_cast<SDL_GPUCommandBuffer*>(AcquireCmd());
        if (!cmd)
        {
            return false;
        }
        ResolvePresentedMsaaTarget(cmd, false, true);
        if (!CopyFieldColor(FieldTransfer::Capture, width, full))
        {
            return false;
        }
        const int pitch = full ? width : side_width;
        raw.resize(mask_bytes + SceneBytes(pitch));
        if (!DownloadTextureRegion(gpu.targets.wide_dst.Get(), 0, 0, pitch, kWideBaseHeight,
                                   raw.data() + mask_bytes))
        {
            return false;
        }
    }
    const bool depth = mask_bytes != 0 && SaveDepth(raw.size(), width);
    const bool anchors = mask_bytes != 0;
    if (anchors)
    {
        raw.reserve(raw.size() + kAnchorBudget);
        for (const auto& page : gpu.present.pages)
        {
            if (!TransferAnchors(raw, page))
            {
                return false;
            }
        }
        const auto has_pose = [](const auto& page)
        {
            return page.light && page.caster_count > 0U && page.caster_count <= page.casters.size();
        };
        if (std::ranges::any_of(gpu.present.pages, has_pose) &&
            !TransferCasters(raw, gpu.present.pages))
        {
            return false;
        }
    }
    if (!anchors && side_width <= 0)
    {
        return false;
    }
    // A wide save must fit the previous uncompressed light mask allowance.
    // Incompressible art may lose this optional cache, never console state.
    const std::size_t limit = SceneBytes(width);
    out.resize(kSceneHeader + limit);
    const int used = LZ4_compress_default(reinterpret_cast<const char*>(raw.data()),
                                          reinterpret_cast<char*>(out.data() + kSceneHeader),
                                          static_cast<int>(raw.size()), static_cast<int>(limit));
    if (used <= 0)
    {
        return false;
    }
    core::endian::WriteLe32(out.data() + kMaskSizeOffset,
                            kPackedScene | (depth ? kPackedDepth : 0U) |
                                (full ? kPackedWorld : 0U) | (anchors ? kPackedAnchors : 0U) |
                                static_cast<std::uint32_t>(width));
    out.resize(kSceneHeader + static_cast<std::size_t>(used));
    return true;
}

bool UploadScene(SDL_GPUTexture* dst, std::span<const std::uint8_t> bytes, int width)
{
    if (!dst || bytes.empty() || bytes.size() > 2 * kVRAMBytes)
    {
        return false;
    }
    // A 4:1 frame with the rotation guard can exceed one VRAM transfer.
    // Split only that case at the PS1 display-page boundary.
    const int bands = bytes.size() > kVRAMBytes ? 2 : 1;
    const int height = kWideBaseHeight / bands;
    const auto size = static_cast<Uint32>(bytes.size() / static_cast<unsigned>(bands));
    for (int y = 0; y < kWideBaseHeight; y += height)
    {
        Uint32 offset = 0;
        auto* mapped = MapUploadTransfer(size, offset);
        if (!mapped)
        {
            return false;
        }
        std::memcpy(mapped, bytes.data(), size);
        auto& resources = ActiveGPU().res;
        SDL_UnmapGPUTransferBuffer(resources.device.get(), resources.upload_transfer.Get());
        if (!UploadTransferToTexture(dst, offset, static_cast<Uint32>(width),
                                     {0, y, width, height}))
        {
            return false;
        }
        bytes = bytes.subspan(size);
    }
    return true;
}

void RestoreDepth(std::span<const std::uint8_t> data, int width)
{
    auto& gpu = ActiveGPU();
    if (data.empty() || !gpu.targets.scene_depth_mrt_supported ||
        gpu.targets.scene_depth_format != SDL_GPU_TEXTUREFORMAT_R16_FLOAT)
    {
        return;
    }
    auto* target = EnsurePostTarget(PostPass(PostSlot::SceneDepth), static_cast<unsigned>(width),
                                    kWideBaseHeight, gpu.targets.scene_depth_format);
    if (!UploadScene(target, data.subspan(kDepthHeader), width))
    {
        return;
    }
    for (std::size_t page = 0; page < gpu.present.pages.size(); ++page)
    {
        auto& view = gpu.present.pages[page];
        const auto* p = data.data() + page * kDepthViewBytes;
        const float focal = std::bit_cast<float>(core::endian::ReadLe32(p));
        const float cx = std::bit_cast<float>(core::endian::ReadLe32(p + sizeof(float)));
        const float cy = std::bit_cast<float>(core::endian::ReadLe32(p + 2 * sizeof(float)));
        constexpr float kMaxCenter = 32769.0F;
        if (view.light && focal > 0 && focal <= UINT16_MAX && std::abs(cx) <= kMaxCenter &&
            std::abs(cy) <= kMaxCenter)
        {
            view.projection_valid = true;
            view.scene_depth = true;
            view.projection_focal = focal;
            view.projection_cx = cx;
            view.projection_cy = cy;
        }
    }
}

void RestoreFieldColor(std::span<const std::uint8_t> bytes, int width, bool full)
{
    auto& gpu = ActiveGPU();
    if (gpu.display_rgb24 || width != WideLogicalWidth())
    {
        return;
    }
    const auto old_aspect = gpu.present.scene_aspect;
    gpu.present.scene_aspect.OnWorldLease(gpu.present.guest_draw_tick);
    const int side_width = width - kWideBaseWidth;
    if (!EnsureWideTarget() || !EnsureWideDst() ||
        !UploadScene(gpu.targets.wide_dst.Get(), bytes, full ? width : side_width) ||
        !CopyFieldColor(FieldTransfer::Restore, width, full))
    {
        gpu.present.scene_aspect = old_aspect;
        return;
    }
    auto& t = gpu.targets;
    t.wide_msaa_dirty_rect = {0, 0, static_cast<int>(t.wide_target_w),
                              static_cast<int>(t.wide_target_h)};
    t.wide_msaa_needs_resolve = false;
}
}

void Sdl3VideoBackend::CaptureScene(std::vector<std::uint8_t>& out)
{
    out.clear();
    auto& gpu = ActiveGPU();
    const auto& mask = PostPass(PostSlot::LightMask);
    const int width = WideLogicalWidth();
    const bool lit = gpu.LightingEnabled() && mask.target && std::cmp_equal(mask.target_w, width) &&
                     std::cmp_equal(mask.target_h, kWideBaseHeight) &&
                     (gpu.present.pages[0].light || gpu.present.pages[1].light);
    if (!lit && (width == kWideBaseWidth || !WidePresentActive()))
    {
        return;
    }
    out.resize(kSceneHeader);
    auto& raw = gpu.targets.vram_rgba_scratch;
    std::size_t mask_bytes = 0;
    if (lit)
    {
        const auto bytes = SceneBytes(width);
        raw.resize(bytes);
        if (DownloadTextureRegion(mask.target.Get(), 0, 0, width, kWideBaseHeight, raw.data()))
        {
            mask_bytes = bytes;
            for (std::size_t page = 0; page < gpu.present.pages.size(); ++page)
            {
                SavePage(out.data() + (page * kPageInfoBytes), page);
                if (!gpu.present.pages[page].light)
                {
                    std::memset(raw.data() + page * (bytes / 2), 0, bytes / 2);
                }
            }
        }
    }
    if (SavePresentation(out, mask_bytes))
    {
        return;
    }
    if (mask_bytes == 0)
    {
        out.clear();
        return;
    }
    out.resize(kSceneHeader + mask_bytes);
    core::endian::WriteLe32(out.data() + kMaskSizeOffset, static_cast<std::uint32_t>(mask_bytes));
    std::memcpy(out.data() + kSceneHeader, raw.data(), mask_bytes);
}

void Sdl3VideoBackend::RestoreScene(std::span<const std::uint8_t> data)
{
    if (data.size() < kSceneHeader)
    {
        return;
    }
    auto& gpu = ActiveGPU();
    const std::uint32_t saved = core::endian::ReadLe32(data.data() + kMaskSizeOffset);
    const int width = WideLogicalWidth();
    const auto bytes = SceneBytes(width);
    PagePair pages{};
    DecodePage(data.data(), pages[0]);
    DecodePage(data.data() + kPageInfoBytes, pages[1]);
    std::span<const std::uint8_t> depth{};
    auto pixels = data.subspan(kSceneHeader);
    if ((saved & kPackedScene) != 0U)
    {
        if (width < kWideBaseWidth || width > kMaxWidth ||
            !std::cmp_equal(saved & ~(kPackedScene | kPackedDepth | kPackedWorld | kPackedAnchors),
                            width) ||
            pixels.empty() || pixels.size() > bytes)
        {
            return;
        }
        const auto mask_bytes = data[0] || data[kPageInfoBytes] ? bytes : 0U;
        auto& raw = gpu.targets.vram_rgba_scratch;
        const bool full = (saved & kPackedWorld) != 0U;
        const auto color_bytes = SceneBytes(full ? width : width - kWideBaseWidth);
        const auto depth_bytes = (saved & kPackedDepth) != 0U ? DepthBytes(width) : 0U;
        const bool anchors = (saved & kPackedAnchors) != 0U;
        const auto image_bytes = mask_bytes + color_bytes + depth_bytes;
        if (!image_bytes || (!mask_bytes && (anchors || depth_bytes)))
        {
            return;
        }
        raw.resize(image_bytes + (anchors ? kAnchorBudget : 0U));
        const auto n = LZ4_decompress_safe(
            reinterpret_cast<const char*>(pixels.data()), reinterpret_cast<char*>(raw.data()),
            static_cast<int>(pixels.size()), static_cast<int>(raw.size()));
        if (std::cmp_less(n, image_bytes) || (!anchors && !std::cmp_equal(n, image_bytes)))
        {
            return;
        }
        raw.resize(static_cast<std::size_t>(n));
        if (anchors)
        {
            core::endian::ByteReader reader{std::span{raw}.subspan(image_bytes)};
            if (!TransferAnchors(reader, pages[0]) || !TransferAnchors(reader, pages[1]) ||
                (reader.Remaining() != 0 && !TransferCasters(reader, pages)) ||
                reader.Remaining() != 0)
            {
                return;
            }
        }
        pixels = std::span{raw}.first(image_bytes);
        if (color_bytes)
        {
            RestoreFieldColor(pixels.subspan(mask_bytes, color_bytes), width, full);
        }
        depth = pixels.last(depth_bytes);
        pixels = pixels.first(mask_bytes);
    }
    else
    {
        if (saved == 0 || pixels.size() < saved)
        {
            return;
        }
        if (saved < pixels.size())
        {
            psx::RestoreSceneOwners(pixels.subspan(saved));
        }
        pixels = pixels.first(saved);
    }
    if (!gpu.LightingEnabled() || pixels.size() != bytes)
    {
        return;
    }
    // A cold restore can precede the first world draw and its depth-format negotiation.
    auto& mask = PostPass(PostSlot::LightMask);
    PrepareLightPipeline(mask);
    auto* target = EnsurePostTarget(mask, static_cast<unsigned>(width), kWideBaseHeight);
    if (UploadScene(target, pixels, width))
    {
        ClearLightingGatherCache(gpu);
        gpu.present.pending_world_env.reset();
        gpu.present.pages = pages;
        RestoreDepth(depth, width);
        ResetTransientSceneEffects(gpu);
    }
}

namespace detail
{

bool EnsureCompareRefTarget(Uint32 sc_w, Uint32 sc_h, SDL_GPUTextureFormat fmt)
{
    auto& t = ActiveGPU().targets;
    if (t.compare_ref_tex && t.compare_ref_w == sc_w && t.compare_ref_h == sc_h &&
        t.compare_ref_fmt == fmt)
    {
        return true;
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    t.compare_ref_tex.Reset(dev, CreateFrameTexture2D(dev, sc_w, sc_h, fmt, SDL_GPU_SAMPLECOUNT_1,
                                                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                                          SDL_GPU_TEXTUREUSAGE_SAMPLER));
    if (!t.compare_ref_tex)
    {
        t.compare_ref_w = 0U;
        t.compare_ref_h = 0U;
        t.compare_ref_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
        return false;
    }
    t.compare_ref_w = sc_w;
    t.compare_ref_h = sc_h;
    t.compare_ref_fmt = fmt;
    return true;
}

void BlitCompareRefLeftSlice(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                             Uint32 sc_h) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    const auto& t = gpu.targets;
    if (!t.compare_split_active || !t.compare_ref_tex || t.compare_ref_w != sc_w ||
        t.compare_ref_h != sc_h || sc_w == 0U || sc_h == 0U)
    {
        return;
    }
    const SDL_Rect& dst = gpu.present.last_dst_rect;
    const int vx = dst.w > 0 ? std::clamp(dst.x, 0, static_cast<int>(sc_w)) : 0;
    const int vw =
        dst.w > 0 ? std::min(dst.w, static_cast<int>(sc_w) - vx) : static_cast<int>(sc_w);
    const int vy = dst.h > 0 ? std::clamp(dst.y, 0, static_cast<int>(sc_h)) : 0;
    const int vh =
        dst.h > 0 ? std::min(dst.h, static_cast<int>(sc_h) - vy) : static_cast<int>(sc_h);
    const float clamped_split = std::clamp(t.compare_split_x, 0.05F, 0.95F);
    const int split_px = std::clamp(
        vx + static_cast<int>(std::lround(clamped_split * static_cast<float>(vw))), vx, vx + vw);
    if (split_px <= vx || vh <= 0)
    {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source.texture = t.compare_ref_tex.Get();
    blit.source.x = static_cast<Uint32>(vx);
    blit.source.y = static_cast<Uint32>(vy);
    blit.source.w = static_cast<Uint32>(split_px - vx);
    blit.source.h = static_cast<Uint32>(vh);
    blit.destination.texture = swapchain;
    blit.destination.x = static_cast<Uint32>(vx);
    blit.destination.y = static_cast<Uint32>(vy);
    blit.destination.w = static_cast<Uint32>(split_px - vx);
    blit.destination.h = static_cast<Uint32>(vh);
    blit.load_op = SDL_GPU_LOADOP_LOAD;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
}

} // namespace detail

void CaptureCompareRefFrame() noexcept
{
    auto& t = ActiveGPU().targets;
    if (ActiveGPU().res.device)
    {
        t.compare_ref_capture_pending = true;
    }
}

void SetCompareSplitOverlay(bool active, float split_x) noexcept
{
    auto& t = ActiveGPU().targets;
    t.compare_split_active = active;
    t.compare_split_x = std::clamp(split_x, 0.05F, 0.95F);
}

void ReleaseCompareRefFrame() noexcept
{
    auto& t = ActiveGPU().targets;
    t.compare_split_active = false;
    t.compare_ref_capture_pending = false;
    t.compare_ref_tex.Reset();
    t.compare_ref_w = 0U;
    t.compare_ref_h = 0U;
    t.compare_ref_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
}

} // namespace platform::gfx
