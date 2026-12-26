#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/log/log.h"
#include "base/math/endian.h"
#include "base/math/hash.h"
#include "base/math/math.h"
#include "base/os/cpu.h"
#include "internal.h"
#include "platform/video/simd_dispatch.h"
#include "platform/video/video.h"
#include "platform/video/widescreen.h"
#include "platform/window/host.h"
#include <SDL3/SDL_cpuinfo.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
  #include <immintrin.h>
#elif defined(__ARM_NEON)
  #include <arm_neon.h>
#endif

namespace platform::gfx
{
namespace detail
{
namespace
{
GPUTextureHandle CreateVRAMTexture(unsigned width, unsigned height, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    return {dev, CreateTexture2D(dev, width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, usage)};
}

bool EnsureMotionTargets(FieldMotion& motion)
{
    const unsigned w = motion.width * motion.scale;
    const unsigned h = kWideBaseHeight * motion.scale;
    if (!motion.target)
    {
        motion.target = CreateVRAMTexture(
            w, h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    }
    if (!motion.dst)
    {
        motion.dst = CreateVRAMTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    }
    if (motion.samples == SDL_GPU_SAMPLECOUNT_1)
    {
        return motion.target && motion.dst;
    }
    if (!motion.msaa_target)
    {
        auto* device = ActiveGPU().res.device.get();
        motion.msaa_target.Reset(device, CreateMsaaTexture2D(device, w, h,
                                                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                             motion.samples));
        motion.msaa_dirty_rect = {0, 0, static_cast<int>(w), static_cast<int>(h)};
        motion.msaa_needs_resolve = false;
    }
    if (!motion.msaa_dst && motion.msaa_target)
    {
        auto* device = ActiveGPU().res.device.get();
        motion.msaa_dst.Reset(
            device, CreateMsaaTexture2D(device, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                        motion.samples, SDL_GPU_TEXTUREUSAGE_SAMPLER));
    }
    return motion.target && motion.dst && motion.msaa_target;
}

bool IsFieldPageClear(const GPUContext& gpu, const SDL_Rect& area) noexcept
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    return gpu.motion_state.motion.queued_tick != 0U && gpu.disp_on && !gpu.display_rgb24 &&
           gpu.disp_x == 0 && gpu.disp_w == kWideBaseWidth && gpu.disp_h == kPageHeight &&
           area.x == 0 && area.w == kWideBaseWidth && area.h == kPageHeight &&
           (area.y == 0 || area.y == kPageHeight) && area.y + gpu.disp_y == kPageHeight &&
           gpu.motion_state.motion.queued_tick == CurrentVideoTick();
}

void ResetMotionFrameState(FieldMotion& motion)
{
    motion.draw_tick = motion.queued_tick;
    motion.queued_tick = 0;
    motion.prev_camera = motion.cur_camera;
    motion.cur_camera = motion.queued_camera;
    motion.prev_epoch = motion.cur_epoch;
    if (motion.queued_camera.valid)
    {
        motion.cur_epoch = motion.queued_camera.epoch;
    }
    motion.queued_camera = {};
    motion.tracking = true;
    motion.in_overlay_layer = false;
    motion.tracked = 0;
    motion.matched = 0;
    motion.moved = 0;
    std::swap(motion.previous, motion.current);
    motion.current.Begin();
    motion.vertices.reserve(kMaxVertices);
    motion.batch_deltas.clear();
    motion.fractional.valid = false;
    motion.fractional.has_light_mask = false;
    motion.fractional.has_camera_pair = false;
    motion.fractional.cam_pair_cached = false;
    motion.fractional.prev_camera = {};
    motion.fractional.cur_camera = {};
    motion.fractional.vertices.clear();
    motion.fractional.deltas.clear();
    motion.fractional.indices.clear();
    motion.fractional.runs.clear();
    motion.fractional.tex_runs.clear();
    motion.fractional.battle_actor_runs.clear();
    motion.fractional.batches.clear();
    motion.rendered_alpha = -1.0F;
    motion.target_is_midpoint = false;
}

void ResetMotionTargets(FieldMotion& motion, unsigned width, unsigned scale,
                        SDL_GPUSampleCount samples) noexcept
{
    motion.msaa_target.Reset();
    motion.msaa_dst.Reset();
    motion.msaa_dirty_rect = {0, 0, 0, 0};
    motion.msaa_needs_resolve = false;
    motion.target.Reset();
    motion.dst.Reset();
    motion.samples = samples;
    motion.width = width;
    motion.scale = scale;
}

void QueueMsaaSeed(SDL_GPUTexture* resolved, SDL_GPUTexture* msaa, unsigned width, unsigned height,
                   SDL_Rect& dirty, bool pending, const SDL_Rect& area)
{
    if (msaa == nullptr)
    {
        return;
    }
    // A clear and a distant palette upload can bracket a live display page. Until resolve,
    // the pixels between those writes are newer in the multisample target.
    if (pending && dirty.w > 0 && dirty.h > 0)
    {
        const SDL_Rect bounds = UnionRect(dirty, area);
        SDL_Rect overlap{};
        const int shared =
            SDL_GetRectIntersection(&dirty, &area, &overlap) ? overlap.w * overlap.h : 0;
        if (bounds.w * bounds.h > dirty.w * dirty.h + area.w * area.h - shared)
        {
            SeedMsaaTargetRect(AcquireCmd(), resolved, msaa, width, height, dirty);
        }
    }
    MarkMsaaDirtyRect(dirty, area);
}

void QueueDisplaySeed(const SDL_Rect& area)
{
    auto& targets = ActiveGPU().targets;
    const unsigned scale = ActiveRenderScale();
    QueueMsaaSeed(targets.display_nx.Get(), targets.msaa_target.Get(), kVRAMWidth * scale,
                  kVRAMHeight * scale, targets.msaa_dirty_rect, targets.msaa_needs_resolve, area);
}

void QueueWideSeed(const SDL_Rect& area)
{
    auto& targets = ActiveGPU().targets;
    QueueMsaaSeed(targets.wide_target.Get(), targets.wide_msaa_target.Get(), targets.wide_target_w,
                  targets.wide_target_h, targets.wide_msaa_dirty_rect,
                  targets.wide_msaa_needs_resolve, area);
}

void InitFractionalFrame(FieldMotion& motion, const GPUContext& gpu, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b) noexcept
{
    if (gpu.motion_state.motion_interpolation_mode <
        static_cast<int>(MotionInterpolationMode::Smooth))
    {
        return;
    }
    motion.fractional.valid = true;
    motion.fractional.clear_r = r;
    motion.fractional.clear_g = g;
    motion.fractional.clear_b = b;
    motion.fractional.extra_cols = psx::WidescreenHostExtraCols();
    motion.fractional.tex_cache_gen = gpu.tex_cache.tex_scale_generation;
    motion.fractional.prev_camera = motion.prev_camera;
    motion.fractional.cur_camera = motion.cur_camera;
    motion.fractional.has_camera_pair = motion.prev_camera.valid && motion.cur_camera.valid &&
                                        motion.prev_camera.epoch == motion.cur_camera.epoch;
    motion.fractional.cam_pair_cached = false;
}

void BeginFieldPage(const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    auto& gpu = ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    if (!IsFieldPageClear(gpu, area))
    {
        return;
    }
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    const unsigned scale =
        WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale();
    const auto samples = gpu.targets.msaa_target || gpu.targets.wide_msaa_target
                             ? gpu.res.msaa_pipe_samples
                             : SDL_GPU_SAMPLECOUNT_1;
    const bool same_size =
        motion.width == width && motion.scale == scale && motion.samples == samples;
    const bool epoch_cut = motion.queued_camera.valid && motion.cur_camera.valid &&
                           motion.queued_camera.epoch != motion.cur_epoch;
    motion.rendering = same_size && !epoch_cut && motion.queued_continuous &&
                       motion.page == gpu.disp_y && motion.draw_tick + 2U == motion.queued_tick;
    ResetMotionFrameState(motion);
    motion.page = area.y;
    if (!same_size)
    {
        ResetMotionTargets(motion, width, scale, samples);
    }
    if (!motion.rendering || !EnsureMotionTargets(motion))
    {
        motion.rendering = false;
        return;
    }
    InitFractionalFrame(motion, gpu, r, g, b);
    const SDL_Rect clear_rect =
        ScaleRect(WideScissorRect(area, psx::WidescreenHostExtraCols()), scale);
    FillTargetRect(motion.target.Get(), width * scale, kWideBaseHeight * scale, clear_rect, r, g,
                   b);
    QueueMsaaSeed(motion.target.Get(), motion.msaa_target.Get(), width * scale,
                  kWideBaseHeight * scale, motion.msaa_dirty_rect, motion.msaa_needs_resolve,
                  clear_rect);
}

GPUSamplerHandle CreateClampedSampler(SDL_GPUFilter filter)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    const bool aniso_supported = ActiveGPU().present.feature_caps.device_features.anisotropy;
    const SamplerAnisotropyState aniso =
        ResolveSamplerAnisotropy(filter == SDL_GPU_FILTER_LINEAR, aniso_supported);
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.enable_anisotropy = aniso.enabled;
    info.max_anisotropy = aniso.max_anisotropy;
    return {dev, SDL_CreateGPUSampler(dev, &info)};
}

bool CreateVRAMAndSampler()
{
    const SDL_GPUTextureUsageFlags rw_usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ActiveGPU().targets.vram_1x = CreateVRAMTexture(kVRAMWidth, kVRAMHeight, rw_usage);
    ActiveGPU().targets.vram_sample =
        CreateVRAMTexture(kVRAMWidth, kVRAMHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ActiveGPU().res.sampler = CreateClampedSampler(SDL_GPU_FILTER_NEAREST);
    ActiveGPU().res.linear_sampler = CreateClampedSampler(SDL_GPU_FILTER_LINEAR);
    ReleaseRgb24Shadow();
    ClearUploadCache();
    if (ActiveGPU().present.texture_scale > 0 || ActiveGPU().display_rgb24)
    {
        ActiveGPU().targets.rgb24_shadow.assign(kVRAMPixels, 0U);
        ActiveGPU().targets.rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
    }
    return ActiveGPU().targets.vram_1x && ActiveGPU().targets.vram_sample &&
           ActiveGPU().res.sampler && ActiveGPU().res.linear_sampler;
}

unsigned ClampInternalRes(unsigned requested)
{
    unsigned scale = core::Clamp(requested, 1U, kMaxInternalRes);
    const unsigned max_dim =
        static_cast<unsigned>((psx::WidescreenHostExtraCols() > 0 && CanDropDisplayTargetsForWide())
                                  ? std::max(kVRAMWidth, WideLogicalWidth())
                                  : kVRAMWidth);
    const unsigned tex_limit = EffectiveMaxTextureDim();
    while (scale > 1U && max_dim * scale > tex_limit)
    {
        --scale;
    }
    return scale;
}

unsigned ResolveTargetInternalRes()
{
    const GPUContext& gpu = ActiveGPU();
    if (gpu.present.pending_internal_res == PSYZ_INTERNAL_RES_AUTO)
    {
        int px_w = gpu.present.win_w;
        int px_h = gpu.present.win_h;
        if (!gpu.res.headless_mode && gpu.res.window != nullptr)
        {
            int phys_w = 0;
            int phys_h = 0;
            if (SDL_GetWindowSizeInPixels(gpu.res.window, &phys_w, &phys_h) && phys_w > 0 &&
                phys_h > 0)
            {
                px_w = phys_w;
                px_h = phys_h;
            }
        }
        const PresentRect safe = DrawableSafeArea(px_w, px_h);
        const unsigned auto_scale = ResolveAutoInternalResScale(
            safe.w, safe.h, EffectiveDisplayWidth(), gpu.disp_h, gpu.present.present_aspect_mode,
            AutoInternalResCap(SDL_GetSystemRAM()));
        return ClampInternalRes(auto_scale);
    }
    return ClampInternalRes(gpu.present.pending_internal_res);
}

bool HasRgb24Shadow() noexcept
{
    return ActiveGPU().targets.rgb24_shadow_valid &&
           ActiveGPU().targets.rgb24_shadow.size() == kVRAMPixels;
}

void UpdateRgb24ShadowLoad(const psx::VideoRect& rect, const SDL_Rect& area,
                           const std::uint16_t* src)
{
    if (!HasRgb24Shadow())
    {
        return;
    }
    for (int row = 0; row < area.h; ++row)
    {
        const std::size_t dst_y = static_cast<std::size_t>(area.y) + static_cast<std::size_t>(row);
        const std::size_t src_y =
            static_cast<std::size_t>(area.y - rect.y) + static_cast<std::size_t>(row);
        const auto src_x = static_cast<std::size_t>(area.x - rect.x);
        std::memcpy(ActiveGPU().targets.rgb24_shadow.data() + (dst_y * kVRAMWidth) + area.x,
                    src + (src_y * static_cast<std::size_t>(rect.w)) + src_x,
                    static_cast<std::size_t>(area.w) * sizeof(std::uint16_t));
    }
}

void UpdateRgb24ShadowMove(const SDL_Rect& src_r, int dst_x, int dst_y)
{
    if (!HasRgb24Shadow())
    {
        return;
    }
    const bool reverse_y = dst_y > src_r.y && dst_y < src_r.y + src_r.h;
    const std::size_t row_bytes = static_cast<std::size_t>(src_r.w) * sizeof(std::uint16_t);
    for (int i = 0; i < src_r.h; ++i)
    {
        const int row = reverse_y ? (src_r.h - 1 - i) : i;
        const auto sy = static_cast<std::size_t>(src_r.y) + static_cast<std::size_t>(row);
        const auto dy = static_cast<std::size_t>(dst_y) + static_cast<std::size_t>(row);
        std::memmove(ActiveGPU().targets.rgb24_shadow.data() + (dy * kVRAMWidth) + dst_x,
                     ActiveGPU().targets.rgb24_shadow.data() + (sy * kVRAMWidth) + src_r.x,
                     row_bytes);
    }
}

void UnpackRgb24ShadowToRgba(std::uint8_t* dst)
{
    const auto width_u = static_cast<std::size_t>(ActiveGPU().disp_w);
    const auto height_u = static_cast<std::size_t>(ActiveGPU().disp_h);
    std::memset(dst, 0, width_u * height_u * kRgbaBytesPerPixel);
    if (ActiveGPU().disp_x < 0 || ActiveGPU().disp_x >= kVRAMWidth ||
        ActiveGPU().disp_y >= kVRAMHeight || ActiveGPU().disp_y <= -ActiveGPU().disp_h)
    {
        return;
    }
    const int words = std::min(((ActiveGPU().disp_w * kRgb24BytesPerPixel) + 1) / 2,
                               kVRAMWidth - ActiveGPU().disp_x);
    const int first = ActiveGPU().disp_y < 0 ? -ActiveGPU().disp_y : 0;
    const int last = std::min(ActiveGPU().disp_h, kVRAMHeight - ActiveGPU().disp_y);
    const std::size_t row_bytes =
        std::min(static_cast<std::size_t>(words) * 2U, width_u * kRgb24BytesPerPixel);
    const auto le16_byte = [](const std::uint16_t* words_ptr, std::size_t byte_idx) noexcept
    {
        const std::uint16_t w = words_ptr[byte_idx >> 1U];
        return static_cast<std::uint8_t>((byte_idx & 1U) == 0U ? (w & kByteMask)
                                                               : (w >> kByteShift));
    };
    for (int row = first; row < last; ++row)
    {
        const auto* src_words = ActiveGPU().targets.rgb24_shadow.data() +
                                (static_cast<std::size_t>(ActiveGPU().disp_y + row) * kVRAMWidth) +
                                ActiveGPU().disp_x;
        auto* out_row = dst + (static_cast<std::size_t>(row) * width_u * kRgbaBytesPerPixel);
        const std::size_t pixels = row_bytes / kRgb24BytesPerPixel;
        for (std::size_t p = 0; p < pixels; ++p)
        {
            const std::size_t base = p * kRgb24BytesPerPixel;
            out_row[(p * kRgbaBytesPerPixel) + 0U] = le16_byte(src_words, base + 0U);
            out_row[(p * kRgbaBytesPerPixel) + 1U] = le16_byte(src_words, base + 1U);
            out_row[(p * kRgbaBytesPerPixel) + 2U] = le16_byte(src_words, base + 2U);
            out_row[(p * kRgbaBytesPerPixel) + kAlphaChannel] = kOpaqueAlpha;
        }
    }
}

bool StageRgb24Pixels(Uint32& offset)
{
    const std::size_t count =
        static_cast<std::size_t>(ActiveGPU().disp_w) * static_cast<std::size_t>(ActiveGPU().disp_h);
    const auto bytes = static_cast<Uint32>(count * kRgbaBytesPerPixel);
    if (!EnsureRgb24Shadow())
    {
        return false;
    }
    auto* mapped = MapUploadTransfer(bytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    UnpackRgb24ShadowToRgba(mapped);
    SDL_UnmapGPUTransferBuffer(ActiveGPU().res.device.get(), ActiveGPU().res.upload_transfer.Get());
    return true;
}

bool EnsureSamplerTexture(GPUTextureHandle& tex, unsigned& tw, unsigned& th, unsigned w, unsigned h)
{
    if (w == 0U || h == 0U || (tex && tw == w && th == h))
    {
        return false;
    }
    if (tex)
    {
        // SDL3 defers release of in-flight textures until submitted commands finish.
        tex.Reset();
    }
    tex = CreateVRAMTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    tw = tex ? w : 0U;
    th = tex ? h : 0U;
    return true;
}

void ConvertRgb5551QuadSwar(const void* src, std::uint8_t* dst) noexcept
{
    constexpr std::size_t kSwarHalfBytes = 8U;
    constexpr std::uint64_t kMask5 = 0x001F001F001F001FULL;
    constexpr std::uint64_t kMask3 = 0x0007000700070007ULL;
    constexpr std::uint64_t kMask1 = 0x0001000100010001ULL;
    constexpr std::uint64_t kMask16 = 0xFFFFULL;
    constexpr std::uint64_t kAlphaMul = 0xFFULL;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftA = 15U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    constexpr unsigned kWordShift = 32U;

    std::uint64_t w = 0U;
    std::memcpy(&w, src, sizeof(w));
    const std::uint64_t r5 = w & kMask5;
    const std::uint64_t g5 = (w >> kShiftG) & kMask5;
    const std::uint64_t b5 = (w >> kShiftB) & kMask5;
    const std::uint64_t a8 = ((w >> kShiftA) & kMask1) * kAlphaMul;
    const std::uint64_t r8 = (r5 << kExpandHi) | ((r5 >> kExpandLo) & kMask3);
    const std::uint64_t g8 = (g5 << kExpandHi) | ((g5 >> kExpandLo) & kMask3);
    const std::uint64_t b8 = (b5 << kExpandHi) | ((b5 >> kExpandLo) & kMask3);
    const std::uint64_t rg = r8 | (g8 << kByteShift);
    const std::uint64_t ba = b8 | (a8 << kByteShift);

    const std::uint64_t p0 = (rg & kMask16) | ((ba & kMask16) << kHalfWordShift);
    const std::uint64_t p1 =
        ((rg >> kHalfWordShift) & kMask16) | (((ba >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out01 = p0 | (p1 << kWordShift);

    const std::uint64_t rg_hi = rg >> kWordShift;
    const std::uint64_t ba_hi = ba >> kWordShift;
    const std::uint64_t p2 = (rg_hi & kMask16) | ((ba_hi & kMask16) << kHalfWordShift);
    const std::uint64_t p3 = ((rg_hi >> kHalfWordShift) & kMask16) |
                             (((ba_hi >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out23 = p2 | (p3 << kWordShift);

    std::memcpy(dst, &out01, sizeof(out01));
    std::memcpy(dst + kSwarHalfBytes, &out23, sizeof(out23));
}

void Expand5551ToRgbaScalarLoop(const std::uint8_t* src_le16, std::uint8_t* dst,
                                std::size_t pixels) noexcept
{
    constexpr std::size_t kSwarPixels = 4U;
    constexpr std::size_t kSwarOutBytes = 16U;

    std::size_t i = 0;
    if constexpr (std::endian::native == std::endian::little)
    {
        for (; i + kSwarPixels <= pixels; i += kSwarPixels)
        {
            ConvertRgb5551QuadSwar(src_le16 + (i * sizeof(std::uint16_t)), dst);
            dst += kSwarOutBytes;
        }
    }
    for (; i < pixels; ++i)
    {
        const std::uint16_t v = core::ReadLe16(src_le16 + (i * sizeof(std::uint16_t)));
        constexpr unsigned kShiftG = 5U;
        constexpr unsigned kShiftB = 10U;
        constexpr unsigned kExpandHi = 3U;
        constexpr unsigned kExpandLo = 2U;
        const unsigned r5 = v & kChannel5Max;
        const unsigned g5 = (v >> kShiftG) & kChannel5Max;
        const unsigned b5 = (v >> kShiftB) & kChannel5Max;
        dst[0] = static_cast<std::uint8_t>((r5 << kExpandHi) | (r5 >> kExpandLo));
        dst[1] = static_cast<std::uint8_t>((g5 << kExpandHi) | (g5 >> kExpandLo));
        dst[2] = static_cast<std::uint8_t>((b5 << kExpandHi) | (b5 >> kExpandLo));
        dst[kAlphaChannel] = (v & kStpMask) != 0 ? kOpaqueAlpha : 0U;
        dst += kRgbaBytesPerPixel;
    }
}

void PackRgbaTo5551ScalarLoop(const std::uint8_t* src, std::uint8_t* dst_le16,
                              std::size_t pixels) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        auto v = static_cast<std::uint16_t>(Color8To5(src[0]));
        v = static_cast<std::uint16_t>(v | (Color8To5(src[1]) << kShiftG));
        v = static_cast<std::uint16_t>(v | (Color8To5(src[2]) << kShiftB));
        if (src[kAlphaChannel] >= kAlphaThreshold)
        {
            v = static_cast<std::uint16_t>(v | kStpMask);
        }
        core::WriteLe16(dst_le16 + (i * sizeof(std::uint16_t)), v);
        src += kRgbaBytesPerPixel;
    }
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
constexpr std::size_t kRgbaBytesPer4Px = 16U;
constexpr std::size_t kRgbaBytesPer8Px = 32U;
constexpr int kSignExtendWordShift = 16;

void Expand5551ToRgbaSse2(const std::uint8_t* src_le16, std::uint8_t* dst,
                          std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 8U;
    const __m128i mask5 = _mm_set1_epi16(0x001F);
    const __m128i mask_ff = _mm_set1_epi16(0x00FF);
    const __m128i zero = _mm_setzero_si128();
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const __m128i v = _mm_loadu_si128(
            reinterpret_cast<const __m128i*>(src_le16 + (i * sizeof(std::uint16_t))));
        const __m128i r5 = _mm_and_si128(v, mask5);
        const __m128i g5 = _mm_and_si128(_mm_srli_epi16(v, 5), mask5);
        const __m128i b5 = _mm_and_si128(_mm_srli_epi16(v, 10), mask5);
        const __m128i r8 = _mm_or_si128(_mm_slli_epi16(r5, 3), _mm_srli_epi16(r5, 2));
        const __m128i g8 = _mm_or_si128(_mm_slli_epi16(g5, 3), _mm_srli_epi16(g5, 2));
        const __m128i b8 = _mm_or_si128(_mm_slli_epi16(b5, 3), _mm_srli_epi16(b5, 2));
        const __m128i a8 = _mm_and_si128(_mm_cmplt_epi16(v, zero), mask_ff);
        const __m128i rg = _mm_or_si128(r8, _mm_slli_epi16(g8, 8));
        const __m128i ba = _mm_or_si128(b8, _mm_slli_epi16(a8, 8));
        auto* out = dst + (i * kRgbaBytesPerPixel);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_unpacklo_epi16(rg, ba));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + kRgbaBytesPer4Px),
                         _mm_unpackhi_epi16(rg, ba));
    }
    if (i < pixels)
    {
        Expand5551ToRgbaScalarLoop(src_le16 + (i * sizeof(std::uint16_t)),
                                   dst + (i * kRgbaBytesPerPixel), pixels - i);
    }
}

__attribute__((target("avx2"))) void
Expand5551ToRgbaAvx2(const std::uint8_t* src_le16, std::uint8_t* dst, std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 16U;
    const __m256i mask5 = _mm256_set1_epi16(0x001F);
    const __m256i mask_ff = _mm256_set1_epi16(0x00FF);
    const __m256i zero = _mm256_setzero_si256();
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const __m256i v = _mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(src_le16 + (i * sizeof(std::uint16_t))));
        const __m256i r5 = _mm256_and_si256(v, mask5);
        const __m256i g5 = _mm256_and_si256(_mm256_srli_epi16(v, 5), mask5);
        const __m256i b5 = _mm256_and_si256(_mm256_srli_epi16(v, 10), mask5);
        const __m256i r8 = _mm256_or_si256(_mm256_slli_epi16(r5, 3), _mm256_srli_epi16(r5, 2));
        const __m256i g8 = _mm256_or_si256(_mm256_slli_epi16(g5, 3), _mm256_srli_epi16(g5, 2));
        const __m256i b8 = _mm256_or_si256(_mm256_slli_epi16(b5, 3), _mm256_srli_epi16(b5, 2));
        const __m256i a8 = _mm256_and_si256(_mm256_cmpgt_epi16(zero, v), mask_ff);
        const __m256i rg = _mm256_or_si256(r8, _mm256_slli_epi16(g8, 8));
        const __m256i ba = _mm256_or_si256(b8, _mm256_slli_epi16(a8, 8));
        const __m256i u_lo = _mm256_unpacklo_epi16(rg, ba);
        const __m256i u_hi = _mm256_unpackhi_epi16(rg, ba);
        auto* out = dst + (i * kRgbaBytesPerPixel);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out),
                            _mm256_permute2x128_si256(u_lo, u_hi, 0x20));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + kRgbaBytesPer8Px),
                            _mm256_permute2x128_si256(u_lo, u_hi, 0x31));
    }
    if (i < pixels)
    {
        Expand5551ToRgbaSse2(src_le16 + (i * sizeof(std::uint16_t)), dst + (i * kRgbaBytesPerPixel),
                             pixels - i);
    }
}

__m128i PackRgba4To5551BitsSse2(__m128i px) noexcept
{
    const __m128i mask_ff = _mm_set1_epi32(0x000000FF);
    const __m128i mask_a = _mm_set1_epi32(0x00000080);
    const __m128i c31 = _mm_set1_epi16(31);
    const __m128i c128 = _mm_set1_epi16(128);
    const __m128i c257 = _mm_set1_epi16(257);
    const auto to5 = [&](__m128i c8) noexcept
    {
        const __m128i t = _mm_add_epi16(_mm_mullo_epi16(c8, c31), c128);
        return _mm_mulhi_epu16(t, c257);
    };
    const __m128i r = to5(_mm_and_si128(px, mask_ff));
    const __m128i g = to5(_mm_and_si128(_mm_srli_epi32(px, 8), mask_ff));
    const __m128i b = to5(_mm_and_si128(_mm_srli_epi32(px, 16), mask_ff));
    const __m128i a = _mm_slli_epi32(_mm_and_si128(_mm_srli_epi32(px, 24), mask_a), 8);
    const __m128i w =
        _mm_or_si128(_mm_or_si128(r, _mm_slli_epi32(g, 5)), _mm_or_si128(_mm_slli_epi32(b, 10), a));
    return _mm_srai_epi32(_mm_slli_epi32(w, kSignExtendWordShift), kSignExtendWordShift);
}

void PackRgbaTo5551Sse2(const std::uint8_t* src, std::uint8_t* dst_le16,
                        std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 8U;
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const auto* in = src + (i * kRgbaBytesPerPixel);
        const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
        const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + kRgbaBytesPer4Px));
        const __m128i out =
            _mm_packs_epi32(PackRgba4To5551BitsSse2(p0), PackRgba4To5551BitsSse2(p1));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_le16 + (i * sizeof(std::uint16_t))), out);
    }
    if (i < pixels)
    {
        PackRgbaTo5551ScalarLoop(src + (i * kRgbaBytesPerPixel),
                                 dst_le16 + (i * sizeof(std::uint16_t)), pixels - i);
    }
}

__attribute__((target("avx2"))) __m256i Color8To5Avx2(__m256i c8, __m256i c31, __m256i c128,
                                                      __m256i c257) noexcept
{
    return _mm256_mulhi_epu16(_mm256_add_epi16(_mm256_mullo_epi16(c8, c31), c128), c257);
}

__attribute__((target("avx2"))) __m256i PackRgba8To5551BitsAvx2(__m256i px) noexcept
{
    const __m256i mask_ff = _mm256_set1_epi32(0x000000FF);
    const __m256i mask_a = _mm256_set1_epi32(0x00000080);
    const __m256i c31 = _mm256_set1_epi16(31);
    const __m256i c128 = _mm256_set1_epi16(128);
    const __m256i c257 = _mm256_set1_epi16(257);
    const __m256i r = Color8To5Avx2(_mm256_and_si256(px, mask_ff), c31, c128, c257);
    const __m256i g =
        Color8To5Avx2(_mm256_and_si256(_mm256_srli_epi32(px, 8), mask_ff), c31, c128, c257);
    const __m256i b =
        Color8To5Avx2(_mm256_and_si256(_mm256_srli_epi32(px, 16), mask_ff), c31, c128, c257);
    const __m256i a = _mm256_slli_epi32(_mm256_and_si256(_mm256_srli_epi32(px, 24), mask_a), 8);
    const __m256i w = _mm256_or_si256(_mm256_or_si256(r, _mm256_slli_epi32(g, 5)),
                                      _mm256_or_si256(_mm256_slli_epi32(b, 10), a));
    return _mm256_srai_epi32(_mm256_slli_epi32(w, kSignExtendWordShift), kSignExtendWordShift);
}

__attribute__((target("avx2"))) void
PackRgbaTo5551Avx2(const std::uint8_t* src, std::uint8_t* dst_le16, std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 16U;
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const auto* in = src + (i * kRgbaBytesPerPixel);
        const __m256i p0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(in));
        const __m256i p1 =
            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(in + kRgbaBytesPer8Px));
        const __m256i packed =
            _mm256_packs_epi32(PackRgba8To5551BitsAvx2(p0), PackRgba8To5551BitsAvx2(p1));
        const __m256i out = _mm256_permute4x64_epi64(packed, 0xD8);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_le16 + (i * sizeof(std::uint16_t))),
                            out);
    }
    if (i < pixels)
    {
        PackRgbaTo5551Sse2(src + (i * kRgbaBytesPerPixel), dst_le16 + (i * sizeof(std::uint16_t)),
                           pixels - i);
    }
}
#elif defined(__ARM_NEON)
void Expand5551ToRgbaNeon(const std::uint8_t* src_le16, std::uint8_t* dst,
                          std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 8U;
    const uint16x8_t mask5 = vdupq_n_u16(0x001FU);
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const uint16x8_t v = vld1q_u16(
            reinterpret_cast<const std::uint16_t*>(src_le16 + (i * sizeof(std::uint16_t))));
        const uint16x8_t r5 = vandq_u16(v, mask5);
        const uint16x8_t g5 = vandq_u16(vshrq_n_u16(v, 5), mask5);
        const uint16x8_t b5 = vandq_u16(vshrq_n_u16(v, 10), mask5);
        uint8x8x4_t rgba;
        rgba.val[0] = vmovn_u16(vorrq_u16(vshlq_n_u16(r5, 3), vshrq_n_u16(r5, 2)));
        rgba.val[1] = vmovn_u16(vorrq_u16(vshlq_n_u16(g5, 3), vshrq_n_u16(g5, 2)));
        rgba.val[2] = vmovn_u16(vorrq_u16(vshlq_n_u16(b5, 3), vshrq_n_u16(b5, 2)));
        rgba.val[3] = vmovn_u16(vreinterpretq_u16_s16(vshrq_n_s16(vreinterpretq_s16_u16(v), 15)));
        vst4_u8(dst + (i * 4U), rgba);
    }
    if (i < pixels)
    {
        Expand5551ToRgbaScalarLoop(src_le16 + (i * sizeof(std::uint16_t)), dst + (i * 4U),
                                   pixels - i);
    }
}

void PackRgbaTo5551Neon(const std::uint8_t* src, std::uint8_t* dst_le16,
                        std::size_t pixels) noexcept
{
    constexpr std::size_t kLanes = 8U;
    const uint16x8_t c31 = vdupq_n_u16(31U);
    const uint16x8_t c128 = vdupq_n_u16(128U);
    const uint16x8_t c257 = vdupq_n_u16(257U);
    const auto to5 = [&](uint8x8_t c8) noexcept
    {
        const uint16x8_t t = vmlaq_u16(c128, vmovl_u8(c8), c31);
        const uint32x4_t lo = vmull_u16(vget_low_u16(t), vget_low_u16(c257));
        const uint32x4_t hi = vmull_u16(vget_high_u16(t), vget_high_u16(c257));
        return vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16));
    };
    std::size_t i = 0;
    for (; i + kLanes <= pixels; i += kLanes)
    {
        const uint8x8x4_t rgba = vld4_u8(src + (i * 4U));
        const uint16x8_t r = to5(rgba.val[0]);
        const uint16x8_t g = to5(rgba.val[1]);
        const uint16x8_t b = to5(rgba.val[2]);
        const uint16x8_t a = vshlq_n_u16(vshrq_n_u16(vmovl_u8(rgba.val[3]), 7), 15);
        const uint16x8_t out =
            vorrq_u16(vorrq_u16(r, vshlq_n_u16(g, 5)), vorrq_u16(vshlq_n_u16(b, 10), a));
        vst1q_u16(reinterpret_cast<std::uint16_t*>(dst_le16 + (i * sizeof(std::uint16_t))), out);
    }
    if (i < pixels)
    {
        PackRgbaTo5551ScalarLoop(src + (i * 4U), dst_le16 + (i * sizeof(std::uint16_t)),
                                 pixels - i);
    }
}
#endif

constexpr bool HasUniformBytes(std::uint16_t word) noexcept
{
    return (word & 0xFFU) == (word >> 8U);
}

void FillU16ScalarLoop(std::uint16_t* dst, std::size_t count, std::uint16_t word) noexcept
{
    if (HasUniformBytes(word))
    {
        std::memset(dst, static_cast<int>(word & 0xFFU), count * sizeof(std::uint16_t));
        return;
    }
    constexpr std::size_t kWordsPerU64 = 4U;
    const std::uint64_t wide = static_cast<std::uint64_t>(word) * 0x0001000100010001ULL;
    std::size_t i = 0U;
    for (; i + kWordsPerU64 <= count; i += kWordsPerU64)
    {
        std::memcpy(dst + i, &wide, sizeof(wide));
    }
    for (; i < count; ++i)
    {
        dst[i] = word;
    }
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
void FillU16Sse2(std::uint16_t* dst, std::size_t count, std::uint16_t word) noexcept
{
    if (HasUniformBytes(word))
    {
        std::memset(dst, static_cast<int>(word & 0xFFU), count * sizeof(std::uint16_t));
        return;
    }
    constexpr std::size_t kVecWords = 8U;
    constexpr std::size_t kUnrollWords = 32U;
    const __m128i v = _mm_set1_epi16(static_cast<short>(word));
    std::size_t i = 0U;
    for (; i + kUnrollWords <= count; i += kUnrollWords)
    {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + kVecWords), v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + (kVecWords * 2U)), v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + (kVecWords * 3U)), v);
    }
    for (; i + kVecWords <= count; i += kVecWords)
    {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), v);
    }
    if (i < count)
    {
        FillU16ScalarLoop(dst + i, count - i, word);
    }
}

__attribute__((target("avx2"))) void FillU16Avx2(std::uint16_t* dst, std::size_t count,
                                                 std::uint16_t word) noexcept
{
    if (HasUniformBytes(word))
    {
        std::memset(dst, static_cast<int>(word & 0xFFU), count * sizeof(std::uint16_t));
        return;
    }
    constexpr std::size_t kVecWords = 16U;
    constexpr std::size_t kUnrollWords = 64U;
    const __m256i v = _mm256_set1_epi16(static_cast<short>(word));
    std::size_t i = 0U;
    for (; i + kUnrollWords <= count; i += kUnrollWords)
    {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), v);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + kVecWords), v);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + (kVecWords * 2U)), v);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + (kVecWords * 3U)), v);
    }
    for (; i + kVecWords <= count; i += kVecWords)
    {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), v);
    }
    if (i < count)
    {
        FillU16Sse2(dst + i, count - i, word);
    }
}
#endif

#if defined(__ARM_NEON)
void FillU16Neon(std::uint16_t* dst, std::size_t count, std::uint16_t word) noexcept
{
    if (HasUniformBytes(word))
    {
        std::memset(dst, static_cast<int>(word & 0xFFU), count * sizeof(std::uint16_t));
        return;
    }
    constexpr std::size_t kVecWords = 8U;
    constexpr std::size_t kUnrollWords = 32U;
    const uint16x8_t v = vdupq_n_u16(word);
    std::size_t i = 0U;
    for (; i + kUnrollWords <= count; i += kUnrollWords)
    {
        vst1q_u16(dst + i, v);
        vst1q_u16(dst + i + kVecWords, v);
        vst1q_u16(dst + i + (kVecWords * 2U), v);
        vst1q_u16(dst + i + (kVecWords * 3U), v);
    }
    for (; i + kVecWords <= count; i += kVecWords)
    {
        vst1q_u16(dst + i, v);
    }
    if (i < count)
    {
        FillU16ScalarLoop(dst + i, count - i, word);
    }
}
#endif

using ExpandFn = void (*)(const std::uint8_t*, std::uint8_t*, std::size_t) noexcept;
using PackFn = void (*)(const std::uint8_t*, std::uint8_t*, std::size_t) noexcept;
using FillU16Fn = void (*)(std::uint16_t*, std::size_t, std::uint16_t) noexcept;

struct VRAMSimdKernels
{
    const char* name = "scalar";
    ExpandFn expand = &Expand5551ToRgbaScalarLoop;
    PackFn pack = &PackRgbaTo5551ScalarLoop;
    FillU16Fn fill_u16 = &FillU16ScalarLoop;
};

constexpr std::array<VRAMSimdKernels, 4> kVRAMSimdTable = {{
    {"scalar", &Expand5551ToRgbaScalarLoop, &PackRgbaTo5551ScalarLoop, &FillU16ScalarLoop},
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    {"sse2", &Expand5551ToRgbaSse2, &PackRgbaTo5551Sse2, &FillU16Sse2},
    {"avx2", &Expand5551ToRgbaAvx2, &PackRgbaTo5551Avx2, &FillU16Avx2},
#else
    {"scalar", &Expand5551ToRgbaScalarLoop, &PackRgbaTo5551ScalarLoop, &FillU16ScalarLoop},
    {"scalar", &Expand5551ToRgbaScalarLoop, &PackRgbaTo5551ScalarLoop, &FillU16ScalarLoop},
#endif
#if defined(__ARM_NEON)
    {"neon", &Expand5551ToRgbaNeon, &PackRgbaTo5551Neon, &FillU16Neon},
#else
    {"scalar", &Expand5551ToRgbaScalarLoop, &PackRgbaTo5551ScalarLoop, &FillU16ScalarLoop},
#endif
}};

const VRAMSimdKernels& ActiveVRAMSimd() noexcept
{
    return platform::gfx::ActiveSimdKernel<false>(kVRAMSimdTable);
}

void FillU16(std::uint16_t* dst, std::size_t count, std::uint16_t word) noexcept
{
    ActiveVRAMSimd().fill_u16(dst, count, word);
}

}

void UpdateRgb24ShadowFill(const SDL_Rect& area, std::uint16_t word)
{
    if (!HasRgb24Shadow() || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    std::uint16_t* base = ActiveGPU().targets.rgb24_shadow.data();
    const auto width = static_cast<std::size_t>(area.w);
    const auto height = static_cast<std::size_t>(area.h);
    if (area.x == 0 && area.w == kVRAMWidth)
    {
        FillU16(base + (static_cast<std::size_t>(area.y) * kVRAMWidth), width * height, word);
        return;
    }
    for (int y = area.y; y < area.y + area.h; ++y)
    {
        auto* row = base + (static_cast<std::size_t>(y) * kVRAMWidth) + area.x;
        FillU16(row, width, word);
    }
}

void ConvertRgb5551PixelToRgba(std::uint16_t v, std::uint8_t* dst) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    const unsigned r5 = v & kChannel5Max;
    const unsigned g5 = (v >> kShiftG) & kChannel5Max;
    const unsigned b5 = (v >> kShiftB) & kChannel5Max;
    dst[0] = static_cast<std::uint8_t>((r5 << kExpandHi) | (r5 >> kExpandLo));
    dst[1] = static_cast<std::uint8_t>((g5 << kExpandHi) | (g5 >> kExpandLo));
    dst[2] = static_cast<std::uint8_t>((b5 << kExpandHi) | (b5 >> kExpandLo));
    dst[kAlphaChannel] = (v & kStpMask) != 0 ? kOpaqueAlpha : 0U;
}

void ConvertRgb5551ToRgbaScalar(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels)
{
    Expand5551ToRgbaScalarLoop(reinterpret_cast<const std::uint8_t*>(src), dst, pixels);
}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels)
{
    if constexpr (std::endian::native == std::endian::little)
    {
        ActiveVRAMSimd().expand(reinterpret_cast<const std::uint8_t*>(src), dst, pixels);
        return;
    }
    for (std::size_t i = 0; i < pixels; ++i)
    {
        ConvertRgb5551PixelToRgba(src[i], dst);
        dst += kRgbaBytesPerPixel;
    }
}

void ConvertRgb5551Le16ToRgba(const std::uint8_t* src_le16, std::uint8_t* dst, std::size_t pixels)
{
    if constexpr (std::endian::native == std::endian::little)
    {
        ActiveVRAMSimd().expand(src_le16, dst, pixels);
        return;
    }
    Expand5551ToRgbaScalarLoop(src_le16, dst, pixels);
}

std::uint16_t PackRgbaPixelToRgb5551(const std::uint8_t* src) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    auto v = static_cast<std::uint16_t>(Color8To5(src[0]));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[1]) << kShiftG));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[2]) << kShiftB));
    if (src[kAlphaChannel] >= kAlphaThreshold)
    {
        v = static_cast<std::uint16_t>(v | kStpMask);
    }
    return v;
}

void ConvertRgbaToRgb5551Le16Scalar(const std::uint8_t* src, std::uint8_t* dst_le16,
                                    std::size_t pixels)
{
    PackRgbaTo5551ScalarLoop(src, dst_le16, pixels);
}

void ConvertRgbaToRgb5551Le16(const std::uint8_t* src, std::uint8_t* dst_le16, std::size_t pixels)
{
    if constexpr (std::endian::native == std::endian::little)
    {
        ActiveVRAMSimd().pack(src, dst_le16, pixels);
        return;
    }
    PackRgbaTo5551ScalarLoop(src, dst_le16, pixels);
}

const char* ActiveVRAMSimdName() noexcept
{
    return ActiveVRAMSimd().name;
}

void ConvertRgbaToRgb5551Words(const std::uint8_t* src, GPUPacketWord* dst, std::size_t pixels)
{
    if constexpr (std::endian::native == std::endian::little)
    {
        const std::size_t even = pixels & ~std::size_t{1U};
        if (even > 0U)
        {
            ActiveVRAMSimd().pack(src, reinterpret_cast<std::uint8_t*>(dst), even);
        }
        if ((pixels & 1U) != 0U)
        {
            std::array<std::uint8_t, sizeof(std::uint16_t)> tail{};
            core::WriteLe16(tail.data(), PackRgbaPixelToRgb5551(src + (even * kRgbaBytesPerPixel)));
            std::memcpy(&dst[even / 2U], tail.data(), tail.size());
        }
        return;
    }
    const std::size_t pairs = pixels / 2U;
    for (std::size_t i = 0; i < pairs; ++i)
    {
        const std::uint16_t lo = PackRgbaPixelToRgb5551(src);
        const std::uint16_t hi = PackRgbaPixelToRgb5551(src + kRgbaBytesPerPixel);
        dst[i] =
            static_cast<GPUPacketWord>(lo) | (static_cast<GPUPacketWord>(hi) << kHalfWordShift);
        src += std::size_t{kRgbaBytesPerPixel} * 2U;
    }
    if ((pixels & 1U) != 0U)
    {
        std::array<std::uint8_t, sizeof(std::uint16_t)> tail{};
        core::WriteLe16(tail.data(), PackRgbaPixelToRgb5551(src));
        std::memcpy(&dst[pairs], tail.data(), tail.size());
    }
}

bool Rgb24Overlaps(const SDL_Rect& r)
{
    if (!ActiveGPU().display_rgb24 || r.w <= 0 || r.h <= 0)
    {
        return false;
    }
    const int words = ((ActiveGPU().disp_w * kRgb24BytesPerPixel) + 1) / 2;
    const SDL_Rect rgb_rect{ActiveGPU().disp_x, ActiveGPU().disp_y,
                            std::min(words, kVRAMWidth - ActiveGPU().disp_x), ActiveGPU().disp_h};
    return RectsIntersect(rgb_rect, r);
}

void MarkVRAMDirty(const SDL_Rect& rect)
{
    const SDL_Rect clamped = ClampToVRAM(rect);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    InvalidateUploadCache(clamped);
    if (Rgb24Overlaps(clamped))
    {
        ActiveGPU().targets.rgb24_dirty = true;
    }
    ActiveGPU().batch.vram_dirty = UnionRect(ActiveGPU().batch.vram_dirty, clamped);
    MarkTileBits(ActiveGPU().batch.vram_dirty_tiles, clamped);
}

bool CreateBuffersAndTextures()
{
    if (!CreateVRAMAndSampler())
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    const auto make_buf = [dev](SDL_GPUBufferUsageFlags usage, std::size_t bytes) -> GPUBufferHandle
    {
        const SDL_GPUBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0};
        return {dev, SDL_CreateGPUBuffer(dev, &info)};
    };
    const auto make_xfer = [dev](SDL_GPUTransferBufferUsage usage,
                                 std::size_t bytes) -> GPUTransferBufferHandle
    {
        const SDL_GPUTransferBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0};
        return {dev, SDL_CreateGPUTransferBuffer(dev, &info)};
    };
    ActiveGPU().res.vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kVbufRingBytes);
    ActiveGPU().res.ibuf = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, kIbufRingBytes);
    ActiveGPU().res.clear_vbuf =
        make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kQuadVertices * sizeof(ClearVertex));
    ActiveGPU().res.vtx_transfer =
        make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVtxTransferRingBytes);
    ActiveGPU().res.upload_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVRAMBytes);
    ActiveGPU().res.download_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVRAMBytes);
    ResetGeometryRingCursors();
    return ActiveGPU().res.vbuf && ActiveGPU().res.ibuf && ActiveGPU().res.clear_vbuf &&
           ActiveGPU().res.vtx_transfer && ActiveGPU().res.upload_transfer &&
           ActiveGPU().res.download_transfer;
}

void ResetGeometryRingCursors() noexcept
{
    GPUContext& gpu = ActiveGPU();
    gpu.res.vtx_transfer_used = 0U;
    gpu.res.vtx_transfer_cycle = true;
    gpu.res.vbuf_used = 0U;
    gpu.res.vbuf_cycle = true;
    gpu.res.ibuf_used = 0U;
    gpu.res.ibuf_cycle = true;
}

void AllocGPURingSlot(Uint32 bytes, Uint32 capacity, Uint32& used, bool& needs_cycle,
                      Uint32& out_offset, bool& out_cycle) noexcept
{
    Uint32 aligned = (used + kGeomAlign - 1U) & ~(kGeomAlign - 1U);
    bool cycle = needs_cycle || (aligned + bytes > capacity);
    if (cycle)
    {
        aligned = 0U;
    }
    used = aligned + bytes;
    needs_cycle = false;
    out_offset = aligned;
    out_cycle = cycle;
}

void ClearAllHwBlendDepth() noexcept
{
    ActiveGPU().batch.hw_blend_depth.fill(0U);
    ActiveGPU().batch.hw_blend_dirty_box = {0, 0, 0, 0};
    ActiveGPU().batch.wide_hw_blend_dirty_box = {0, 0, 0, 0};
}

void InvalidateClutStpMask(const SDL_Rect& area) noexcept
{
    const SDL_Rect clamped = ClampToVRAM(area);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    constexpr int kClutBlockShift = 4;
    const unsigned b0 = static_cast<unsigned>(clamped.x) >> kClutBlockShift;
    const unsigned b1 = static_cast<unsigned>(clamped.x + clamped.w - 1) >> kClutBlockShift;
    const unsigned span = (b1 - b0) + 1U;
    const std::uint64_t clear_bits = (span >= 64U) ? ~0ULL : (((1ULL << span) - 1ULL) << b0);
    auto& mask = ActiveGPU().targets.clut16_all_stp_mask;
    auto& non_stp_mask = ActiveGPU().targets.clut16_all_non_stp_mask;
    for (int y = clamped.y; y < clamped.y + clamped.h; ++y)
    {
        mask[static_cast<std::size_t>(y)] &= ~clear_bits;
        non_stp_mask[static_cast<std::size_t>(y)] &= ~clear_bits;
    }
}

namespace
{
struct ClutBlockTransparency
{
    bool all_semi = true;
    bool all_opaque = true;

    void Add(std::uint16_t px) noexcept
    {
        constexpr std::uint16_t kStpBit = 0x8000U;
        if (px == 0U)
        {
            return;
        }
        all_semi = all_semi && ((px & kStpBit) != 0U);
        all_opaque = all_opaque && ((px & kStpBit) == 0U);
    }
};

ClutBlockTransparency ClassifyClutBlock(const std::uint16_t* row_words, int start_x) noexcept
{
    constexpr int kBlockWidth = 16;
    ClutBlockTransparency out{};
    for (int i = 0; i < kBlockWidth; ++i)
    {
        out.Add(row_words[start_x + i]);
    }
    return out;
}
} // namespace

void UpdateClutStpMaskFromLoad(const psx::VideoRect& rect, const SDL_Rect& area,
                               const std::uint16_t* src_words) noexcept
{
    if (src_words == nullptr || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    constexpr int kBlockWidth = 16;
    constexpr int kClutBlockShift = 4;
    InvalidateClutStpMask(area);
    const int x_end = area.x + area.w;
    const int first_block = (area.x + kBlockWidth - 1) >> kClutBlockShift;
    const int last_block_excl = x_end >> kClutBlockShift;
    if (first_block >= last_block_excl)
    {
        return;
    }
    auto& mask = ActiveGPU().targets.clut16_all_stp_mask;
    auto& non_stp_mask = ActiveGPU().targets.clut16_all_non_stp_mask;
    for (int y = area.y; y < area.y + area.h; ++y)
    {
        const std::uint16_t* row_words =
            src_words + (static_cast<std::size_t>(y - rect.y) * static_cast<std::size_t>(rect.w));
        std::uint64_t row_mask = mask[static_cast<std::size_t>(y)];
        std::uint64_t row_non_stp = non_stp_mask[static_cast<std::size_t>(y)];
        for (int b = first_block; b < last_block_excl; ++b)
        {
            const int bx = b << kClutBlockShift;
            const ClutBlockTransparency status = ClassifyClutBlock(row_words, bx - rect.x);
            if (status.all_semi)
            {
                row_mask |= (1ULL << static_cast<unsigned>(b));
            }
            if (status.all_opaque)
            {
                row_non_stp |= (1ULL << static_cast<unsigned>(b));
            }
        }
        mask[static_cast<std::size_t>(y)] = row_mask;
        non_stp_mask[static_cast<std::size_t>(y)] = row_non_stp;
    }
}

namespace
{
ClutBlockTransparency ClassifyClutBlockLe16(const std::uint8_t* block_le16) noexcept
{
    constexpr int kBlockWidth = 16;
    constexpr unsigned kHighByteShift = 8U;
    ClutBlockTransparency out{};
    for (int i = 0; i < kBlockWidth; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * 2U;
        out.Add(static_cast<std::uint16_t>(
            block_le16[off] |
            (static_cast<std::uint16_t>(block_le16[off + 1U]) << kHighByteShift)));
    }
    return out;
}

std::pair<std::uint64_t, std::uint64_t> ComputeRowClutStpMasks(const std::uint8_t* row_ptr) noexcept
{
    constexpr int kBlockWidth = 16;
    constexpr int kBlocksPerRow = kVRAMWidth / kBlockWidth;
    std::uint64_t all_stp = 0ULL;
    std::uint64_t all_non_stp = 0ULL;
    for (int b = 0; b < kBlocksPerRow; ++b)
    {
        const ClutBlockTransparency status =
            ClassifyClutBlockLe16(row_ptr + (static_cast<std::size_t>(b) * kBlockWidth * 2U));
        const std::uint64_t bit = 1ULL << static_cast<unsigned>(b);
        if (status.all_semi)
        {
            all_stp |= bit;
        }
        if (status.all_opaque)
        {
            all_non_stp |= bit;
        }
    }
    return {all_stp, all_non_stp};
}
} // namespace

void RebuildClutStpMaskFromVram(std::span<const std::uint8_t> vram_le16) noexcept
{
    auto& mask = ActiveGPU().targets.clut16_all_stp_mask;
    auto& non_stp_mask = ActiveGPU().targets.clut16_all_non_stp_mask;
    mask.fill(0ULL);
    non_stp_mask.fill(0ULL);
    if (vram_le16.size() < kVRAMRgb5551Bytes)
    {
        return;
    }
    for (int y = 0; y < kVRAMHeight; ++y)
    {
        const auto [all_stp, all_non_stp] = ComputeRowClutStpMasks(
            vram_le16.data() + (static_cast<std::size_t>(y) * kVRAMWidth * 2U));
        mask[static_cast<std::size_t>(y)] = all_stp;
        non_stp_mask[static_cast<std::size_t>(y)] = all_non_stp;
    }
}

void ResetHwBlendDepth(const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    constexpr int kTileMask = (1 << kHwDepthTileShift) - 1;
    const int tx0 = (c.x + kTileMask) >> kHwDepthTileShift;
    const int tx1 = (c.x + c.w) >> kHwDepthTileShift;
    const int ty0 = (c.y + kTileMask) >> kHwDepthTileShift;
    const int ty1 = (c.y + c.h) >> kHwDepthTileShift;
    if (tx0 >= tx1 || ty0 >= ty1)
    {
        return;
    }
    auto& depth = ActiveGPU().batch.hw_blend_depth;
    for (int ty = ty0; ty < ty1; ++ty)
    {
        const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
        std::fill(depth.begin() + static_cast<std::ptrdiff_t>(row + static_cast<std::size_t>(tx0)),
                  depth.begin() + static_cast<std::ptrdiff_t>(row + static_cast<std::size_t>(tx1)),
                  std::uint8_t{0U});
    }
}

void SeedMsaaTargetRect(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* resolved_tex,
                        SDL_GPUTexture* msaa_tex, unsigned target_w, unsigned target_h,
                        SDL_Rect& dirty_rect)
{
    if (cmd == nullptr || resolved_tex == nullptr || msaa_tex == nullptr ||
        !ActiveGPU().res.msaa_seed_pipe || dirty_rect.w <= 0 || dirty_rect.h <= 0)
    {
        return;
    }
    const int tw = static_cast<int>(target_w);
    const int th = static_cast<int>(target_h);
    const int x0 = core::Clamp(dirty_rect.x, 0, tw);
    const int y0 = core::Clamp(dirty_rect.y, 0, th);
    const int x1 = core::Clamp(dirty_rect.x + dirty_rect.w, x0, tw);
    const int y1 = core::Clamp(dirty_rect.y + dirty_rect.h, y0, th);
    dirty_rect = {0, 0, 0, 0};
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    const SDL_Rect scissor{x0, y0, x1 - x0, y1 - y0};
    const bool full_cover = x0 == 0 && y0 == 0 && x1 == tw && y1 == th;
    const auto fw = static_cast<float>(target_w);
    const auto fh = static_cast<float>(target_h);
    SDL_GPUColorTargetInfo target{};
    target.texture = msaa_tex;
    target.load_op = full_cover ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass(cmd, &target, 1);
    if (!pass)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass.Get(), ActiveGPU().res.msaa_seed_pipe.Get());
    const SDL_GPUViewport vp{0.0F, 0.0F, fw, fh, 0.0F, 1.0F};
    SDL_SetGPUViewport(pass.Get(), &vp);
    SDL_SetGPUScissor(pass.Get(), &scissor);
    const SDL_GPUTextureSamplerBinding binding{resolved_tex, ActiveGPU().res.sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass.Get(), 0, &binding, 1);
    const PresentUbo ubo{0.0F, 0.0F, fw, fh, fw, fh, fw, fh, 1.0F, fh, fw, 0.0F};
    const PresentHdrUbo hdr_ubo{};
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_PushGPUFragmentUniformData(cmd, 1, &hdr_ubo, sizeof(hdr_ubo));
    SDL_DrawGPUPrimitives(pass.Get(), kPresentTriangleVertices, 1, 0, 0);
}

void ResolveMsaaTargetIfNeeded(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* msaa_tex,
                               SDL_GPUTexture* resolved_tex, unsigned target_w, unsigned target_h,
                               SDL_Rect& dirty_rect, bool& needs_resolve)
{
    if (cmd == nullptr || msaa_tex == nullptr || resolved_tex == nullptr || !needs_resolve)
    {
        return;
    }
    if (dirty_rect.w > 0 && dirty_rect.h > 0)
    {
        SeedMsaaTargetRect(cmd, resolved_tex, msaa_tex, target_w, target_h, dirty_rect);
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = msaa_tex;
    target.resolve_texture = resolved_tex;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
    const ScopedRenderPass resolve_pass(cmd, &target, 1);
    if (!resolve_pass)
    {
        return;
    }
    needs_resolve = false;
}

void ResolveAllActiveMsaaTargets(SDL_GPUCommandBuffer* cmd)
{
    GPUContext& gpu = ActiveGPU();
    if (HasDisplayTarget() && gpu.targets.msaa_target)
    {
        const unsigned rs = ActiveRenderScale();
        ResolveMsaaTargetIfNeeded(cmd, gpu.targets.msaa_target.Get(), gpu.targets.display_nx.Get(),
                                  static_cast<unsigned>(kVRAMWidth) * rs,
                                  static_cast<unsigned>(kVRAMHeight) * rs,
                                  gpu.targets.msaa_dirty_rect, gpu.targets.msaa_needs_resolve);
    }
    if (gpu.targets.wide_target && gpu.targets.wide_msaa_target)
    {
        ResolveMsaaTargetIfNeeded(cmd, gpu.targets.wide_msaa_target.Get(),
                                  gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                                  gpu.targets.wide_target_h, gpu.targets.wide_msaa_dirty_rect,
                                  gpu.targets.wide_msaa_needs_resolve);
    }
    if (gpu.motion_state.motion.target && gpu.motion_state.motion.msaa_target)
    {
        ResolveMsaaTargetIfNeeded(
            cmd, gpu.motion_state.motion.msaa_target.Get(), gpu.motion_state.motion.target.Get(),
            gpu.motion_state.motion.width * gpu.motion_state.motion.scale,
            static_cast<unsigned>(kWideBaseHeight) * gpu.motion_state.motion.scale,
            gpu.motion_state.motion.msaa_dirty_rect, gpu.motion_state.motion.msaa_needs_resolve);
    }
}

void ResolvePresentedMsaaTarget(SDL_GPUCommandBuffer* cmd, bool midpoint, bool wide)
{
    GPUContext& gpu = ActiveGPU();
    if (midpoint)
    {
        if (gpu.motion_state.motion.target && gpu.motion_state.motion.msaa_target)
        {
            ResolveMsaaTargetIfNeeded(cmd, gpu.motion_state.motion.msaa_target.Get(),
                                      gpu.motion_state.motion.target.Get(),
                                      gpu.motion_state.motion.width * gpu.motion_state.motion.scale,
                                      static_cast<unsigned>(kWideBaseHeight) *
                                          gpu.motion_state.motion.scale,
                                      gpu.motion_state.motion.msaa_dirty_rect,
                                      gpu.motion_state.motion.msaa_needs_resolve);
        }
        return;
    }
    if (wide)
    {
        if (gpu.targets.wide_target && gpu.targets.wide_msaa_target)
        {
            ResolveMsaaTargetIfNeeded(cmd, gpu.targets.wide_msaa_target.Get(),
                                      gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                                      gpu.targets.wide_target_h, gpu.targets.wide_msaa_dirty_rect,
                                      gpu.targets.wide_msaa_needs_resolve);
        }
        return;
    }
    if (HasDisplayTarget() && gpu.targets.msaa_target)
    {
        const unsigned rs = ActiveRenderScale();
        ResolveMsaaTargetIfNeeded(cmd, gpu.targets.msaa_target.Get(), gpu.targets.display_nx.Get(),
                                  static_cast<unsigned>(kVRAMWidth) * rs,
                                  static_cast<unsigned>(kVRAMHeight) * rs,
                                  gpu.targets.msaa_dirty_rect, gpu.targets.msaa_needs_resolve);
    }
}

bool EnsureDstNx()
{
    if (!HasDisplayTarget())
    {
        return false;
    }
    const unsigned rs = ActiveRenderScale();
    const unsigned w = static_cast<unsigned>(kVRAMWidth) * rs;
    const unsigned h = static_cast<unsigned>(kVRAMHeight) * rs;
    if (!ActiveGPU().targets.dst_nx)
    {
        ActiveGPU().targets.dst_nx = CreateVRAMTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    }
    if (ActiveGPU().targets.msaa_target && !ActiveGPU().targets.msaa_dst &&
        ActiveGPU().targets.msaa_samples != SDL_GPU_SAMPLECOUNT_1)
    {
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        ActiveGPU().targets.msaa_dst.Reset(
            dev,
            CreateMsaaTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                ActiveGPU().targets.msaa_samples, SDL_GPU_TEXTUREUSAGE_SAMPLER));
    }
    return static_cast<bool>(ActiveGPU().targets.dst_nx);
}

bool EnsureRgb24Shadow()
{
    if (HasRgb24Shadow())
    {
        return true;
    }
    ActiveGPU().targets.rgb24_shadow.assign(kVRAMPixels, 0U);
    ActiveGPU().targets.rgb24_shadow_valid = true;
    ActiveGPU().targets.shadow_valid_tiles.fill(0ULL);
    if (ActiveGPU().res.IsDeviceReady() && ActiveGPU().targets.vram_1x)
    {
        std::vector<std::uint8_t> raw(kVRAMRgb5551Bytes);
        if (ReadCanonicalVRAM16(raw))
        {
            core::CopyLe16ToNative(raw, ActiveGPU().targets.rgb24_shadow);
        }
    }
    MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
    return true;
}

void ReleaseRgb24Shadow() noexcept
{
    std::vector<std::uint16_t>{}.swap(ActiveGPU().targets.rgb24_shadow);
    ActiveGPU().targets.rgb24_shadow_valid = false;
    ActiveGPU().targets.shadow_valid_tiles.fill(0ULL);
}

void ReleaseWideTargets()
{
    ActiveGPU().targets.wide_target.Reset();
    ActiveGPU().targets.wide_dst.Reset();
    ActiveGPU().targets.wide_msaa_target.Reset();
    ActiveGPU().targets.wide_msaa_dst.Reset();
    ActiveGPU().targets.wide_msaa_dirty_rect = {0, 0, 0, 0};
    ActiveGPU().targets.wide_msaa_needs_resolve = false;
    ActiveGPU().targets.wide_target_w = 0U;
    ActiveGPU().targets.wide_target_h = 0U;
    ActiveGPU().targets.wide_target_scale = 0U;
    ActiveGPU().targets.wide_requested_w = 0U;
    ActiveGPU().targets.wide_requested_h = 0U;
    ActiveGPU().targets.wide_requested_samples = SDL_GPU_SAMPLECOUNT_1;
    PostPass(PostSlot::GameUIPage0).ResetTarget();
    PostPass(PostSlot::GameUIPage1).ResetTarget();
    PostPass(PostSlot::TopFadePage0).ResetTarget();
    PostPass(PostSlot::TopFadePage1).ResetTarget();
    for (auto& page : ActiveGPU().present.pages)
    {
        page.game_ui = OverlayLayerState::Empty;
        page.top_fade = OverlayLayerState::Empty;
    }
}

void ReleaseDisplayTargets()
{
    ActiveGPU().targets.display_nx.Reset();
    ActiveGPU().targets.dst_nx.Reset();
    ActiveGPU().targets.msaa_target.Reset();
    ActiveGPU().targets.msaa_dst.Reset();
    ActiveGPU().targets.display_nx_scale = 0U;
    ActiveGPU().targets.msaa_samples = SDL_GPU_SAMPLECOUNT_1;
    ActiveGPU().targets.requested_nx_scale = 0U;
    ActiveGPU().targets.requested_samples = SDL_GPU_SAMPLECOUNT_1;
    ActiveGPU().targets.msaa_dirty_rect = {0, 0, 0, 0};
    ActiveGPU().targets.msaa_needs_resolve = false;
}

void ReleaseScaledTargets()
{
    ReleaseDisplayTargets();
    ReleaseMsaaPipelines();
    ReleaseWideTargets();
}

int WideLogicalWidth() noexcept
{
    return kWideBaseWidth + (2 * psx::WidescreenHostExtraCols());
}

bool IsMainDisplayScissor(const SDL_Rect& sc) noexcept
{
    return sc.w > 0 && sc.h > 0 && sc.x >= 0 && (sc.x + sc.w) <= kWideBaseWidth && sc.y >= 0 &&
           (sc.y + sc.h) <= kWideBaseHeight;
}

bool IsFullWidthMainDisplayScissor(const SDL_Rect& sc) noexcept
{
    return IsMainDisplayScissor(sc) && sc.x == 0 && sc.w == kWideBaseWidth;
}

SDL_Rect WideScissorRect(const SDL_Rect& sc, int extra_cols) noexcept
{
    if (sc.w <= 0 || sc.h <= 0)
    {
        return {0, 0, 0, 0};
    }
    if (sc.x == 0 && sc.w == kWideBaseWidth)
    {
        return {0, sc.y, kWideBaseWidth + (2 * extra_cols), sc.h};
    }
    return {sc.x + extra_cols, sc.y, sc.w, sc.h};
}

SDL_Rect ClampToWide(const SDL_Rect& r) noexcept
{
    const int max_w = WideLogicalWidth();
    const int x0 = core::Clamp(r.x, 0, max_w);
    const int y0 = core::Clamp(r.y, 0, kWideBaseHeight);
    const int x1 = core::Clamp(r.x + r.w, x0, max_w);
    const int y1 = core::Clamp(r.y + r.h, y0, kWideBaseHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

void SyncVRAMDisplayBuffersToWide()
{
    if (!ActiveGPU().targets.wide_target || !ActiveGPU().targets.vram_1x ||
        psx::WidescreenHostExtraCols() <= 0)
    {
        return;
    }
    const unsigned scale = ActiveGPU().targets.wide_target_scale > 0U
                               ? ActiveGPU().targets.wide_target_scale
                               : ActiveRenderScale();
    FillTargetRect(ActiveGPU().targets.wide_target.Get(), ActiveGPU().targets.wide_target_w,
                   ActiveGPU().targets.wide_target_h,
                   {0, 0, static_cast<int>(ActiveGPU().targets.wide_target_w),
                    static_cast<int>(ActiveGPU().targets.wide_target_h)},
                   0, 0, 0);
    const SDL_Rect src{0, 0, kWideBaseWidth, kWideBaseHeight};
    const SDL_Rect dst =
        ScaleRect({psx::WidescreenHostExtraCols(), 0, kWideBaseWidth, kWideBaseHeight}, scale);
    BlitTexture(ActiveGPU().targets.vram_1x.Get(), src, ActiveGPU().targets.wide_target.Get(), dst,
                false);
    ActiveGPU().targets.wide_msaa_dirty_rect = {
        0, 0, static_cast<int>(ActiveGPU().targets.wide_target_w),
        static_cast<int>(ActiveGPU().targets.wide_target_h)};
    ActiveGPU().targets.wide_msaa_needs_resolve = false;
}

bool CanDropDisplayTargetsForWide() noexcept
{
    return IsWidescreenScene() && !ActiveGPU().present.debug_show_vram && ActiveGPU().disp_x == 0 &&
           ActiveGPU().disp_w == kWideBaseWidth;
}

bool HasWideOrDisplayTargets() noexcept
{
    return ActiveGPU().targets.wide_target || ActiveGPU().targets.wide_dst ||
           ActiveGPU().targets.wide_msaa_target || ActiveGPU().targets.display_nx ||
           ActiveGPU().targets.dst_nx || ActiveGPU().targets.msaa_target;
}

void ResetTargetsBeforeWideAlloc()
{
    if (!HasWideOrDisplayTargets())
    {
        return;
    }
    NotifyGPURebuild();
    InvalidatePausedSceneCache();
    WaitGPUIdle();
    ReleaseWideTargets();
    if (CanDropDisplayTargetsForWide())
    {
        ReleaseDisplayTargets();
    }
}

namespace
{
bool AllocateWideTargetWithFallback(unsigned& scale, unsigned& w, unsigned& h,
                                    SDL_GPUSampleCount& samples)
{
    constexpr SDL_GPUTextureUsageFlags kUsage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    auto& targets = ActiveGPU().targets;
    targets.wide_target = CreateVRAMTexture(w, h, kUsage);
    if (!targets.wide_target && scale > 1U)
    {
        // Fall back to 1x native scale without MSAA on memory-constrained devices.
        core::Log::Warn("psyz", "wide target {}x{} alloc failed; retrying 1x native", w, h);
        scale = 1U;
        w = static_cast<unsigned>(WideLogicalWidth());
        h = static_cast<unsigned>(kWideBaseHeight);
        samples = SDL_GPU_SAMPLECOUNT_1;
        targets.wide_target = CreateVRAMTexture(w, h, kUsage);
    }
    if (!targets.wide_target)
    {
        return false;
    }
    if (samples != SDL_GPU_SAMPLECOUNT_1 && EnsureMsaaPipelines(samples))
    {
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        targets.wide_msaa_target.Reset(
            dev, CreateMsaaTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples));
        if (!targets.wide_msaa_target)
        {
            core::Log::Warn("psyz", "wide MSAA {}x{} alloc failed; continuing without MSAA", w, h);
            targets.wide_requested_samples = SDL_GPU_SAMPLECOUNT_1;
        }
    }
    return true;
}
} // namespace

bool EnsureWideTarget(bool seed_from_vram)
{
    if (psx::WidescreenHostExtraCols() <= 0 || !IsWidescreenScene() || !ActiveGPU().res.device ||
        !ActiveGPU().res.IsReady())
    {
        return false;
    }
    const int logical_w = WideLogicalWidth();
    const int logical_h = kWideBaseHeight;
    if (logical_w <= 0 || logical_h <= 0)
    {
        return false;
    }
    const unsigned tex_limit = EffectiveMaxTextureDim();
    unsigned scale = ClampWideTargetScale(TargetRenderScaleFor(ActiveGPU().present.internal_res),
                                          logical_w, logical_h, tex_limit);
    unsigned w = static_cast<unsigned>(logical_w) * scale;
    unsigned h = static_cast<unsigned>(logical_h) * scale;
    SDL_GPUSampleCount samples = ResolveMsaaSampleCount();
    if (w == 0U || h == 0U || w > tex_limit || h > tex_limit)
    {
        return false;
    }
    auto& targets = ActiveGPU().targets;
    if (targets.wide_requested_w == w && targets.wide_requested_h == h &&
        targets.wide_requested_samples == samples)
    {
        return static_cast<bool>(targets.wide_target);
    }
    ResetTargetsBeforeWideAlloc();
    targets.wide_requested_w = w;
    targets.wide_requested_h = h;
    targets.wide_requested_samples = samples;
    if (!AllocateWideTargetWithFallback(scale, w, h, samples))
    {
        return false;
    }
    targets.wide_target_w = w;
    targets.wide_target_h = h;
    targets.wide_target_scale = scale;
    if (seed_from_vram)
    {
        SyncVRAMDisplayBuffersToWide();
    }
    return true;
}

bool EnsureWideDst()
{
    if (!ActiveGPU().targets.wide_target || ActiveGPU().targets.wide_target_w == 0U ||
        ActiveGPU().targets.wide_target_h == 0U)
    {
        return false;
    }
    if (!ActiveGPU().targets.wide_dst)
    {
        ActiveGPU().targets.wide_dst =
            CreateVRAMTexture(ActiveGPU().targets.wide_target_w, ActiveGPU().targets.wide_target_h,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER);
    }
    if (ActiveGPU().targets.wide_msaa_target && !ActiveGPU().targets.wide_msaa_dst &&
        ActiveGPU().res.msaa_pipe_samples != SDL_GPU_SAMPLECOUNT_1)
    {
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        ActiveGPU().targets.wide_msaa_dst.Reset(
            dev, CreateMsaaTexture2D(
                     dev, ActiveGPU().targets.wide_target_w, ActiveGPU().targets.wide_target_h,
                     SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, ActiveGPU().res.msaa_pipe_samples,
                     SDL_GPU_TEXTUREUSAGE_SAMPLER));
    }
    return static_cast<bool>(ActiveGPU().targets.wide_dst);
}

void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0)
    {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source = {src,
                   0,
                   0,
                   static_cast<Uint32>(s.x),
                   static_cast<Uint32>(s.y),
                   static_cast<Uint32>(s.w),
                   static_cast<Uint32>(s.h)};
    blit.destination = {dst,
                        0,
                        0,
                        static_cast<Uint32>(d.x),
                        static_cast<Uint32>(d.y),
                        static_cast<Uint32>(d.w),
                        static_cast<Uint32>(d.h)};
    blit.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    blit.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    blit.filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
}

bool AllocateScaledDisplayTarget(unsigned next_render, SDL_GPUSampleCount next_samples)
{
    const unsigned w = static_cast<unsigned>(kVRAMWidth) * next_render;
    const unsigned h = static_cast<unsigned>(kVRAMHeight) * next_render;
    ActiveGPU().targets.display_nx =
        CreateVRAMTexture(w, h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!ActiveGPU().targets.display_nx)
    {
        return false;
    }
    ActiveGPU().targets.display_nx_scale = next_render;
    if (next_samples != SDL_GPU_SAMPLECOUNT_1 && EnsureMsaaPipelines(next_samples))
    {
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        ActiveGPU().targets.msaa_target.Reset(
            dev,
            CreateMsaaTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, next_samples));
        ActiveGPU().targets.msaa_samples =
            ActiveGPU().targets.msaa_target ? next_samples : SDL_GPU_SAMPLECOUNT_1;
        if (ActiveGPU().targets.msaa_target)
        {
            ActiveGPU().targets.msaa_dirty_rect = {0, 0, static_cast<int>(w), static_cast<int>(h)};
            ActiveGPU().targets.msaa_needs_resolve = false;
        }
    }
    const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
    BlitTexture(ActiveGPU().targets.vram_1x.Get(), full, ActiveGPU().targets.display_nx.Get(),
                ScaleRect(full, next_render), false);
    return true;
}

bool IsInternalResUpToDate(unsigned next_logical, unsigned next_render,
                           SDL_GPUSampleCount next_samples, bool wide_only) noexcept
{
    const auto& targets = ActiveGPU().targets;
    if (next_logical != ActiveGPU().present.internal_res)
    {
        return false;
    }
    if (wide_only)
    {
        const unsigned expected_wide_scale = ClampWideTargetScale(
            next_render, WideLogicalWidth(), kWideBaseHeight, EffectiveMaxTextureDim());
        const bool wide_ok =
            !targets.wide_target || (targets.wide_target_scale == expected_wide_scale &&
                                     targets.wide_requested_samples == next_samples);
        return wide_ok && !HasDisplayTarget();
    }
    const bool want_display = next_render > 0U;
    if (want_display != HasDisplayTarget())
    {
        // Avoid spin-retrying a previously failed allocation of identical scale and samples.
        return want_display && targets.requested_nx_scale == next_render &&
               targets.requested_samples == next_samples;
    }
    return next_render == targets.requested_nx_scale && next_samples == targets.requested_samples;
}

void RestoreWideTarget(GPUTextureHandle& previous, const SDL_Rect& previous_area)
{
    auto& gpu = ActiveGPU();
    if (previous && EnsureWideTarget(false))
    {
        const SDL_Rect area{0, 0, static_cast<int>(gpu.targets.wide_target_w),
                            static_cast<int>(gpu.targets.wide_target_h)};
        BlitTexture(previous.Get(), previous_area, gpu.targets.wide_target.Get(), area, true);
        gpu.targets.wide_msaa_dirty_rect = area;
        gpu.targets.wide_msaa_needs_resolve = false;
    }
}

bool AllocateRequestedTarget(unsigned next_render, SDL_GPUSampleCount next_samples)
{
    const bool allocated = AllocateScaledDisplayTarget(next_render, next_samples);
    if (!allocated)
    {
        ReleaseScaledTargets();
    }
    ActiveGPU().targets.requested_nx_scale = next_render;
    ActiveGPU().targets.requested_samples = next_samples;
    return allocated;
}

void ApplyPendingInternalRes()
{
    if (!ActiveGPU().res.IsDeviceReady())
    {
        return;
    }
    const unsigned next_logical = ResolveTargetInternalRes();
    const bool want_display = NeedsDisplayTarget(next_logical);
    const unsigned next_render = want_display ? TargetRenderScaleFor(next_logical) : 0U;
    const SDL_GPUSampleCount next_samples =
        want_display ? ResolveMsaaSampleCount() : SDL_GPU_SAMPLECOUNT_1;
    const bool wide_only =
        want_display && psx::WidescreenHostExtraCols() > 0 && CanDropDisplayTargetsForWide();
    ActiveGPU().present.display_target_dirty = false;
    if (IsInternalResUpToDate(next_logical, next_render, next_samples, wide_only))
    {
        return;
    }
    Draw_FlushBuffer();
    if (SDL_GPUCommandBuffer* cmd = AcquireCmd())
    {
        ResolveAllActiveMsaaTargets(cmd);
    }
    NotifyGPURebuild();
    InvalidatePausedSceneCache();
    WaitGPUIdle();
    // The guest VRAM only contains the center 320 columns. Keep both display pages
    // until the new render target owns the frozen scene, including the margins.
    auto& gpu = ActiveGPU();
    const SDL_Rect previous_area{0, 0, static_cast<int>(gpu.targets.wide_target_w),
                                 static_cast<int>(gpu.targets.wide_target_h)};
    GPUTextureHandle previous;
    if (gpu.present.scene_aspect.keep_overscan && CanDropDisplayTargetsForWide())
    {
        previous = std::move(gpu.targets.wide_target);
    }
    ReleaseScaledTargets();
    if (want_display && !wide_only && !AllocateRequestedTarget(next_render, next_samples))
    {
        core::Log::Warn("psyz", "display target {}x alloc failed; falling back to 1x native",
                        next_render);
        gpu.present.internal_res = 1U;
        gpu.present.pending_internal_res = 1U;
        gpu.targets.msaa_samples = SDL_GPU_SAMPLECOUNT_1;
        return;
    }
    gpu.present.internal_res = next_logical;
    RestoreWideTarget(previous, previous_area);
    const unsigned log_scale = want_display ? next_render : 1U;
    core::Log::Info("psyz", "internal resolution set to {}x (render {}x, {}x{})", next_logical,
                    log_scale, kVRAMWidth * log_scale, kVRAMHeight * log_scale);
}

bool UploadClearQuadVertices(SDL_GPUCommandBuffer* cmd, const SDL_Rect& area, std::uint8_t r,
                             std::uint8_t g, std::uint8_t b)
{
    const std::array<ClearVertex, 4> quad = {{
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y + area.h), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y + area.h), r,
         g, b, 0},
    }};
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGPURingSlot(static_cast<Uint32>(sizeof(quad)), kVtxTransferRingBytes,
                     ActiveGPU().res.vtx_transfer_used, ActiveGPU().res.vtx_transfer_cycle,
                     xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, ActiveGPU().res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + xfer_off, quad.data(), sizeof(quad));
    SDL_UnmapGPUTransferBuffer(dev, ActiveGPU().res.vtx_transfer.Get());
    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return false;
    }
    const SDL_GPUTransferBufferLocation src{ActiveGPU().res.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{ActiveGPU().res.clear_vbuf.Get(), 0,
                                  static_cast<Uint32>(sizeof(quad))};
    SDL_UploadToGPUBuffer(copy.Get(), &src, &dst, true);
    return true;
}

void FillTargetRectWithPipe(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                            const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                            SDL_GPUGraphicsPipeline* pipe_override)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    if (pipe_override == nullptr && area.x == 0 && area.y == 0 &&
        area.w == static_cast<int>(target_w) && area.h == static_cast<int>(target_h))
    {
        constexpr float kInvByte = 1.0F / 255.0F;
        SDL_GPUColorTargetInfo clear_target{};
        clear_target.texture = target;
        clear_target.clear_color = {static_cast<float>(r) * kInvByte,
                                    static_cast<float>(g) * kInvByte,
                                    static_cast<float>(b) * kInvByte, 0.0F};
        clear_target.load_op = SDL_GPU_LOADOP_CLEAR;
        clear_target.store_op = SDL_GPU_STOREOP_STORE;
        const ScopedRenderPass clear_pass(cmd, &clear_target, 1);
        (void)clear_pass;
        return;
    }
    if (!UploadClearQuadVertices(cmd, area, r, g, b))
    {
        return;
    }
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass(cmd, &color_target, 1);
    if (!pass)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(
        pass.Get(), pipe_override != nullptr ? pipe_override : ActiveGPU().res.clear_pipe.Get());
    const ClearUbo ubo{static_cast<float>(target_w), static_cast<float>(target_h), 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vb{ActiveGPU().res.clear_vbuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass.Get(), 0, &vb, 1);
    SDL_DrawGPUPrimitives(pass.Get(), kClearQuadVertices, 1, 0, 0);
}

void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    FillTargetRectWithPipe(target, target_w, target_h, area, r, g, b, nullptr);
}

SDL_GPUTexture* EnsureSceneDepthDst(unsigned width)
{
    auto& gpu = ActiveGPU();
    if (width == 0U || !gpu.res.device || !gpu.targets.scene_depth_mrt_supported ||
        gpu.targets.scene_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (!gpu.targets.scene_depth_dst || gpu.targets.scene_depth_dst_w != width)
    {
        gpu.targets.scene_depth_dst.Reset(
            gpu.res.device.get(),
            CreateTexture2D(gpu.res.device.get(), width, kWideBaseHeight,
                            gpu.targets.scene_depth_format, SDL_GPU_TEXTUREUSAGE_SAMPLER));
        gpu.targets.scene_depth_dst_w = gpu.targets.scene_depth_dst ? width : 0U;
    }
    return gpu.targets.scene_depth_dst.Get();
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src_r, int dst_x, int dst_y)
{
    const SDL_GPUTextureLocation src{
        target, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation bounce{
        staging, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation dst{
        target, 0, 0, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &bounce, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
    SDL_CopyGPUTextureToTexture(copy, &bounce, &dst, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
}

void CopyMoveImageTarget(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                         const SDL_Rect& src_r, int dst_x, int dst_y, bool overlaps, int scale)
{
    if (!overlaps)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, src_r.y * scale, src_r.w * scale, src_r.h * scale},
                           dst_x * scale, dst_y * scale);
        return;
    }
    for (int row = 0; row < src_r.h; ++row)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, (src_r.y + row) * scale, src_r.w * scale, scale},
                           dst_x * scale, (dst_y + row) * scale);
    }
}

bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return false;
    }
    const SDL_GPUTextureTransferInfo src{ActiveGPU().res.upload_transfer.Get(), offset,
                                         pixels_per_row, static_cast<Uint32>(dst_rect.h)};
    const SDL_GPUTextureRegion dst{dst_tex,
                                   0,
                                   0,
                                   static_cast<Uint32>(dst_rect.x),
                                   static_cast<Uint32>(dst_rect.y),
                                   0,
                                   static_cast<Uint32>(dst_rect.w),
                                   static_cast<Uint32>(dst_rect.h),
                                   1};
    SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
    return true;
}

std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset)
{
    if (bytes > kVRAMBytes)
    {
        return nullptr;
    }
    Uint32 aligned = (ActiveGPU().res.upload_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = ActiveGPU().res.upload_needs_cycle;
    if (cycle || aligned + bytes > kVRAMBytes)
    {
        aligned = 0;
        cycle = true;
    }
    auto* base = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(
        ActiveGPU().res.device.get(), ActiveGPU().res.upload_transfer.Get(), cycle));
    if (base == nullptr)
    {
        return nullptr;
    }
    ActiveGPU().res.upload_used = aligned + bytes;
    ActiveGPU().res.upload_needs_cycle = false;
    out_offset = aligned;
    return base + aligned;
}

void EnsurePresentTexture(unsigned w, unsigned h)
{
    (void)EnsureSamplerTexture(ActiveGPU().targets.present_tex, ActiveGPU().targets.present_tex_w,
                               ActiveGPU().targets.present_tex_h, w, h);
}

static SDL_GPUTexture* PrepareMovie(GPUContext& gpu)
{
    if (!gpu.movie_start)
    {
        return nullptr;
    }
    const auto tick = CurrentVideoTick() - *gpu.movie_start;
    if (gpu.movie_tick == tick && gpu.targets.rgb24_tex)
    {
        return gpu.targets.rgb24_tex.Get();
    }
    const auto frame = gpu.movie->Frame(tick);
    if (frame.pixels.empty())
    {
        gpu.movie.reset();
        core::Log::Error("disc", "Movie replacement failed at field {}, using native video", tick);
        return nullptr;
    }
    EnsureSamplerTexture(gpu.targets.rgb24_tex, gpu.targets.rgb24_tex_w, gpu.targets.rgb24_tex_h,
                         frame.width, frame.height);
    if (!gpu.targets.rgb24_tex || !UploadMoviePixels(gpu.targets.rgb24_tex.Get(), frame))
    {
        return nullptr;
    }
    gpu.movie_tick = tick;
    return gpu.targets.rgb24_tex.Get();
}

SDL_GPUTexture* PrepareRgb24()
{
    auto& gpu = ActiveGPU();
    if (gpu.movie)
    {
        if (auto* tex = PrepareMovie(gpu))
        {
            return tex;
        }
        gpu.movie_tick.reset();
    }
    const auto w = static_cast<unsigned>(std::max(1, ActiveGPU().disp_w));
    const auto h = static_cast<unsigned>(std::max(1, ActiveGPU().disp_h));
    if (EnsureSamplerTexture(ActiveGPU().targets.rgb24_tex, ActiveGPU().targets.rgb24_tex_w,
                             ActiveGPU().targets.rgb24_tex_h, w, h))
    {
        ActiveGPU().targets.rgb24_dirty = true;
    }
    if (ActiveGPU().targets.rgb24_tex && !ActiveGPU().targets.rgb24_dirty)
    {
        return ActiveGPU().targets.rgb24_tex.Get();
    }
    Uint32 offset = 0;
    if (!ActiveGPU().targets.rgb24_tex || !StageRgb24Pixels(offset))
    {
        return nullptr;
    }
    const SDL_Rect dst{0, 0, ActiveGPU().disp_w, ActiveGPU().disp_h};
    if (!UploadTransferToTexture(ActiveGPU().targets.rgb24_tex.Get(), offset,
                                 static_cast<Uint32>(ActiveGPU().disp_w), dst))
    {
        return nullptr;
    }
    ActiveGPU().targets.rgb24_dirty = false;
    return ActiveGPU().targets.rgb24_tex.Get();
}

bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out)
{
    const auto bytes = static_cast<Uint32>(w) * static_cast<Uint32>(h) * kRgbaBytesPerPixel;
    Draw_ExequeSync();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    GPUTransferBufferHandle temp_buf;
    SDL_GPUTransferBuffer* buf = ActiveGPU().res.download_transfer.Get();
    if (bytes > kVRAMBytes)
    {
        const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
        temp_buf.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
        if (!temp_buf)
        {
            return false;
        }
        buf = temp_buf.Get();
    }
    {
        const ScopedCopyPass copy(cmd);
        if (!copy)
        {
            return false;
        }
        const SDL_GPUTextureRegion region{tex,
                                          0,
                                          0,
                                          static_cast<Uint32>(x),
                                          static_cast<Uint32>(y),
                                          0,
                                          static_cast<Uint32>(w),
                                          static_cast<Uint32>(h),
                                          1};
        const SDL_GPUTextureTransferInfo transfer{buf, 0, 0, 0};
        SDL_DownloadFromGPUTexture(copy.Get(), &region, &transfer);
    }
    SubmitCmdAndWait();

    const void* mapped = SDL_MapGPUTransferBuffer(dev, buf, false);
    if (mapped != nullptr)
    {
        std::memcpy(out, mapped, bytes);
        SDL_UnmapGPUTransferBuffer(dev, buf);
    }
    return mapped != nullptr;
}

static void FinishOpening(GPUContext& gpu)
{
    if (gpu.movie_start)
    {
        if (gpu.movie)
        {
            core::Log::Info("disc", "Opening repeated {} fields", gpu.movie->Repeats());
        }
        gpu.movie.reset();
        gpu.movie_tick.reset();
        gpu.movie_start.reset();
    }
}

void HandleRgb24ModeTransition(bool prev_rgb24)
{
    if (!prev_rgb24 && ActiveGPU().display_rgb24)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (prev_rgb24 && !ActiveGPU().display_rgb24)
    {
        FinishOpening(ActiveGPU());
        if (ActiveGPU().present.texture_scale <= 0)
        {
            ReleaseRgb24Shadow();
        }
        if (HasDisplayTarget() && ActiveGPU().targets.vram_1x)
        {
            const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
            const SDL_Rect scaled_full = ScaleRect(full, ActiveRenderScale());
            BlitTexture(ActiveGPU().targets.vram_1x.Get(), full,
                        ActiveGPU().targets.display_nx.Get(), scaled_full, false);
            ActiveGPU().targets.msaa_dirty_rect = scaled_full;
            ActiveGPU().targets.msaa_needs_resolve = false;
        }
        if (ActiveGPU().targets.wide_target)
        {
            SyncVRAMDisplayBuffersToWide();
        }
    }
}

void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const SDL_GPUTextureLocation src{
        src_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    const SDL_GPUTextureLocation dst{
        dst_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(area.w),
                                static_cast<Uint32>(area.h), 1, false);
}

}

using namespace platform::gfx::detail;

namespace
{
constexpr std::size_t kPageInfoBytes = 32;
constexpr std::size_t kMaskSizeOffset = 2 * kPageInfoBytes;
constexpr std::size_t kSceneHeader = kMaskSizeOffset + sizeof(std::uint32_t);
constexpr std::size_t kWalkingOffset = 3;
constexpr std::size_t kFrameOffset = 4;
constexpr std::size_t kFootXOffset = 8;
constexpr std::size_t kFootYOffset = 10;
constexpr std::size_t kCamXOffset = 12;
constexpr std::size_t kCamYOffset = 16;
constexpr std::size_t kCamYawOffset = 20;
constexpr std::size_t kClockTickOffset = 24;
constexpr std::size_t kEnvFlagsOffset = 28;
// Off-screen sentinel for actor positions that the scene header does not carry.
constexpr std::int16_t kNoActorPosition = -1000;

std::size_t MaskBytes()
{
    return static_cast<std::size_t>(WideLogicalWidth()) * kWideBaseHeight * kRgbaBytesPerPixel;
}

void SavePage(std::uint8_t* info, std::size_t page)
{
    const auto& gpu = ActiveGPU();
    const auto& page_state = gpu.present.pages[page];
    const auto& field = page_state.environment;
    std::memset(info, 0, kPageInfoBytes);
    if (!page_state.light)
    {
        return;
    }
    info[0] = page_state.light;
    info[1] = page_state.light_sources;
    info[2] = static_cast<std::uint8_t>(field.region);
    info[kWalkingOffset] = field.walking != 0;
    core::WriteLe32(info + kFrameOffset, field.frame);
    core::WriteLe16(info + kFootXOffset, static_cast<std::uint16_t>(field.foot_x));
    core::WriteLe16(info + kFootYOffset, static_cast<std::uint16_t>(field.foot_y));
    core::WriteLe32(info + kCamXOffset, std::bit_cast<std::uint32_t>(field.cam_x));
    core::WriteLe32(info + kCamYOffset, std::bit_cast<std::uint32_t>(field.cam_y));
    core::WriteLe32(info + kCamYawOffset, std::bit_cast<std::uint32_t>(field.cam_yaw));
    core::WriteLe32(info + kClockTickOffset, field.clock_tick);
    info[kEnvFlagsOffset] = field.flags;
}

void RestorePage(const std::uint8_t* info, std::size_t page)
{
    auto& gpu = ActiveGPU();
    auto& page_state = gpu.present.pages[page];
    page_state.light = info[0] != 0 && info[2] <= SceneOutdoorBattle;
    page_state.light_sources = info[1] != 0;
    page_state.ClearAuxAttachments();
    page_state.light_tick.reset();
    gpu.present.pending_world_env.reset();
    if (page_state.light)
    {
        FieldEnvironment env{};
        env.region = static_cast<SceneEnvironment>(info[2]);
        env.frame = core::ReadLe32(info + kFrameOffset);
        env.foot_x = static_cast<std::int16_t>(core::ReadLe16(info + kFootXOffset));
        env.foot_y = static_cast<std::int16_t>(core::ReadLe16(info + kFootYOffset));
        env.walking = info[kWalkingOffset] != 0;
        env.cam_x = std::bit_cast<float>(core::ReadLe32(info + kCamXOffset));
        env.cam_y = std::bit_cast<float>(core::ReadLe32(info + kCamYOffset));
        env.cam_yaw = std::bit_cast<float>(core::ReadLe32(info + kCamYawOffset));
        env.clock_tick = core::ReadLe32(info + kClockTickOffset);
        env.flags = info[kEnvFlagsOffset];
        env.active_actor_x = kNoActorPosition;
        env.active_actor_y = kNoActorPosition;
        env.target_actor_x = kNoActorPosition;
        env.target_actor_y = kNoActorPosition;
        gpu.present.pages[page].environment = env;
    }
}

void ApplyGPURegisters(const psx::GPURegisters& registers)
{
    ActiveGPU().present.scene_aspect.Reset();
    ActiveGPU().present.guest_draw_tick = 0;
    static_cast<psx::GPURegisters&>(ActiveGPU()) = registers;
    ActiveGPU().targets.rgb24_dirty = true;
    const int sw = ActiveGPU().area_end_x - ActiveGPU().area_start_x + 1;
    const int sh = ActiveGPU().area_end_y - ActiveGPU().area_start_y + 1;
    ActiveGPU().batch.scissor =
        (sw <= 0 || sh <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVRAM({ActiveGPU().area_start_x, ActiveGPU().area_start_y, sw, sh});
}

}

void Sdl3VideoBackend::CaptureScene(std::vector<std::uint8_t>& out)
{
    out.clear();
    const auto& gpu = ActiveGPU();
    const auto& mask = PostPass(PostSlot::LightMask);
    if (!gpu.LightingEnabled() || !mask.target ||
        !std::cmp_equal(mask.target_w, WideLogicalWidth()) ||
        (!gpu.present.pages[0].light && !gpu.present.pages[1].light))
    {
        return;
    }
    const auto bytes = MaskBytes();
    out.resize(kSceneHeader + bytes);
    core::WriteLe32(out.data() + kMaskSizeOffset, static_cast<std::uint32_t>(bytes));
    auto* pixels = out.data() + kSceneHeader;
    if (!DownloadTextureRegion(mask.target.Get(), 0, 0, WideLogicalWidth(), kWideBaseHeight,
                               pixels))
    {
        out.clear();
        return;
    }
    for (std::size_t page = 0; page < gpu.present.pages.size(); ++page)
    {
        SavePage(out.data() + (page * kPageInfoBytes), page);
        if (!gpu.present.pages[page].light)
        {
            std::memset(pixels + (page * (bytes / 2)), 0, bytes / 2);
        }
    }
    psx::AppendSceneOwners(out);
}

void Sdl3VideoBackend::RestoreScene(std::span<const std::uint8_t> data)
{
    const auto bytes = MaskBytes();
    if (!ActiveGPU().LightingEnabled() || data.size() < kSceneHeader + bytes ||
        core::ReadLe32(data.data() + kMaskSizeOffset) != bytes)
    {
        return;
    }
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    auto* target = EnsurePostTarget(PostPass(PostSlot::LightMask), width, kWideBaseHeight);
    if (!target)
    {
        return;
    }
    Uint32 offset = 0;
    auto* mapped = MapUploadTransfer(static_cast<Uint32>(bytes), offset);
    if (!mapped)
    {
        return;
    }
    std::memcpy(mapped, data.data() + kSceneHeader, bytes);
    SDL_UnmapGPUTransferBuffer(ActiveGPU().res.device.get(), ActiveGPU().res.upload_transfer.Get());
    if (UploadTransferToTexture(target, offset, width, {0, 0, WideLogicalWidth(), kWideBaseHeight}))
    {
        RestorePage(data.data(), 0);
        RestorePage(data.data() + kPageInfoBytes, 1);
        ActiveGPU().present.scene_fade.Reset();
        psx::RestoreSceneOwners(data.subspan(kSceneHeader + bytes));
    }
}

bool ReadCanonicalVRAM16(std::span<std::uint8_t> vram_out)
{
    if (!ActiveGPU().res.IsReady() || !ActiveGPU().targets.vram_1x ||
        vram_out.size() != kVRAMRgb5551Bytes)
    {
        return false;
    }
    Draw_FlushBuffer();
    ActiveGPU().targets.vram_rgba_scratch.resize(kVRAMBytes);
    if (!DownloadTextureRegion(ActiveGPU().targets.vram_1x.Get(), 0, 0, kVRAMWidth, kVRAMHeight,
                               ActiveGPU().targets.vram_rgba_scratch.data()))
    {
        return false;
    }
    ConvertRgbaToRgb5551Le16(ActiveGPU().targets.vram_rgba_scratch.data(), vram_out.data(),
                             kVRAMPixels);
    return true;
}

bool CaptureVRAMAndGPUSnapshot(std::vector<std::uint8_t>& vram_out,
                               std::vector<std::uint8_t>& gpu_out)
{
    // A pending StoreImage still owns a caller buffer on the live timeline.
    if (ActiveGPU().res.readback_count != 0U)
    {
        return false;
    }
    vram_out.resize(kVRAMRgb5551Bytes);
    if (!ReadCanonicalVRAM16(vram_out))
    {
        vram_out.clear();
        return false;
    }
    return ActiveGPU().Encode(gpu_out);
}

bool RestoreShadowForSnapshot(std::span<const std::uint8_t> vram_in, bool rgb24)
{
    const bool want_shadow = ActiveGPU().present.texture_scale > 0 || rgb24;
    if (want_shadow)
    {
        ActiveGPU().targets.rgb24_shadow.resize(kVRAMPixels);
        core::CopyLe16ToNative(vram_in, ActiveGPU().targets.rgb24_shadow);
        ActiveGPU().targets.rgb24_shadow_valid = true;
    }
    else
    {
        ReleaseRgb24Shadow();
    }
    return want_shadow;
}

bool Sdl3VideoBackend::ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                                        std::span<const std::uint8_t> gpu_in) const noexcept
{
    return psx::GPURegisters::Decode(vram_in, gpu_in).has_value();
}

void ResetRestoredSceneState(GPUContext& gpu) noexcept
{
    gpu.batch.clip_to_viewport = false;
    gpu.present.scene_aspect.Reset();
    gpu.present.scene_layer = psx::SceneLayer::Inactive;
    ClearLightPages();
    gpu.present.scene_fade.Reset();
    gpu.motion_state.replay_world_layer = false;
    gpu.motion_state.replay_dirty = false;
}

bool RestoreVRAMAndGPUSnapshot(std::span<const std::uint8_t> vram_in,
                               std::span<const std::uint8_t> gpu_in)
{
    const auto registers = psx::GPURegisters::Decode(vram_in, gpu_in);
    if (!ActiveGPU().res.IsReady() || !ActiveGPU().targets.vram_1x ||
        ActiveGPU().res.readback_count != 0U || !registers)
    {
        return false;
    }
    Draw_FlushBuffer();
    ResetFieldMotion();
    ActiveGPU().motion_state.frame_replay.Clear();
    Uint32 offset = 0;
    auto* mapped = MapUploadTransfer(kVRAMBytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    ConvertRgb5551Le16ToRgba(vram_in.data(), mapped, kVRAMPixels);
    SDL_UnmapGPUTransferBuffer(ActiveGPU().res.device.get(), ActiveGPU().res.upload_transfer.Get());

    const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
    if (!UploadTransferToTexture(ActiveGPU().targets.vram_1x.Get(), offset,
                                 static_cast<Uint32>(kVRAMWidth), full))
    {
        return false;
    }
    const bool want_shadow = RestoreShadowForSnapshot(vram_in, registers->display_rgb24);
    RebuildClutStpMaskFromVram(vram_in);
    ApplyGPURegisters(*registers);
    ResetRestoredSceneState(ActiveGPU());
    MarkVRAMDirty(full);
    if (want_shadow)
    {
        MarkShadowTilesValid(full);
    }
    ClearAllHwBlendDepth();
    if (HasDisplayTarget())
    {
        const SDL_Rect scaled_full = ScaleRect(full, ActiveRenderScale());
        BlitTexture(ActiveGPU().targets.vram_1x.Get(), full, ActiveGPU().targets.display_nx.Get(),
                    scaled_full, false);
        ActiveGPU().targets.msaa_dirty_rect = scaled_full;
        ActiveGPU().targets.msaa_needs_resolve = false;
    }
    if (ActiveGPU().targets.wide_target)
    {
        SyncVRAMDisplayBuffersToWide();
    }
    return true;
}

} // namespace platform::gfx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace platform::gfx;
    using namespace platform::gfx::detail;

    void ClearScaledTargets(const SDL_Rect& area, std::uint8_t r5, std::uint8_t g5, std::uint8_t b5)
    {
        if (ActiveGPU().display_rgb24)
        {
            return;
        }
        if (HasDisplayTarget() && IsMainDisplayScissor(area))
        {
            const unsigned rs = ActiveRenderScale();
            const SDL_Rect scaled = ScaleRect(area, rs);
            FillTargetRect(ActiveGPU().targets.display_nx.Get(), kVRAMWidth * rs, kVRAMHeight * rs,
                           scaled, r5, g5, b5);
            QueueDisplaySeed(scaled);
        }
        if (psx::WidescreenHostExtraCols() > 0 && IsMainDisplayScissor(area) &&
            (EnsureWideTarget() || static_cast<bool>(ActiveGPU().targets.wide_target)))
        {
            const SDL_Rect wide_area = WideScissorRect(area, psx::WidescreenHostExtraCols());
            const SDL_Rect scaled_wide =
                ScaleRect(wide_area, ActiveGPU().targets.wide_target_scale);
            FillTargetRect(ActiveGPU().targets.wide_target.Get(), ActiveGPU().targets.wide_target_w,
                           ActiveGPU().targets.wide_target_h, scaled_wide, r5, g5, b5);
            QueueWideSeed(scaled_wide);
        }
    }

    void ResetClearedOverlayPages(const SDL_Rect& area)
    {
        constexpr int kPageHeight = kWideBaseHeight / 2;
        if (!IsFullWidthMainDisplayScissor(area) || area.h < kPageHeight)
        {
            return;
        }
        auto& gpu = ActiveGPU();
        for (std::size_t p = 0; p < 2U; ++p)
        {
            const int py = static_cast<int>(p) * kPageHeight;
            if (area.y <= py && (area.y + area.h) >= (py + kPageHeight))
            {
                gpu.present.pages[p].ClearOverlayLayers();
            }
        }
    }

    void Draw_ClearImage(const psx::VideoRect* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0 ||
            (!ActiveGPU().res.device && !InitPlatform()))
        {
            return;
        }
        Draw_FlushBuffer();
        const SDL_Rect area = ClampToVRAM({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        auto& gpu = ActiveGPU();
        const std::uint8_t r5 = To15BitChannel(r);
        const std::uint8_t g5 = To15BitChannel(g);
        const std::uint8_t b5 = To15BitChannel(b);
        FillTargetRect(gpu.targets.vram_1x.Get(), kVRAMWidth, kVRAMHeight, area, r5, g5, b5);
        if (gpu.targets.rgb24_shadow_valid)
        {
            constexpr unsigned kShiftG = 5U;
            constexpr unsigned kShiftB = 10U;
            const auto word = static_cast<std::uint16_t>(
                (static_cast<unsigned>(r) >> kColor8To5Shift) |
                ((static_cast<unsigned>(g) >> kColor8To5Shift) << kShiftG) |
                ((static_cast<unsigned>(b) >> kColor8To5Shift) << kShiftB));
            UpdateRgb24ShadowFill(area, word);
            MarkShadowTilesValid(area);
        }
        MarkVRAMDirty(area);
        ResetHwBlendDepth(area);
        InvalidateClutStpMask(area);
        ClearScaledTargets(area, r5, g5, b5);
        BeginFieldPage(area, r5, g5, b5);
        ResetClearedOverlayPages(area);
    }

    const std::uint16_t* ResolveLoadImageSource(const GPUPacketWord* p)
    {
        return psx::ResolveLoadImagePointer(p);
    }

    void MirrorLoadImageToDisplayTargets(const SDL_Rect& area)
    {
        auto& gpu = ActiveGPU();
        if (gpu.display_rgb24)
        {
            return;
        }
        if (HasDisplayTarget() && IsMainDisplayScissor(area))
        {
            const SDL_Rect scaled = ScaleRect(area, ActiveRenderScale());
            BlitTexture(gpu.targets.vram_1x.Get(), area, gpu.targets.display_nx.Get(), scaled,
                        false);
            QueueDisplaySeed(scaled);
        }
        if (psx::WidescreenHostExtraCols() > 0 && IsMainDisplayScissor(area) && EnsureWideTarget())
        {
            const int extra = psx::WidescreenHostExtraCols();
            const unsigned scale = gpu.targets.wide_target_scale;
            const SDL_Rect wide_dst{area.x + extra, area.y, area.w, area.h};
            const SDL_Rect scaled_wide = ScaleRect(wide_dst, scale);
            const bool full_width = area.x == 0 && area.w == kWideBaseWidth;
            if (full_width)
            {
                const SDL_Rect left_margin = ScaleRect({0, area.y, extra, area.h}, scale);
                const SDL_Rect right_margin =
                    ScaleRect({extra + kWideBaseWidth, area.y, extra, area.h}, scale);
                FillTargetRect(gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                               gpu.targets.wide_target_h, left_margin, 0, 0, 0);
                FillTargetRect(gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                               gpu.targets.wide_target_h, right_margin, 0, 0, 0);
            }
            BlitTexture(gpu.targets.vram_1x.Get(), area, gpu.targets.wide_target.Get(), scaled_wide,
                        false);
            QueueWideSeed(full_width ? ScaleRect(WideScissorRect(area, extra), scale)
                                     : scaled_wide);
        }
    }

    bool UploadLoadImageRegion(const psx::VideoRect& rect, const SDL_Rect& area,
                               const std::uint16_t* src_words, std::size_t pixels)
    {
        const auto bytes = static_cast<Uint32>(pixels * kRgbaBytesPerPixel);
        Uint32 base_offset = 0;
        auto* mapped = MapUploadTransfer(bytes, base_offset);
        if (mapped == nullptr)
        {
            return false;
        }
        ConvertRgb5551ToRgba(src_words, mapped, pixels);
        auto& gpu = ActiveGPU();
        SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.upload_transfer.Get());

        const auto offset =
            base_offset + static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) *
                                              kRgbaBytesPerPixel);
        if (!UploadTransferToTexture(gpu.targets.vram_1x.Get(), offset, static_cast<Uint32>(rect.w),
                                     area))
        {
            return false;
        }
        if (gpu.targets.rgb24_shadow_valid)
        {
            UpdateRgb24ShadowLoad(rect, area, src_words);
            MarkShadowTilesValid(area);
        }
        UpdateClutStpMaskFromLoad(rect, area, src_words);
        MarkVRAMDirty(area);
        ResetHwBlendDepth(area);
        MirrorLoadImageToDisplayTargets(area);
        return true;
    }

    bool CanSkipCachedUpload(const SDL_Rect& area, const std::uint16_t* src_words,
                             std::size_t pixels, bool can_cache, std::uint64_t& out_hash)
    {
        if (!can_cache)
        {
            return false;
        }
        if constexpr (std::endian::native == std::endian::little)
        {
            out_hash = core::FastHash64(
                {reinterpret_cast<const std::uint8_t*>(src_words), pixels * sizeof(std::uint16_t)});
        }
        else
        {
            out_hash = core::Fnv1a64Le16(std::span<const std::uint16_t>(src_words, pixels));
        }
        if (!LookupUploadCache(area, out_hash))
        {
            return false;
        }
        ++ActiveGPU().targets.upload_skips;
        return true;
    }

    bool IsValidLoadImageRequest(const psx::VideoRect* rect, const GPUPacketWord* p)
    {
        return rect != nullptr && p != nullptr && rect->w > 0 && rect->h > 0 &&
               rect->w * rect->h <= kVRAMWidth * kVRAMHeight &&
               (ActiveGPU().res.device || InitPlatform());
    }

    void Draw_LoadImage(const psx::VideoRect* rect, const GPUPacketWord* p)
    {
        if (!IsValidLoadImageRequest(rect, p))
        {
            return;
        }
        const SDL_Rect area = ClampToVRAM({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        if (ActiveGPU().batch.vertex_count > 0 &&
            OverlapsTileBits(ActiveGPU().batch.pending_tiles, area))
        {
            Draw_FlushBuffer();
        }
        ++ActiveGPU().targets.upload_total;
        const std::uint16_t* src_words = ResolveLoadImageSource(p);
        const std::size_t pixels =
            static_cast<std::size_t>(rect->w) * static_cast<std::size_t>(rect->h);
        const bool can_cache = !ActiveGPU().display_rgb24 && area.x == rect->x &&
                               area.y == rect->y && area.w == rect->w && area.h == rect->h;
        std::uint64_t content_hash = 0U;
        if (CanSkipCachedUpload(area, src_words, pixels, can_cache, content_hash))
        {
            return;
        }
        if (ActiveGPU().batch.vertex_count > 0 && ActiveGPU().batch.batch_has_texture &&
            OverlapsTileBits(ActiveGPU().batch.batch_sample_tiles, area))
        {
            Draw_FlushBuffer();
        }
        if (!UploadLoadImageRegion(*rect, area, src_words, pixels))
        {
            return;
        }
        NoteClutRowUpload(area);
        NoteTexturePageUpload(area);
        if (can_cache)
        {
            RecordUploadCache(area, content_hash);
        }
    }

    bool RecordStoreImageDownload(SDL_GPUCommandBuffer* cmd, const psx::VideoRect& rect)
    {
        const ScopedCopyPass copy(cmd);
        if (!copy)
        {
            return false;
        }
        const SDL_GPUTextureRegion region{ActiveGPU().targets.vram_1x.Get(),
                                          0,
                                          0,
                                          static_cast<Uint32>(rect.x),
                                          static_cast<Uint32>(rect.y),
                                          0,
                                          static_cast<Uint32>(rect.w),
                                          static_cast<Uint32>(rect.h),
                                          1};
        const SDL_GPUTextureTransferInfo transfer{
            ActiveGPU().res.download_transfer.Get(), ActiveGPU().res.readback_used,
            static_cast<Uint32>(rect.w), static_cast<Uint32>(rect.h)};
        SDL_DownloadFromGPUTexture(copy.Get(), &region, &transfer);
        return true;
    }

    bool TryReadStoreImageFromShadow(const psx::VideoRect& rect, GPUPacketWord* p) noexcept
    {
        const platform::gfx::GPUContext& gpu = ActiveGPU();
        const SDL_Rect area{rect.x, rect.y, rect.w, rect.h};
        if (gpu.res.readback_count != 0 || !HasRgb24Shadow() || !AreShadowTilesValid(area))
        {
            return false;
        }
        if (gpu.batch.index_count > 0 && SDL_HasRectIntersection(&gpu.batch.pending_box, &area))
        {
            return false;
        }
        const auto* shadow = gpu.targets.rgb24_shadow.data();
        auto* dst = reinterpret_cast<std::uint16_t*>(p);
        const auto row_words = static_cast<std::size_t>(rect.w);
        const auto row_bytes = row_words * sizeof(std::uint16_t);
        for (int row = 0; row < rect.h; ++row)
        {
            const auto src_off = (static_cast<std::size_t>(rect.y + row) * kVRAMWidth) +
                                 static_cast<std::size_t>(rect.x);
            std::memcpy(dst + (static_cast<std::size_t>(row) * row_words), shadow + src_off,
                        row_bytes);
        }
        return true;
    }

    void Draw_StoreImage(const psx::VideoRect* rect, GPUPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 || rect->x < 0 ||
            rect->y < 0 || rect->x + rect->w > kVRAMWidth || rect->y + rect->h > kVRAMHeight ||
            !ActiveGPU().res.device || !ActiveGPU().targets.vram_1x)
        {
            return;
        }
        if (TryReadStoreImageFromShadow(*rect, p))
        {
            return;
        }
        const Uint32 bytes =
            static_cast<Uint32>(rect->w) * static_cast<Uint32>(rect->h) * kRgbaBytesPerPixel;
        if (ActiveGPU().res.readback_count == kMaxPendingStores ||
            ActiveGPU().res.readback_used + bytes > kVRAMBytes)
        {
            Draw_ExequeSync();
        }
        Draw_FlushBuffer();
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr || !RecordStoreImageDownload(cmd, *rect))
        {
            return;
        }
        FlushTextureUploadBatch(ActiveGPU().res.cmd);
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        ActiveGPU().res.readback_fence.Reset(
            dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().res.cmd));
        ActiveGPU().res.cmd = nullptr;
        ActiveGPU().res.upload_used = 0;
        ActiveGPU().res.upload_needs_cycle = true;
        ResetGeometryRingCursors();
        ResetTexScaleTransferCursor();
        ActiveGPU().res.readbacks[ActiveGPU().res.readback_count++] = {
            ActiveGPU().res.readback_used, rect->w, rect->h, p};
        ActiveGPU().res.readback_used =
            (ActiveGPU().res.readback_used + bytes + kReadbackAlign - 1U) & ~(kReadbackAlign - 1U);
    }

    int Draw_ExequeSync(void)
    {
        if (ActiveGPU().res.readback_count == 0)
        {
            return 0;
        }
        SDL_GPUDevice* dev = ActiveGPU().res.device.get();
        if (ActiveGPU().res.readback_fence)
        {
            SDL_GPUFence* raw = ActiveGPU().res.readback_fence.Get();
            SDL_WaitForGPUFences(dev, true, &raw, 1);
            ActiveGPU().res.readback_fence.Reset();
        }
        const auto* mapped = static_cast<const std::uint8_t*>(
            SDL_MapGPUTransferBuffer(dev, ActiveGPU().res.download_transfer.Get(), false));
        if (mapped != nullptr)
        {
            for (std::size_t i = 0; i < ActiveGPU().res.readback_count; ++i)
            {
                const ReadbackEntry& entry = ActiveGPU().res.readbacks[i];
                ConvertRgbaToRgb5551Words(mapped + entry.offset, entry.dst,
                                          static_cast<std::size_t>(entry.w) *
                                              static_cast<std::size_t>(entry.h));
            }
            SDL_UnmapGPUTransferBuffer(dev, ActiveGPU().res.download_transfer.Get());
        }
        ActiveGPU().res.readback_count = 0;
        ActiveGPU().res.readback_used = 0;
        return 0;
    }

    void MirrorMoveImageWideCopy(SDL_GPUCopyPass* copy, const SDL_Rect& src_r, int dx, int dy,
                                 bool overlaps)
    {
        const SDL_Rect dst_r{dx, dy, src_r.w, src_r.h};
        if (psx::WidescreenHostExtraCols() <= 0 || ActiveGPU().display_rgb24 ||
            !ActiveGPU().targets.wide_target || !IsMainDisplayScissor(src_r) ||
            !IsMainDisplayScissor(dst_r) || !EnsureWideDst())
        {
            return;
        }
        const int extra = psx::WidescreenHostExtraCols();
        const bool full_w = src_r.x == 0 && dx == 0 && src_r.w == kWideBaseWidth;
        const SDL_Rect wide_src_r = full_w ? SDL_Rect{0, src_r.y, WideLogicalWidth(), src_r.h}
                                           : SDL_Rect{src_r.x + extra, src_r.y, src_r.w, src_r.h};
        const int wide_dx = full_w ? 0 : (dx + extra);
        CopyMoveImageTarget(copy, ActiveGPU().targets.wide_target.Get(),
                            ActiveGPU().targets.wide_dst.Get(), wide_src_r, wide_dx, dy, overlaps,
                            static_cast<int>(ActiveGPU().targets.wide_target_scale));
        if (ActiveGPU().targets.wide_msaa_target)
        {
            const SDL_Rect wide_dst_r{wide_dx, dy, wide_src_r.w, wide_src_r.h};
            MarkMsaaDirtyRect(ActiveGPU().targets.wide_msaa_dirty_rect,
                              ScaleRect(wide_dst_r, ActiveGPU().targets.wide_target_scale));
        }
    }

    bool EnsureLightMaskDst(unsigned width)
    {
        auto& gpu = ActiveGPU();
        if (width == 0U || !gpu.res.device)
        {
            return false;
        }
        if (!gpu.targets.light_mask_dst || gpu.targets.light_mask_dst_w != width)
        {
            gpu.targets.light_mask_dst =
                CreateVRAMTexture(width, kWideBaseHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
            gpu.targets.light_mask_dst_w = gpu.targets.light_mask_dst ? width : 0U;
        }
        return static_cast<bool>(gpu.targets.light_mask_dst);
    }

    SDL_GPUTexture* EnsureMaterialNormalDst(unsigned width)
    {
        auto& gpu = ActiveGPU();
        if (width == 0U || !gpu.res.device)
        {
            return nullptr;
        }
        if (!gpu.targets.material_normal_dst || gpu.targets.material_normal_dst_w != width)
        {
            gpu.targets.material_normal_dst =
                CreateVRAMTexture(width, kWideBaseHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
            gpu.targets.material_normal_dst_w = gpu.targets.material_normal_dst ? width : 0U;
        }
        return gpu.targets.material_normal_dst.Get();
    }

    SDL_GPUTexture* EnsureBattleActorDst(unsigned width)
    {
        auto& gpu = ActiveGPU();
        if (width == 0U || !gpu.res.device)
        {
            return nullptr;
        }
        if (!gpu.targets.battle_actor_dst || gpu.targets.battle_actor_dst_w != width)
        {
            gpu.targets.battle_actor_dst =
                CreateVRAMTexture(width, kWideBaseHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
            gpu.targets.battle_actor_dst_w = gpu.targets.battle_actor_dst ? width : 0U;
        }
        return gpu.targets.battle_actor_dst.Get();
    }

    bool CanMirrorMoveImageLightMask(const platform::gfx::GPUContext& gpu, const SDL_Rect& src_r,
                                     const SDL_Rect& dst_r, int src_page, int dst_page,
                                     int page_height)
    {
        if (src_page < 0 || src_page > 1 || dst_page < 0 || dst_page > 1)
        {
            return false;
        }
        const auto sp = static_cast<std::size_t>(src_page);
        const bool active = gpu.LightingEnabled() || gpu.present.BattleRevealActiveFor(
                                                         gpu.present.pages[sp].environment.region);
        const auto& mask = PostPass(PostSlot::LightMask);
        if (!active || gpu.display_rgb24 || !mask.target ||
            !std::cmp_equal(mask.target_w, WideLogicalWidth()) || !IsMainDisplayScissor(src_r) ||
            !IsMainDisplayScissor(dst_r))
        {
            return false;
        }
        return (src_r.y + src_r.h) <= ((src_page + 1) * page_height) &&
               (dst_r.y + src_r.h) <= ((dst_page + 1) * page_height) &&
               gpu.present.pages[sp].light && EnsureLightMaskDst(mask.target_w);
    }

    void MirrorOptionalMask(SDL_GPUCopyPass* copy, bool enabled, PostSlot slot,
                            SDL_GPUTexture* (*ensure_dst)(unsigned), const SDL_Rect& mask_src_r,
                            int mask_dx, int dy, bool overlaps)
    {
        const auto& pass = PostPass(slot);
        if (!enabled || !pass.target || !std::cmp_equal(pass.target_w, WideLogicalWidth()))
        {
            return;
        }
        if (SDL_GPUTexture* dst_tex = ensure_dst(pass.target_w))
        {
            CopyMoveImageTarget(copy, pass.target.Get(), dst_tex, mask_src_r, mask_dx, dy, overlaps,
                                1);
        }
    }

    void CopyLightPageMetadata(platform::gfx::GPUContext& gpu, std::size_t sp, std::size_t dp)
    {
        gpu.present.pages[dp].MirrorFrom(gpu.present.pages[sp], platform::CurrentVideoTick());
    }

    void MirrorMoveImageLightMaskCopy(SDL_GPUCopyPass* copy, const SDL_Rect& src_r, int dx, int dy,
                                      bool overlaps)
    {
        constexpr int kPageHeight = kWideBaseHeight / 2;
        auto& gpu = ActiveGPU();
        const SDL_Rect dst_r{dx, dy, src_r.w, src_r.h};
        const int src_page = src_r.y / kPageHeight;
        const int dst_page = dy / kPageHeight;
        if (!CanMirrorMoveImageLightMask(gpu, src_r, dst_r, src_page, dst_page, kPageHeight))
        {
            return;
        }
        const int extra = psx::WidescreenHostExtraCols();
        const bool full_w = src_r.x == 0 && dx == 0 && src_r.w == kWideBaseWidth;
        const SDL_Rect mask_src_r = full_w ? SDL_Rect{0, src_r.y, WideLogicalWidth(), src_r.h}
                                           : SDL_Rect{src_r.x + extra, src_r.y, src_r.w, src_r.h};
        const int mask_dx = full_w ? 0 : (dx + extra);
        CopyMoveImageTarget(copy, PostPass(PostSlot::LightMask).target.Get(),
                            gpu.targets.light_mask_dst.Get(), mask_src_r, mask_dx, dy, overlaps, 1);
        const auto sp = static_cast<std::size_t>(src_page);
        MirrorOptionalMask(copy, gpu.present.pages[sp].material_normal, PostSlot::MaterialNormal,
                           EnsureMaterialNormalDst, mask_src_r, mask_dx, dy, overlaps);
        MirrorOptionalMask(copy, gpu.present.pages[sp].battle_reveal, PostSlot::BattleActor,
                           EnsureBattleActorDst, mask_src_r, mask_dx, dy, overlaps);
        if (gpu.targets.scene_depth_mrt_supported && gpu.present.pages[sp].scene_depth)
        {
            MirrorOptionalMask(copy, true, PostSlot::SceneDepth, EnsureSceneDepthDst, mask_src_r,
                               mask_dx, dy, overlaps);
        }
        if (full_w && src_r.h == kPageHeight && src_r.y == src_page * kPageHeight &&
            dy == dst_page * kPageHeight)
        {
            CopyLightPageMetadata(gpu, sp, static_cast<std::size_t>(dst_page));
        }
    }

    void MirrorMoveImageWideFromOffscreen(const SDL_Rect& src_r, const SDL_Rect& dst_r)
    {
        if (psx::WidescreenHostExtraCols() <= 0 || ActiveGPU().display_rgb24 ||
            !ActiveGPU().targets.wide_target || IsMainDisplayScissor(src_r) ||
            !IsMainDisplayScissor(dst_r))
        {
            return;
        }
        const SDL_Rect wide_dst_r{dst_r.x + psx::WidescreenHostExtraCols(), dst_r.y, dst_r.w,
                                  dst_r.h};
        const SDL_Rect scaled_dst = ScaleRect(wide_dst_r, ActiveGPU().targets.wide_target_scale);
        BlitTexture(ActiveGPU().targets.vram_1x.Get(), dst_r, ActiveGPU().targets.wide_target.Get(),
                    scaled_dst, false);
        if (ActiveGPU().targets.wide_msaa_target)
        {
            MarkMsaaDirtyRect(ActiveGPU().targets.wide_msaa_dirty_rect, scaled_dst);
        }
    }

    void SaturateHwBlendDepthIfMoved(const SDL_Rect& src_r, const SDL_Rect& dst_r) noexcept
    {
        const int sx0 = src_r.x >> kHwDepthTileShift;
        const int sx1 = (src_r.x + src_r.w - 1) >> kHwDepthTileShift;
        const int sy0 = src_r.y >> kHwDepthTileShift;
        const int sy1 = (src_r.y + src_r.h - 1) >> kHwDepthTileShift;
        std::uint8_t max_depth = 0U;
        const auto& depth = ActiveGPU().batch.hw_blend_depth;
        for (int ty = sy0; ty <= sy1; ++ty)
        {
            const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
            for (int tx = sx0; tx <= sx1; ++tx)
            {
                max_depth = std::max(max_depth, depth[row + static_cast<std::size_t>(tx)]);
            }
        }
        if (max_depth == 0U)
        {
            return;
        }
        const int dx0 = dst_r.x >> kHwDepthTileShift;
        const int dx1 = (dst_r.x + dst_r.w - 1) >> kHwDepthTileShift;
        const int dy0 = dst_r.y >> kHwDepthTileShift;
        const int dy1 = (dst_r.y + dst_r.h - 1) >> kHwDepthTileShift;
        for (int ty = dy0; ty <= dy1; ++ty)
        {
            const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
            for (int tx = dx0; tx <= dx1; ++tx)
            {
                auto& cell = ActiveGPU().batch.hw_blend_depth[row + static_cast<std::size_t>(tx)];
                cell = std::max(cell, max_depth);
            }
        }
    }

    void FinishMoveImageMetadata(const SDL_Rect& src_r, const SDL_Rect& dst_r)
    {
        MirrorMoveImageWideFromOffscreen(src_r, dst_r);
        SaturateHwBlendDepthIfMoved(src_r, dst_r);
        UpdateRgb24ShadowMove(src_r, dst_r.x, dst_r.y);
        if (AreShadowTilesValid(src_r))
        {
            MarkShadowTilesValid(dst_r);
        }
        else
        {
            MarkShadowTilesInvalid(dst_r);
        }
        MarkVRAMDirty(dst_r);
    }

    bool ExecuteMoveImagePass(SDL_GPUCommandBuffer* cmd, const SDL_Rect& src_r, int dx, int dy)
    {
        const ScopedCopyPass copy(cmd);
        if (!copy)
        {
            return false;
        }
        const SDL_Rect dst_r{dx, dy, src_r.w, src_r.h};
        const bool overlaps = RectsIntersect(src_r, dst_r);
        CopyMoveImageTarget(copy.Get(), ActiveGPU().targets.vram_1x.Get(),
                            ActiveGPU().targets.vram_sample.Get(), src_r, dx, dy, overlaps, 1);
        if (HasDisplayTarget() && EnsureDstNx())
        {
            const unsigned rs = ActiveRenderScale();
            CopyMoveImageTarget(copy.Get(), ActiveGPU().targets.display_nx.Get(),
                                ActiveGPU().targets.dst_nx.Get(), src_r, dx, dy, overlaps,
                                static_cast<int>(rs));
            MarkMsaaDirtyRect(ActiveGPU().targets.msaa_dirty_rect,
                              ActiveGPU().targets.msaa_target ? ScaleRect(dst_r, rs) : SDL_Rect{});
        }
        MirrorMoveImageWideCopy(copy.Get(), src_r, dx, dy, overlaps);
        MirrorMoveImageLightMaskCopy(copy.Get(), src_r, dx, dy, overlaps);
        return true;
    }

    void Draw_MoveImage(const psx::VideoRect* rect, unsigned int x, unsigned int y)
    {
        if (rect == nullptr || (std::cmp_equal(rect->x, x) && std::cmp_equal(rect->y, y)))
        {
            return;
        }
        const int sx = core::Clamp(static_cast<int>(rect->x), 0, kVRAMWidth - 1);
        const int sy = core::Clamp(static_cast<int>(rect->y), 0, kVRAMHeight - 1);
        const int dx = core::Clamp(static_cast<int>(x), 0, kVRAMWidth - 1);
        const int dy = core::Clamp(static_cast<int>(y), 0, kVRAMHeight - 1);
        const int cw =
            core::Clamp(static_cast<int>(rect->w), 0, std::min(kVRAMWidth - sx, kVRAMWidth - dx));
        const int ch =
            core::Clamp(static_cast<int>(rect->h), 0, std::min(kVRAMHeight - sy, kVRAMHeight - dy));
        Draw_FlushBuffer();
        SDL_GPUCommandBuffer* cmd = (cw > 0 && ch > 0) ? AcquireCmd() : nullptr;
        if (cmd == nullptr)
        {
            return;
        }
        ResolveAllActiveMsaaTargets(cmd);
        if (!ExecuteMoveImagePass(cmd, {sx, sy, cw, ch}, dx, dy))
        {
            return;
        }
        FinishMoveImageMetadata({sx, sy, cw, ch}, {dx, dy, cw, ch});
        InvalidateClutStpMask({dx, dy, cw, ch});
    }
}
// NOLINTEND(readability-identifier-naming)
