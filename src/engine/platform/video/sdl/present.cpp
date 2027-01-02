#include "engine/core/log/log.h"
#include "engine/core/log/profile.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/math.h"
#include "engine/core/math/simd_dispatch.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/host_video.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "internal.h"
#include "psx/gpu/video.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
void MoviePlaybackState::Arm(std::unique_ptr<IMovieSource> next) noexcept
{
    source = std::move(next);
    phase = source ? MoviePhase::Armed : MoviePhase::Idle;
    start_tick = 0U;
    last_tick.reset();
}

void MoviePlaybackState::StartIfArmed(std::uint64_t now_tick) noexcept
{
    if (source && phase == MoviePhase::Armed)
    {
        start_tick = now_tick;
        last_tick.reset();
        phase = MoviePhase::Playing;
    }
}

void MoviePlaybackState::Reset() noexcept
{
    source.reset();
    phase = MoviePhase::Idle;
    start_tick = 0U;
    last_tick.reset();
}

bool GPUPresentConfig::SceneAspectState::OnSceneLayer(std::uint8_t env_flags, psx::SceneLayer layer,
                                                      bool display_rgb24,
                                                      std::uint64_t vblank_tick) noexcept
{
    if ((env_flags & SceneEnvFlagWidescreenScene) != 0U)
    {
        mode = SceneAspectMode::ExplicitWide;
        return false;
    }
    if ((env_flags & SceneEnvFlagStandard4x3Scene) != 0U)
    {
        const bool was_wide = mode == SceneAspectMode::ExplicitWide;
        mode = SceneAspectMode::Explicit4x3;
        return was_wide;
    }
    if (layer == psx::SceneLayer::World && !display_rgb24)
    {
        OnWorldLease(vblank_tick);
    }
    return false;
}

namespace detail
{
void RegionIndex::Insert(std::size_t index, const SDL_Rect& rect) noexcept
{
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const int x0 = std::clamp(rect.x / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int x1 = std::clamp((rect.x + rect.w - 1) / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int y0 = std::clamp(rect.y / kRegionGridCellSize, 0, kRegionGridRows - 1);
    const int y1 = std::clamp((rect.y + rect.h - 1) / kRegionGridCellSize, 0, kRegionGridRows - 1);
    const std::size_t word = index >> 6U;
    const std::uint64_t bit = 1ULL << (index & 63U);
    for (int cy = y0; cy <= y1; ++cy)
    {
        const std::size_t row =
            static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols);
        for (int cx = x0; cx <= x1; ++cx)
        {
            cells[row + static_cast<std::size_t>(cx)][word] |= bit;
        }
    }
}

void RegionIndex::Remove(std::size_t index, const SDL_Rect& rect) noexcept
{
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const int x0 = std::clamp(rect.x / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int x1 = std::clamp((rect.x + rect.w - 1) / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int y0 = std::clamp(rect.y / kRegionGridCellSize, 0, kRegionGridRows - 1);
    const int y1 = std::clamp((rect.y + rect.h - 1) / kRegionGridCellSize, 0, kRegionGridRows - 1);
    const std::size_t word = index >> 6U;
    const std::uint64_t clear_mask = ~(1ULL << (index & 63U));
    for (int cy = y0; cy <= y1; ++cy)
    {
        const std::size_t row =
            static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols);
        for (int cx = x0; cx <= x1; ++cx)
        {
            cells[row + static_cast<std::size_t>(cx)][word] &= clear_mask;
        }
    }
}

namespace
{
void UnpackRgb24RowScalar(const std::uint8_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    for (std::size_t p = 0U; p < pixels; ++p)
    {
        dst[(p * 4U) + 0U] = src[(p * 3U) + 0U];
        dst[(p * 4U) + 1U] = src[(p * 3U) + 1U];
        dst[(p * 4U) + 2U] = src[(p * 3U) + 2U];
        dst[(p * 4U) + 3U] = kOpaqueAlpha;
    }
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((target("ssse3"))) void
UnpackRgb24RowSsse3(const std::uint8_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    const __m128i shuf = _mm_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1);
    const __m128i alpha = _mm_set1_epi32(static_cast<int>(0xFF000000U));
    std::size_t p = 0U;
    for (; p + 5U <= pixels; p += 4U)
    {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + (p * 3U)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + (p * 4U)),
                         _mm_or_si128(_mm_shuffle_epi8(v, shuf), alpha));
    }
    if (p < pixels)
    {
        UnpackRgb24RowScalar(src + (p * 3U), dst + (p * 4U), pixels - p);
    }
}

__attribute__((target("avx2"))) void UnpackRgb24RowAvx2(const std::uint8_t* src, std::uint8_t* dst,
                                                        std::size_t pixels) noexcept
{
    const __m256i shuf = _mm256_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1, 0,
                                          1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1);
    const __m256i alpha = _mm256_set1_epi32(static_cast<int>(0xFF000000U));
    std::size_t p = 0U;
    for (; p + 10U <= pixels; p += 8U)
    {
        const __m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + (p * 3U)));
        const __m128i hi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + (p * 3U) + 12U));
        const __m256i v = _mm256_set_m128i(hi, lo);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + (p * 4U)),
                            _mm256_or_si256(_mm256_shuffle_epi8(v, shuf), alpha));
    }
    if (p < pixels)
    {
        UnpackRgb24RowSsse3(src + (p * 3U), dst + (p * 4U), pixels - p);
    }
}
#endif

#if defined(__ARM_NEON)
void UnpackRgb24RowNeon(const std::uint8_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    const uint8x8_t alpha = vdup_n_u8(kOpaqueAlpha);
    std::size_t p = 0U;
    for (; p + 8U <= pixels; p += 8U)
    {
        const uint8x8x3_t rgb = vld3_u8(src + (p * 3U));
        uint8x8x4_t rgba{};
        rgba.val[0] = rgb.val[0];
        rgba.val[1] = rgb.val[1];
        rgba.val[2] = rgb.val[2];
        rgba.val[3] = alpha;
        vst4_u8(dst + (p * 4U), rgba);
    }
    if (p < pixels)
    {
        UnpackRgb24RowScalar(src + (p * 3U), dst + (p * 4U), pixels - p);
    }
}
#endif

using UnpackRgb24Fn = void (*)(const std::uint8_t*, std::uint8_t*, std::size_t) noexcept;

constexpr std::array<UnpackRgb24Fn, core::math::kSimdIsaCount> kRgb24UnpackTable = {{
    &UnpackRgb24RowScalar,
    &UnpackRgb24RowScalar,
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    &UnpackRgb24RowSsse3,
    &UnpackRgb24RowAvx2,
    &UnpackRgb24RowAvx2,
#else
    &UnpackRgb24RowScalar,
    &UnpackRgb24RowScalar,
    &UnpackRgb24RowScalar,
#endif
#if defined(__ARM_NEON)
    &UnpackRgb24RowNeon,
#else
    &UnpackRgb24RowScalar,
#endif
}};

void FinishOpening(GPUContext& gpu)
{
    if (gpu.movie.phase == MoviePhase::Playing)
    {
        if (gpu.movie.source)
        {
            core::Log::Info("disc", "Opening repeated {} fields", gpu.movie.source->Repeats());
        }
        gpu.movie.Reset();
        gpu.movie.phase = MoviePhase::Finished;
    }
}

enum class PresentMode : std::uint8_t
{
    Running,
    Paused,
};

PresentRect FitRectToWindow(float aspect, int win_w, int win_h) noexcept
{
    if (win_w <= 0 || win_h <= 0)
    {
        return {0, 0, 0, 0};
    }
    if (!std::isfinite(aspect) || aspect <= 0.0F)
    {
        return {0, 0, win_w, win_h};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    PresentRect r{};
    if (win_aspect > aspect)
    {
        r.h = win_h;
        r.w = core::math::Clamp(core::math::RoundAwayFromZero(static_cast<float>(win_h) * aspect),
                                1, win_w);
    }
    else
    {
        r.w = win_w;
        r.h = core::math::Clamp(core::math::RoundAwayFromZero(static_cast<float>(win_w) / aspect),
                                1, win_h);
    }
    r.x = (win_w - r.w) / 2;
    r.y = (win_h - r.h) / 2;
    return r;
}

PresentRect IntegerRectInWindow(int win_w, int win_h, int disp_w, int disp_h,
                                float fallback_aspect) noexcept
{
    if (win_w <= 0 || win_h <= 0 || disp_w <= 0 || disp_h <= 0)
    {
        return FitRectToWindow(fallback_aspect, win_w, win_h);
    }
    const int scale = std::min(win_w / disp_w, win_h / disp_h);
    if (scale < 1)
    {
        return FitRectToWindow(fallback_aspect, win_w, win_h);
    }
    const int w = disp_w * scale;
    const int h = disp_h * scale;
    return {(win_w - w) / 2, (win_h - h) / 2, w, h};
}

PresentLayout ZoomFillLayout(int win_w, int win_h, PresentRect full_src,
                             float display_aspect) noexcept
{
    if (win_w <= 0 || win_h <= 0)
    {
        return {full_src, {0, 0, 0, 0}};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    const PresentRect dst{0, 0, win_w, win_h};
    PresentRect src = full_src;
    if (std::isfinite(display_aspect) && display_aspect > 0.0F && display_aspect < win_aspect &&
        full_src.h > 0)
    {
        const float keep = display_aspect / win_aspect;
        const int crop_h = core::math::Clamp(
            static_cast<int>(std::lround(static_cast<float>(full_src.h) * keep)), 1, full_src.h);
        src.y = full_src.y + ((full_src.h - crop_h) / 2);
        src.h = crop_h;
    }
    else if (std::isfinite(display_aspect) && display_aspect > win_aspect && full_src.w > 0)
    {
        const float keep = win_aspect / display_aspect;
        const int crop_w = core::math::Clamp(
            static_cast<int>(std::lround(static_cast<float>(full_src.w) * keep)), 1, full_src.w);
        src.x = full_src.x + ((full_src.w - crop_w) / 2);
        src.w = crop_w;
    }
    return {src, dst};
}

}

unsigned char* AllocRgb24Region(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0 || w > kVRAMWidth || h > kVRAMHeight)
    {
        return nullptr;
    }
    const auto width_u = static_cast<std::size_t>(w);
    const auto height_u = static_cast<std::size_t>(h);
    core::memory::UniqueMalloc<unsigned char> pixels =
        core::memory::MakeUniqueCalloc<unsigned char>(width_u * height_u * kRgb24BytesPerPixel);
    if (!pixels || x < 0 || x >= kVRAMWidth || y >= kVRAMHeight || y <= -h ||
        !ActiveGPU().targets.rgb24_shadow_valid ||
        ActiveGPU().targets.rgb24_shadow.size() != kVRAMPixels)
    {
        return pixels.release();
    }
    const int words = std::min(((w * kRgb24BytesPerPixel) + 1) / 2, kVRAMWidth - x);
    const auto words_u = static_cast<std::size_t>(words);
    const int first = y < 0 ? -y : 0;
    const int last = std::min(h, kVRAMHeight - y);
    const std::size_t row_bytes = std::min(words_u * 2U, width_u * kRgb24BytesPerPixel);
    for (int row = first; row < last; ++row)
    {
        const auto row_u = static_cast<std::size_t>(row);
        const auto src_y = static_cast<std::size_t>(y) + static_cast<std::size_t>(row);
        const auto* src_words = ActiveGPU().targets.rgb24_shadow.data() + (src_y * kVRAMWidth) + x;
        std::memcpy(pixels.get() + (row_u * width_u * kRgb24BytesPerPixel), src_words, row_bytes);
    }
    return pixels.release();
}

bool WidePresentActive() noexcept
{
    const GPUContext& gpu = ActiveGPU();
    return gpu.targets.wide_target && CanUseWideDisplay(gpu);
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
    const std::size_t pixels = row_bytes / kRgb24BytesPerPixel;
    const auto unpack_row = core::math::ActiveSimdKernel(kRgb24UnpackTable);
    for (int row = first; row < last; ++row)
    {
        const auto* src_words = ActiveGPU().targets.rgb24_shadow.data() +
                                (static_cast<std::size_t>(ActiveGPU().disp_y + row) * kVRAMWidth) +
                                ActiveGPU().disp_x;
        auto* out_row = dst + (static_cast<std::size_t>(row) * width_u * kRgbaBytesPerPixel);
        if constexpr (std::endian::native == std::endian::little)
        {
            unpack_row(reinterpret_cast<const std::uint8_t*>(src_words), out_row, pixels);
        }
        else
        {
            for (std::size_t p = 0; p < pixels; ++p)
            {
                const std::size_t base = p * kRgb24BytesPerPixel;
                for (std::size_t c = 0; c < 3U; ++c)
                {
                    const std::uint16_t w = src_words[(base + c) >> 1U];
                    out_row[(p * 4U) + c] = static_cast<std::uint8_t>(
                        ((base + c) & 1U) == 0U ? (w & kByteMask) : (w >> kByteShift));
                }
                out_row[(p * 4U) + kAlphaChannel] = kOpaqueAlpha;
            }
        }
    }
}

void SyncVramShadowNeed(GPUContext& gpu)
{
    if (gpu.display_rgb24 || gpu.present.texture_scale > 0)
    {
        (void)EnsureRgb24Shadow();
    }
    else
    {
        ReleaseRgb24Shadow();
    }
}

void TransitionDisplayColorMode(GPUContext& gpu, bool prev_rgb24)
{
    if (!prev_rgb24 && gpu.display_rgb24)
    {
        gpu.targets.rgb24_shadow.assign(kVRAMPixels, 0U);
        gpu.targets.rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
        gpu.targets.rgb24_tex.Reset();
        gpu.targets.rgb24_tex_w = 0U;
        gpu.targets.rgb24_tex_h = 0U;
        gpu.targets.rgb24_dirty = true;
        if (gpu.movie.source && gpu.disp_on)
        {
            gpu.movie.StartIfArmed(CurrentVideoTick());
        }
    }
    else if (prev_rgb24 && !gpu.display_rgb24)
    {
        FinishOpening(gpu);
        SyncVramShadowNeed(gpu);
        constexpr SDL_Rect kDisplayRegion{0, 0, 512, kWideBaseHeight};
        if (gpu.res.IsDeviceReady() && gpu.targets.vram_1x)
        {
            FillTargetRect(gpu.targets.vram_1x.Get(), kVRAMWidth, kVRAMHeight, kDisplayRegion, 0, 0,
                           0);
            MarkVRAMDirty(kDisplayRegion);
            if (HasDisplayTarget())
            {
                const unsigned rs = ActiveRenderScale();
                const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
                const SDL_Rect scaled_full = ScaleRect(full, rs);
                BlitTexture(gpu.targets.vram_1x.Get(), full, gpu.targets.display_nx.Get(),
                            scaled_full, false);
                gpu.targets.msaa_dirty_rect = scaled_full;
                gpu.targets.msaa_needs_resolve = false;
            }
            if (gpu.targets.wide_target)
            {
                const SDL_Rect wide_full{0, 0, static_cast<int>(gpu.targets.wide_target_w),
                                         static_cast<int>(gpu.targets.wide_target_h)};
                FillTargetRect(gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                               gpu.targets.wide_target_h, wide_full, 0, 0, 0);
                SyncVRAMDisplayBuffersToWide();
            }
        }
    }
}

int EffectiveDisplayWidth() noexcept
{
    return WidePresentActive() ? kWideBaseWidth + (2 * GetWidescreenExtraCols())
                               : ActiveGPU().disp_w;
}

DisplayViewport BuildDisplayViewport(const GPUContext& gpu) noexcept
{
    const auto& p = gpu.present;
    const SDL_Rect& r = p.last_dst_rect;
    if (p.last_src_w > 0.0F && p.last_src_h > 0.0F)
    {
        return DisplayViewport{
            .x = r.x,
            .y = r.y,
            .w = r.w,
            .h = r.h,
            .disp_w = std::max(1, static_cast<int>(std::lround(p.last_src_w))),
            .disp_h = std::max(1, static_cast<int>(std::lround(p.last_src_h))),
            .src_x0 = p.last_src_x0,
            .src_y0 = p.last_src_y0,
            .src_w = p.last_src_w,
            .src_h = p.last_src_h,
        };
    }
    const int eff_w = EffectiveDisplayWidth();
    const int eff_h = std::max(1, gpu.disp_h);
    const float extra = static_cast<float>(eff_w - gpu.disp_w) * 0.5F;
    return DisplayViewport{
        .x = r.x,
        .y = r.y,
        .w = r.w,
        .h = r.h,
        .disp_w = eff_w,
        .disp_h = eff_h,
        .src_x0 = -extra,
        .src_y0 = 0.0F,
        .src_w = static_cast<float>(std::max(1, eff_w)),
        .src_h = static_cast<float>(eff_h),
    };
}

void DrawFullscreenPassUbo(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                           SDL_GPUTexture* target_tex, bool clear_target,
                           const SDL_Rect& viewport_rect,
                           std::span<const SDL_GPUTextureSamplerBinding> bindings, const void* ubo,
                           Uint32 ubo_size, bool cycle_target)
{
    DrawFullscreenPassUbos(cmd, pipe, target_tex, clear_target, viewport_rect, bindings, ubo,
                           ubo_size, nullptr, 0U, cycle_target);
}

void DrawFullscreenPassEx(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                          std::span<SDL_GPUTexture* const> target_textures, bool clear_target,
                          const SDL_Rect& viewport_rect,
                          std::span<const SDL_GPUTextureSamplerBinding> bindings,
                          std::span<const UniformBufferSlice> ubos, bool cycle_target)
{
    std::array<SDL_GPUColorTargetInfo, kMaxColorTargets> color_targets{};
    Uint32 target_count = 0U;
    const bool do_cycle =
        cycle_target && !clear_target && ActiveGPU().res.policy.cycle_transient_targets;
    for (SDL_GPUTexture* tex : target_textures)
    {
        if (tex != nullptr && target_count < kMaxColorTargets)
        {
            auto& ct = color_targets[target_count++];
            ct.texture = tex;
            ct.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
            ct.load_op = clear_target ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE;
            ct.store_op = SDL_GPU_STOREOP_STORE;
            ct.cycle = do_cycle;
        }
    }
    if (target_count == 0U)
    {
        return;
    }
    const ScopedRenderPass pass(cmd, color_targets.data(), target_count);
    if (!pass)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass.Get(), pipe);
    const SDL_GPUViewport viewport{static_cast<float>(viewport_rect.x),
                                   static_cast<float>(viewport_rect.y),
                                   static_cast<float>(viewport_rect.w),
                                   static_cast<float>(viewport_rect.h),
                                   0.0F,
                                   1.0F};
    SDL_SetGPUViewport(pass.Get(), &viewport);
    SDL_BindGPUFragmentSamplers(pass.Get(), 0, bindings.data(),
                                static_cast<Uint32>(bindings.size()));
    const std::size_t ubo_count = std::min(ubos.size(), kMaxFragmentUboSlots);
    for (std::size_t slot = 0U; slot < ubo_count; ++slot)
    {
        if (ubos[slot].data != nullptr && ubos[slot].size > 0U)
        {
            SDL_PushGPUFragmentUniformData(cmd, static_cast<Uint32>(slot), ubos[slot].data,
                                           ubos[slot].size);
        }
    }
    SDL_DrawGPUPrimitives(pass.Get(), kPresentTriangleVertices, 1, 0, 0);
}

void DrawFullscreenPassUbos(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                            SDL_GPUTexture* target_tex, bool clear_target,
                            const SDL_Rect& viewport_rect,
                            std::span<const SDL_GPUTextureSamplerBinding> bindings,
                            const void* ubo0, Uint32 ubo0_size, const void* ubo1, Uint32 ubo1_size,
                            bool cycle_target, SDL_GPUTexture* extra_target_tex)
{
    std::array<SDL_GPUTexture*, 2> targets{target_tex, extra_target_tex};
    const std::span<SDL_GPUTexture* const> target_span{targets.data(),
                                                       extra_target_tex != nullptr ? 2U : 1U};
    std::array<UniformBufferSlice, 2> ubos{{{ubo0, ubo0_size}, {ubo1, ubo1_size}}};
    const std::span<const UniformBufferSlice> ubo_span{
        ubos.data(), (ubo1 != nullptr && ubo1_size > 0U) ? 2U : 1U};
    DrawFullscreenPassEx(cmd, pipe, target_span, clear_target, viewport_rect, bindings, ubo_span,
                         cycle_target);
}

void DrawFullscreenPassBindings(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                                SDL_GPUTexture* target_tex, bool clear_target,
                                const SDL_Rect& viewport_rect,
                                std::span<const SDL_GPUTextureSamplerBinding> bindings,
                                const PresentUbo& ubo, bool cycle_target)
{
    DrawFullscreenPassUbo(cmd, pipe, target_tex, clear_target, viewport_rect, bindings, &ubo,
                          static_cast<Uint32>(sizeof(ubo)), cycle_target);
}

void DrawFullscreenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                        SDL_GPUTexture* target_tex, bool clear_target,
                        const SDL_Rect& viewport_rect, SDL_GPUTexture* src_tex,
                        const PresentUbo& ubo, bool cycle_target)
{
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{src_tex, ActiveGPU().res.linear_sampler.Get()}}};
    DrawFullscreenPassBindings(cmd, pipe, target_tex, clear_target, viewport_rect, bindings, ubo,
                               cycle_target);
}

SDL_GPUTextureFormat ScenePostFmt() noexcept
{
    const auto& present = ActiveGPU().present;
    const bool linear_scene =
        present.light_controls.diorama_details &&
        (present.SceneEffectsEnabled() || present.field_effects.Enabled() ||
         present.post_effects.bloom != 0 || present.post_effects.depth_of_field != 0);
    return ((present.HdrActive() || linear_scene) && present.feature_caps.supports_hdr_float)
               ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
               : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

namespace
{
bool ShouldSkipLayerComposite(const GPUContext& gpu, const PassSource& cur,
                              LayerIsolationDebugMode mode) noexcept
{
    return mode == LayerIsolationDebugMode::Disabled || gpu.display_rgb24 ||
           gpu.present.debug_show_vram || cur.tex == nullptr || cur.rect.w <= 0 || cur.rect.h <= 0;
}

void EmitWideLayerFlattenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                              SDL_GPUTexture* ui_tex, SDL_GPUTexture* top_tex, std::size_t page)
{
    auto& gpu = ActiveGPU();
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const unsigned scale = std::max(1U, gpu.targets.wide_target_scale);
    const SDL_Rect page_rect{0, static_cast<int>(page) * kPageHeight * static_cast<int>(scale),
                             static_cast<int>(gpu.targets.wide_target_w),
                             kPageHeight * static_cast<int>(scale)};
    ResolveMsaaTargetIfNeeded(cmd, gpu.targets.wide_msaa_target.Get(),
                              gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                              gpu.targets.wide_target_h, gpu.targets.wide_msaa_dirty_rect,
                              gpu.targets.wide_msaa_needs_resolve);
    {
        const ScopedCopyPass copy(cmd);
        if (!copy)
        {
            return;
        }
        CopyTextureRegion(copy.Get(), gpu.targets.wide_target.Get(), gpu.targets.wide_dst.Get(),
                          page_rect);
    }
    const LayerCompositeUbo ubo{
        .src_rect = {static_cast<float>(page_rect.x), static_cast<float>(page_rect.y),
                     static_cast<float>(page_rect.w), static_cast<float>(page_rect.h)},
        .layer_uv_rect = {0.0F, 0.0F, 1.0F, 1.0F},
        .tex_size = {static_cast<float>(std::max(1U, gpu.targets.wide_target_w)),
                     static_cast<float>(std::max(1U, gpu.targets.wide_target_h))},
        .flags = {static_cast<float>(ui_tex != nullptr), static_cast<float>(top_tex != nullptr)},
    };
    const std::array<SDL_GPUTextureSamplerBinding, 3> bindings = {{
        {gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
        {ui_tex != nullptr ? ui_tex : gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
        {top_tex != nullptr ? top_tex : gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
    }};
    DrawFullscreenPassUbo(cmd, pipe, gpu.targets.wide_target.Get(), false, page_rect, bindings,
                          &ubo, static_cast<Uint32>(sizeof(ubo)));
    MarkMsaaDirtyRect(gpu.targets.wide_msaa_dirty_rect, page_rect);
}

} // namespace

void RunLayerCompositePass(FrameCommands cmd, PassSource& cur, const SDL_Rect& orig_src_rect,
                           const SDL_Rect& dst_rect, int page_y, bool midpoint)
{
    auto& gpu = ActiveGPU();
    const LayerIsolationDebugMode mode = gpu.present.layer_isolation_debug;
    if (ShouldSkipLayerComposite(gpu, cur, mode))
    {
        return;
    }
    const std::size_t page = DisplayPageIndex(page_y);
    const auto& ui_res = PostPass(page == 0U ? PostSlot::GameUIPage0 : PostSlot::GameUIPage1);
    const auto& top_res = PostPass(page == 0U ? PostSlot::TopFadePage0 : PostSlot::TopFadePage1);
    const bool has_ui = gpu.present.pages[page].HasGameUI() && ui_res.target;
    const bool has_top = gpu.present.pages[page].HasTopFade() && top_res.target;
    const auto& present = gpu.present;
    const auto tone =
        present.light_controls.diorama_details && mode == LayerIsolationDebugMode::Composite
            ? present.hdr.tonemap
            : TonemapMode::None;
    // Keep the same color space at world edges when a menu opens. At native
    // size a single sample can defer the curve to the display encoder.
    const bool display_effect = present.display_effect != DisplayEffect::None &&
                                !IsWorldStylisticDisplayEffect(present.display_effect);
    const auto filter = static_cast<OutputFilter>(present.present_shader);
    const bool resample = cur.rect.w != dst_rect.w || cur.rect.h != dst_rect.h;
    const bool mixes_pixels = filter == OutputFilter::Fsr1 || filter == OutputFilter::Cas ||
                              filter == OutputFilter::PixelArtSmooth ||
                              (resample && filter != OutputFilter::Nearest);
    const bool needs_rgb =
        (cur.Linear() || tone != TonemapMode::None) && (display_effect || mixes_pixels);
    auto* facets = present.facet_shadows ? PostPass(PostSlot::BloomExcess).target.Get()
                                         : ResolveFacetSurface(gpu, page, midpoint);
    if (mode == LayerIsolationDebugMode::Composite && !has_ui && !has_top && !needs_rgb && !facets)
    {
        return;
    }
    const int out_w = CappedPostDim(cur.rect.w, dst_rect.w);
    const int out_h = CappedPostDim(cur.rect.h, dst_rect.h);
    const auto dst_w = static_cast<unsigned>(out_w);
    const auto dst_h = static_cast<unsigned>(out_h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto& comp_slot = PostPass(PostSlot::LayerComposite);
    SDL_GPUTexture* out_tex = EnsurePostTarget(comp_slot, dst_w, dst_h, post_fmt);
    auto* pipe =
        facets ? EnsurePostPipeline(PostPass(PostSlot::FacetComposite), kFacetCompositeFragSpv,
                                    kFacetCompositeFragSpvLen, post_fmt, 4U)
               : EnsureLayerCompositePipeline(post_fmt);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return;
    }
    const bool carry = facets && !display_effect && filter != OutputFilter::Fsr1 &&
                       !present.HdrActive() && mode == LayerIsolationDebugMode::Composite;
    const auto alpha = present.facet_shadows ? FacetAlpha::Attenuation : FacetAlpha::InverseWeight;
    const unsigned color_flags = static_cast<unsigned>(present.HdrActive()) |
                                 (cur.Linear() ? LayerCompositeUbo::kLinearInput : 0U) |
                                 (carry ? LayerCompositeUbo::kCarryFacet : 0U) |
                                 (present.facet_shadows ? LayerCompositeUbo::kShadowPlane : 0U);
    const LayerCompositeUbo ubo{
        .src_rect = {static_cast<float>(cur.rect.x), static_cast<float>(cur.rect.y),
                     static_cast<float>(cur.rect.w), static_cast<float>(cur.rect.h)},
        .layer_uv_rect = ComputeLayerUvRect(gpu, orig_src_rect, page, midpoint),
        .tex_size = {static_cast<float>(std::max(1U, cur.tex_w)),
                     static_cast<float>(std::max(1U, cur.tex_h))},
        .flags = {static_cast<float>(has_ui), static_cast<float>(has_top)},
        .mode_info = {static_cast<float>(mode), static_cast<float>(tone),
                      static_cast<float>(color_flags),
                      HdrHeadroom(present.hdr, present.active_hdr_mode)},
        .facet_rect = BuildDepthRectUbo(gpu, orig_src_rect, midpoint, page),
        .facet_gain = present.facet_gain,
    };
    const std::array<SDL_GPUTextureSamplerBinding, 4> bindings = {{
        {cur.tex, gpu.res.linear_sampler.Get()},
        {has_ui ? ui_res.target.Get() : cur.tex, gpu.res.sampler.Get()},
        {has_top ? top_res.target.Get() : cur.tex, gpu.res.sampler.Get()},
        {facets, gpu.res.sampler.Get()},
    }};
    const SDL_Rect out_rect{0, 0, out_w, out_h};
    DrawFullscreenPassUbo(cmd, pipe, out_tex, false, out_rect,
                          std::span{bindings}.first(facets ? 4U : 3U), &ubo,
                          static_cast<Uint32>(sizeof(ubo)), true);
    cur = {out_tex,
           out_rect,
           dst_w,
           dst_h,
           present.light_controls.diorama_details ? SceneColor::DisplayRgb : SceneColor::GameRgb,
           carry ? alpha : FacetAlpha::None};
}

void FlattenLayerPagesToWideTarget(FrameCommands cmd, std::size_t page)
{
    auto& gpu = ActiveGPU();
    if (gpu.present.layer_isolation_debug != LayerIsolationDebugMode::Composite ||
        !gpu.targets.wide_target)
    {
        return;
    }
    const auto& ui_res = PostPass(page == 0U ? PostSlot::GameUIPage0 : PostSlot::GameUIPage1);
    const auto& top_res = PostPass(page == 0U ? PostSlot::TopFadePage0 : PostSlot::TopFadePage1);
    SDL_GPUTexture* ui_tex = gpu.present.pages[page].HasGameUI() ? ui_res.target.Get() : nullptr;
    SDL_GPUTexture* top_tex = gpu.present.pages[page].HasTopFade() ? top_res.target.Get() : nullptr;
    if ((ui_tex == nullptr && top_tex == nullptr) || !EnsureWideDst())
    {
        return;
    }
    constexpr Uint32 kLayerCompositeSamplers = 3U;
    SDL_GPUGraphicsPipeline* pipe = EnsurePostPipeline(
        PostPass(PostSlot::LayerCompositeWide), kLayerCompositeFragSpv, kLayerCompositeFragSpvLen,
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, kLayerCompositeSamplers);
    if (pipe == nullptr)
    {
        return;
    }
    EmitWideLayerFlattenPass(cmd, pipe, ui_tex, top_tex, page);
    gpu.present.pages[page].ClearOverlayLayers();
}

PresentUbo MakePresentUbo(const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                          const SDL_Rect& dst_rect, float param0) noexcept
{
    return PresentUbo{
        .src_x = static_cast<float>(src_rect.x),
        .src_y = static_cast<float>(src_rect.y),
        .src_w = static_cast<float>(src_rect.w),
        .src_h = static_cast<float>(src_rect.h),
        .tex_w = static_cast<float>(std::max(1U, src_tex_w)),
        .tex_h = static_cast<float>(std::max(1U, src_tex_h)),
        .dst_w = static_cast<float>(dst_rect.w),
        .dst_h = static_cast<float>(dst_rect.h),
        .preset = param0,
        .disp_h = static_cast<float>(std::max(1, ActiveGPU().disp_h)),
        .disp_w = static_cast<float>(std::max(1, EffectiveDisplayWidth())),
        .pad = 0.0F,
    };
}

PresentUbo BuildPresentPassUbo(const PassSource& cur, const SDL_Rect& dst_rect,
                               int output_filter) noexcept
{
    PresentUbo pubo =
        MakePresentUbo(cur.rect, cur.tex_w, cur.tex_h, dst_rect, static_cast<float>(output_filter));
    pubo.pad = static_cast<float>(ActiveGPU().present.light_controls.diorama_details);
    if (cur.Linear())
    {
        pubo.pad = 3.0F; // Linear scene directly to the display encoder.
    }
    if (output_filter == static_cast<int>(OutputFilter::Cas))
    {
        const int cas = ActiveGPU().present.post_effects.cas_sharpness;
        constexpr float kPercentScale = 100.0F;
        pubo.disp_h = cas > 0 ? static_cast<float>(cas) / kPercentScale : 0.0F;
    }
    return pubo;
}

namespace
{

void DrawDisplayOutput(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target_tex,
                       SDL_GPUTextureFormat target_fmt, const PassSource& cur,
                       const SDL_Rect& dst_rect, int output_filter, HdrSwapchainMode swapchain)
{
    SDL_GPUGraphicsPipeline* pipe = EnsurePresentPipeline(target_fmt);
    if (pipe == nullptr)
    {
        BlitTexture(cur.tex, cur.rect, target_tex, dst_rect, true,
                    ActiveGPU().present.present_linear);
        return;
    }
    const PresentUbo pubo = BuildPresentPassUbo(cur, dst_rect, output_filter);
    const auto& hdr = ActiveGPU().present.hdr;
    const PresentHdrUbo hdr_ubo{
        .swapchain_mode = static_cast<float>(swapchain),
        .tonemap_mode = static_cast<float>(cur.color == SceneColor::DisplayRgb ? TonemapMode::None
                                                                               : hdr.tonemap),
        .paper_white_nits = ClampHdrPaperWhiteNits(hdr.paper_white_nits),
        .peak_nits = ClampHdrPeakNits(hdr.peak_nits),
        .facet_alpha = static_cast<std::uint32_t>(cur.facet_alpha),
    };
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{cur.tex, ActiveGPU().res.linear_sampler.Get()}}};
    DrawFullscreenPassUbos(cmd, pipe, target_tex, true, dst_rect, bindings, &pubo,
                           static_cast<Uint32>(sizeof(pubo)), &hdr_ubo,
                           static_cast<Uint32>(sizeof(hdr_ubo)));
}

bool UseFlattenedGuestFrame(const GPUContext& gpu) noexcept
{
    return gpu.present.light_controls.diorama_details && SceneTargetAllocationFailed(gpu) &&
           CanUseWideDisplay(gpu);
}

void DrawPresentPass(FrameCommands cmd, SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                     SDL_GPUTexture* src_tex, const SDL_Rect& src_rect, unsigned src_tex_w,
                     unsigned src_tex_h, const SDL_Rect& dst_rect)
{
    if (!ActiveGPU().res.linear_sampler || dst_rect.w <= 0 || dst_rect.h <= 0 || src_rect.w <= 0 ||
        src_rect.h <= 0)
    {
        BlitTexture(src_tex, src_rect, target_tex, dst_rect, true,
                    ActiveGPU().present.present_linear);
        return;
    }

    const bool dbg_vram = ActiveGPU().present.debug_show_vram;
    const PostAaMode post_aa = dbg_vram ? PostAaMode::None : ActiveGPU().present.post_aa_mode;
    const DisplayEffect disp_effect =
        dbg_vram ? DisplayEffect::None : ActiveGPU().present.display_effect;
    int output_filter = dbg_vram ? 1 : ActiveGPU().present.present_shader;
    PassSource cur{src_tex, src_rect, src_tex_w, src_tex_h};
    if (UseFlattenedGuestFrame(ActiveGPU()))
    {
        // Guest VRAM already contains the HUD. Only encode the flattened image for the display.
        cur.color = SceneColor::DisplayRgb;
        if (output_filter == static_cast<int>(OutputFilter::Fsr1))
        {
            output_filter = static_cast<int>(OutputFilter::Bilinear);
        }
        DrawDisplayOutput(cmd, target_tex, target_fmt, cur, dst_rect, output_filter,
                          ActiveGPU().present.active_hdr_mode);
        return;
    }
    const bool midpoint = src_tex == ActiveGPU().motion_state.motion.target.Get();
    const int page_y = midpoint ? ActiveGPU().motion_state.motion.page : ActiveGPU().disp_y;

    if (!dbg_vram && ActiveGPU().scene_filter_fn)
    {
        ActiveGPU().scene_filter_fn(cmd, cur);
    }
    if (!dbg_vram && ActiveGPU().post_filter_fn != nullptr &&
        ActiveGPU().post_filter_fn(cmd, cur, target_tex, target_fmt, dst_rect, post_aa, disp_effect,
                                   output_filter, src_rect, page_y, midpoint))
    {
        return;
    }

    DrawDisplayOutput(cmd, target_tex, target_fmt, cur, dst_rect, output_filter,
                      ActiveGPU().present.active_hdr_mode);
}

struct PresentSourceSpec
{
    SDL_GPUTexture* tex = nullptr;
    unsigned tex_w = 0;
    unsigned tex_h = 0;
    PresentRect full_src{};
    int disp_w = 0;
    int disp_h = 0;
    float aspect = kAspectFourThirds;
    AspectMode mode = AspectMode::Fit;
};

void CropOverscan(PresentSourceSpec& out, int target_logical_w, int page, int scale) noexcept
{
    const int clamped_disp_w = std::clamp(out.disp_w, 1, std::max(1, target_logical_w));
    const int margin = std::max(0, (target_logical_w - clamped_disp_w) / 2);
    out.disp_w = clamped_disp_w;
    out.full_src = {margin * scale, page * scale, clamped_disp_w * scale, out.disp_h * scale};
}

float DesiredExactWideAspect(const GPUContext& gpu, const PresentRect& safe_dst,
                             float base_aspect) noexcept
{
    if (safe_dst.w <= 0 || safe_dst.h <= 0)
    {
        return 0.0F;
    }
    const float screen_aspect = static_cast<float>(safe_dst.w) / static_cast<float>(safe_dst.h);
    if (gpu.present.widescreen.IsAuto())
    {
        return screen_aspect > base_aspect ? screen_aspect : 0.0F;
    }
    if (GetWidescreenExtraCols() > 0 && gpu.present.widescreen.IsPreset())
    {
        const float preset_aspect =
            ResolveWidescreenPresetAspect(gpu.present.widescreen.preset_or_cols);
        if (preset_aspect > 0.0F)
        {
            constexpr float kPresetMonitorMatchTolerance = 0.03F;
            const float rel_diff = std::abs(screen_aspect - preset_aspect) / screen_aspect;
            return rel_diff <= kPresetMonitorMatchTolerance ? screen_aspect : preset_aspect;
        }
    }
    return 0.0F;
}

void ApplyWideSourceCrop(const GPUContext& gpu, PresentSourceSpec& out, int target_logical_w,
                         int page_y, int scale, std::optional<PresentRect> safe_dst) noexcept
{
    if (safe_dst.has_value() && out.mode != AspectMode::Integer && gpu.disp_w > 0)
    {
        const float desired_aspect = DesiredExactWideAspect(gpu, *safe_dst, out.aspect);
        if (desired_aspect > 0.0F)
        {
            const ExactWideSourceCrop exact =
                ComputeExactWideSourceCrop(target_logical_w, gpu.disp_w, out.disp_h, page_y, scale,
                                           out.aspect, desired_aspect);
            out.full_src = exact.src;
            out.aspect = exact.rendered_aspect;
            out.disp_w = std::max(1, (exact.src.w + (scale / 2)) / scale);
            return;
        }
    }
    out.disp_w = EffectiveDisplayWidth();
    CropOverscan(out, target_logical_w, page_y, scale);
    if (gpu.disp_w > 0)
    {
        out.aspect *= static_cast<float>(out.disp_w) / static_cast<float>(gpu.disp_w);
    }
}

bool PresentFieldMidpoint(const GPUContext& gpu) noexcept
{
    float alpha = 0.0F;
    return CanPresentFieldMotion(gpu, alpha);
}
} // namespace

PresentTargetKind ResolvePresentTargetKind(const GPUContext& gpu, bool has_rgb24) noexcept
{
    if (!gpu.disp_on)
    {
        return PresentTargetKind::Blank;
    }
    if (gpu.present.debug_show_vram)
    {
        return PresentTargetKind::DebugVram;
    }
    if (has_rgb24)
    {
        return gpu.movie.phase == MoviePhase::Playing ? PresentTargetKind::Rgb24Movie
                                                      : PresentTargetKind::Rgb24Native;
    }
    if (PresentFieldMidpoint(gpu))
    {
        return PresentTargetKind::FieldMidpoint;
    }
    if (WidePresentActive())
    {
        return PresentTargetKind::WideTarget;
    }
    return HasDisplayTarget() ? PresentTargetKind::DisplayScaled : PresentTargetKind::Vram1x;
}

namespace
{

PresentSourceSpec ResolvePresentSource(SDL_GPUTexture* rgb24,
                                       std::optional<PresentRect> safe_dst = std::nullopt) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    PresentSourceSpec out{};
    out.disp_w = gpu.disp_w;
    out.disp_h = gpu.disp_h;
    out.aspect = gpu.present.present_aspect_mode == AspectMode::FitCrt
                     ? ConsoleDisplayAspect(gpu.disp_horiz, gpu.present.disp_v_lines,
                                            gpu.present.display_pal)
                     : kAspectFourThirds * (static_cast<float>(gpu.disp_horiz) / kBaseHorizRange);
    out.mode = gpu.present.present_aspect_mode;
    const PresentTargetKind kind = ResolvePresentTargetKind(gpu, rgb24 != nullptr);
    switch (kind)
    {
    case PresentTargetKind::Rgb24Movie:
    case PresentTargetKind::Rgb24Native:
        out.tex = rgb24;
        out.tex_w = gpu.targets.rgb24_tex_w;
        out.tex_h = gpu.targets.rgb24_tex_h;
        out.full_src = {0, 0, static_cast<int>(out.tex_w), static_cast<int>(out.tex_h)};
        return out;
    case PresentTargetKind::FieldMidpoint:
    case PresentTargetKind::WideTarget:
    {
        const auto& motion = gpu.motion_state.motion;
        const bool mid = kind == PresentTargetKind::FieldMidpoint;
        const int page = mid ? motion.page : gpu.disp_y;
        const int scale =
            static_cast<int>(std::max(1U, mid ? motion.scale : gpu.targets.wide_target_scale));
        out.tex = mid ? motion.target.Get() : gpu.targets.wide_target.Get();
        out.tex_w = mid ? motion.width * motion.scale : gpu.targets.wide_target_w;
        out.tex_h = mid ? kWideBaseHeight * motion.scale : gpu.targets.wide_target_h;
        ApplyWideSourceCrop(gpu, out, static_cast<int>(out.tex_w) / scale, page, scale, safe_dst);
        if (gpu.present.FrameLeftStage(DisplayPageIndex(page)))
        {
            // The final arena spans x=-59..335. Pan as a unit, preserving the platform,
            // original character scale, effect anchors and vertical framing.
            const int extra = (out.full_src.w / scale - kWideBaseWidth) / 2;
            const int pan = std::clamp(extra - 16, 0, 22) * scale;
            out.full_src.x -= std::min(pan, out.full_src.x);
        }
        return out;
    }
    case PresentTargetKind::DebugVram:
    case PresentTargetKind::DisplayScaled:
    case PresentTargetKind::Vram1x:
    case PresentTargetKind::Blank:
        break;
    }
    const unsigned n = ActiveRenderScale();
    const auto scale = static_cast<int>(n);
    out.tex = (kind == PresentTargetKind::DisplayScaled ||
               (kind == PresentTargetKind::DebugVram && HasDisplayTarget()))
                  ? gpu.targets.display_nx.Get()
                  : gpu.targets.vram_1x.Get();
    out.tex_w = static_cast<unsigned>(kVRAMWidth) * n;
    out.tex_h = static_cast<unsigned>(kVRAMHeight) * n;
    if (kind == PresentTargetKind::DebugVram)
    {
        out.full_src = {0, 0, kVRAMWidth * scale, kVRAMHeight * scale};
        out.disp_w = kVRAMWidth;
        out.disp_h = kVRAMHeight;
        out.aspect = static_cast<float>(kVRAMWidth) / static_cast<float>(kVRAMHeight);
        out.mode = AspectMode::Fit;
        return out;
    }
    out.full_src = {gpu.disp_x * scale, gpu.disp_y * scale, gpu.disp_w * scale, gpu.disp_h * scale};
    return out;
}

AspectMode ResolvePresentAspectMode(const GPUContext& gpu, const PresentSourceSpec& src,
                                    const PresentRect& safe_dst) noexcept
{
    if ((src.mode != AspectMode::Fit && src.mode != AspectMode::FitCrt) || safe_dst.w <= 0 ||
        safe_dst.h <= 0 || src.aspect <= 0.0F || !WidePresentActive() ||
        (!gpu.present.widescreen.IsAuto() && GetWidescreenExtraCols() <= 0))
    {
        return src.mode;
    }
    // Only snap sub-pixel rounding (< 0.2%) to fill; exact aspect comes from real 3D overscan.
    constexpr float kSubpixelSnapTolerance = 0.002F;
    const float screen_aspect = static_cast<float>(safe_dst.w) / static_cast<float>(safe_dst.h);
    const float rel_diff = std::abs(screen_aspect - src.aspect) / screen_aspect;
    return rel_diff <= kSubpixelSnapTolerance ? AspectMode::Stretch : src.mode;
}

SDL_Rect ApplyPresentShake(const PresentSourceSpec& src, SDL_Rect& src_rect,
                           const PresentRect& dst_base, bool is_rgb24) noexcept
{
    const float dx = ActiveGPU().present.shake_dx;
    const float dy = ActiveGPU().present.shake_dy;
    if (dx == 0.0F && dy == 0.0F)
    {
        return {dst_base.x, dst_base.y, dst_base.w, dst_base.h};
    }
    const float dw = static_cast<float>(std::max(1, src.disp_w));
    const float dh = static_cast<float>(std::max(1, src.disp_h));
    if (!is_rgb24 && !ActiveGPU().present.debug_show_vram && src.tex_w > 0U && src.tex_h > 0U)
    {
        const int sx = static_cast<int>(std::lround(-dx * (static_cast<float>(src_rect.w) / dw)));
        const int sy = static_cast<int>(std::lround(-dy * (static_cast<float>(src_rect.h) / dh)));
        ActiveGPU().present.ClampShakeAxis(src_rect.x, src_rect.w, static_cast<int>(src.tex_w), sx);
        ActiveGPU().present.ClampShakeAxis(src_rect.y, src_rect.h, static_cast<int>(src.tex_h), sy);
        return {dst_base.x, dst_base.y, dst_base.w, dst_base.h};
    }
    return {dst_base.x + static_cast<int>(std::lround(dx * (static_cast<float>(dst_base.w) / dw))),
            dst_base.y + static_cast<int>(std::lround(dy * (static_cast<float>(dst_base.h) / dh))),
            dst_base.w, dst_base.h};
}

void RecordPresentedSourceRect(GPUContext& gpu, const PresentSourceSpec& src,
                               const PresentRect& layout_src, bool is_rgb24) noexcept
{
    if (is_rgb24 || gpu.present.debug_show_vram)
    {
        gpu.present.last_game_frame = 0;
        gpu.present.last_src_x0 = 0.0F;
        gpu.present.last_src_y0 = 0.0F;
        gpu.present.last_src_w = static_cast<float>(std::max(1, src.disp_w));
        gpu.present.last_src_h = static_cast<float>(std::max(1, src.disp_h));
        return;
    }
    const bool midpoint = src.tex == gpu.motion_state.motion.target.Get();
    const int page_y = midpoint ? gpu.motion_state.motion.page : gpu.disp_y;
    gpu.present.last_game_frame = HostVideo().Pages().At(page_y);
    if (midpoint || src.tex == gpu.targets.wide_target.Get())
    {
        const unsigned scale =
            std::max(1U, midpoint ? gpu.motion_state.motion.scale : gpu.targets.wide_target_scale);
        const int target_logical_w = static_cast<int>(src.tex_w / scale);
        const float extra = static_cast<float>(target_logical_w - kWideBaseWidth) * 0.5F;
        const float s = static_cast<float>(scale);
        gpu.present.last_src_x0 = (static_cast<float>(layout_src.x) / s) - extra;
        gpu.present.last_src_y0 =
            (static_cast<float>(layout_src.y) / s) - static_cast<float>(page_y);
        gpu.present.last_src_w = std::max(1.0F, static_cast<float>(layout_src.w) / s);
        gpu.present.last_src_h = std::max(1.0F, static_cast<float>(layout_src.h) / s);
        return;
    }
    const float s = static_cast<float>(
        std::max(1U, src.tex == gpu.targets.display_nx.Get() ? ActiveRenderScale() : 1U));
    gpu.present.last_src_x0 =
        (static_cast<float>(layout_src.x) / s) - static_cast<float>(gpu.disp_x);
    gpu.present.last_src_y0 =
        (static_cast<float>(layout_src.y) / s) - static_cast<float>(gpu.disp_y);
    gpu.present.last_src_w = std::max(1.0F, static_cast<float>(layout_src.w) / s);
    gpu.present.last_src_h = std::max(1.0F, static_cast<float>(layout_src.h) / s);
}

void BlitDisplayToSwapchain(FrameCommands cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                            SDL_GPUTexture* rgb24)
{
    if (sc_w == 0U || sc_h == 0U)
    {
        return;
    }
    const PresentRect safe_dst = DrawableSafeArea(static_cast<int>(sc_w), static_cast<int>(sc_h));
    const PresentSourceSpec src = ResolvePresentSource(rgb24, safe_dst);
    const auto mode = ResolvePresentAspectMode(ActiveGPU(), src, safe_dst);
    PresentLayout layout = ComputePresentLayout(mode, safe_dst.w, safe_dst.h, src.full_src,
                                                src.disp_w, src.disp_h, src.aspect);
    layout.dst.x += safe_dst.x;
    layout.dst.y += safe_dst.y;
    SDL_Rect src_rect{layout.src.x, layout.src.y, layout.src.w, layout.src.h};
    ActiveGPU().present.last_dst_rect = {layout.dst.x, layout.dst.y, layout.dst.w, layout.dst.h};
    RecordPresentedSourceRect(ActiveGPU(), src, layout.src, rgb24 != nullptr);
    const SDL_Rect dst_rect = ApplyPresentShake(src, src_rect, layout.dst, rgb24 != nullptr);
    DrawPresentPass(cmd, swapchain, target_fmt, src.tex, src_rect, src.tex_w, src.tex_h, dst_rect);
}

void RenderSwapchainOverlay(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat target_fmt)
{
    IOverlayHooks* hooks = ActiveGPU().overlay_hooks;
    if (hooks == nullptr ||
        !hooks->OnPrepare({CommandBufferHandle{cmd}, static_cast<TextureFormat>(target_fmt),
                           ActiveGPU().present.last_game_frame}))
    {
        return;
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = swapchain;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_STORE;
    if (const ScopedRenderPass pass{cmd, &target, 1}; pass)
    {
        hooks->OnRender(CommandBufferHandle{cmd}, RenderPassHandle{pass.Get()});
    }
}

bool EnsurePausedSceneTarget(Uint32 sc_w, Uint32 sc_h, SDL_GPUTextureFormat fmt)
{
    auto& t = ActiveGPU().targets;
    if (t.paused_scene_tex && t.paused_scene_w == sc_w && t.paused_scene_h == sc_h &&
        t.paused_scene_fmt == fmt)
    {
        return true;
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    t.paused_scene_tex.Reset(dev, CreateFrameTexture2D(dev, sc_w, sc_h, fmt, SDL_GPU_SAMPLECOUNT_1,
                                                       SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                                           SDL_GPU_TEXTUREUSAGE_SAMPLER));
    t.paused_scene_cached_gen = 0U;
    if (!t.paused_scene_tex)
    {
        t.paused_scene_w = 0U;
        t.paused_scene_h = 0U;
        t.paused_scene_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
        return false;
    }
    t.paused_scene_w = sc_w;
    t.paused_scene_h = sc_h;
    t.paused_scene_fmt = fmt;
    return true;
}

void BlitCachedPausedScene(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* src, SDL_GPUTexture* dst,
                           Uint32 w, Uint32 h) noexcept
{
    SDL_GPUBlitInfo blit{};
    blit.source.texture = src;
    blit.source.w = w;
    blit.source.h = h;
    blit.destination.texture = dst;
    blit.destination.w = w;
    blit.destination.h = h;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
}

void PresentToSwapchain(FrameCommands cmd, SDL_GPUTexture* swapchain,
                        SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                        SDL_GPUTexture* rgb24, PresentMode mode = PresentMode::Running)
{
    GPUContext& gpu = ActiveGPU();
    if (mode == PresentMode::Running)
    {
        ++gpu.targets.paused_scene_gen;
        if (gpu.targets.paused_scene_tex)
        {
            gpu.targets.paused_scene_tex.Reset();
            gpu.targets.paused_scene_w = 0U;
            gpu.targets.paused_scene_h = 0U;
            gpu.targets.paused_scene_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
            gpu.targets.paused_scene_cached_gen = 0U;
        }
    }
    if (!gpu.disp_on)
    {
        gpu.present.last_game_frame = 0;
        SDL_GPUColorTargetInfo blank{};
        blank.texture = swapchain;
        blank.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        blank.load_op = SDL_GPU_LOADOP_CLEAR;
        blank.store_op = SDL_GPU_STOREOP_STORE;
        const ScopedRenderPass clear_pass(cmd, &blank, 1);
        (void)clear_pass;
    }
    else if (gpu.targets.compare_ref_capture_pending &&
             EnsureCompareRefTarget(sc_w, sc_h, target_fmt))
    {
        auto& t = gpu.targets;
        if (rgb24 == nullptr)
        {
            PrepareFractionalMotionForPresent(cmd);
        }
        ResolvePresentedMsaaTarget(cmd, PresentFieldMidpoint(gpu), WidePresentActive());
        BlitDisplayToSwapchain(cmd, t.compare_ref_tex.Get(), target_fmt, sc_w, sc_h, rgb24);
        BlitCachedPausedScene(cmd, t.compare_ref_tex.Get(), swapchain, sc_w, sc_h);
        t.compare_ref_capture_pending = false;
    }
    else if (mode == PresentMode::Paused && !gpu.present.debug_show_vram &&
             EnsurePausedSceneTarget(sc_w, sc_h, target_fmt))
    {
        auto& t = gpu.targets;
        if (t.paused_scene_cached_gen != t.paused_scene_gen)
        {
            if (rgb24 == nullptr)
            {
                PrepareFractionalMotionForPresent(cmd);
            }
            ResolvePresentedMsaaTarget(cmd, PresentFieldMidpoint(gpu), WidePresentActive());
            BlitDisplayToSwapchain(cmd, t.paused_scene_tex.Get(), target_fmt, sc_w, sc_h, rgb24);
            t.paused_scene_cached_gen = t.paused_scene_gen;
        }
        BlitCachedPausedScene(cmd, t.paused_scene_tex.Get(), swapchain, sc_w, sc_h);
        BlitCompareRefLeftSlice(cmd, swapchain, sc_w, sc_h);
    }
    else
    {
        if (rgb24 == nullptr)
        {
            PrepareFractionalMotionForPresent(cmd);
        }
        ResolvePresentedMsaaTarget(cmd, PresentFieldMidpoint(gpu), WidePresentActive());
        BlitDisplayToSwapchain(cmd, swapchain, target_fmt, sc_w, sc_h, rgb24);
        BlitCompareRefLeftSlice(cmd, swapchain, sc_w, sc_h);
    }
    SDL_GPUCommandBuffer* overlay_cmd = cmd;
    if (!gpu.res.window_claim && gpu.overlay_hooks != nullptr && gpu.res.cmd == overlay_cmd &&
        gpu.res.device)
    {
        // Offscreen UI texture creation can trigger SDL Vulkan allocator defragmentation on an
        // internal command buffer. Submit pending scene transitions first so newly created/cycled
        // images are no longer UNDEFINED before overlay texture sync runs (device.cpp:925-937).
        auto* next = SDL_AcquireGPUCommandBuffer(gpu.res.device.get());
        if (next == nullptr)
        {
            return;
        }
        SubmitCmd();
        gpu.res.cmd = next;
        overlay_cmd = next;
    }
    RenderSwapchainOverlay(overlay_cmd, swapchain, target_fmt);
}

void PreparePausedTargets(const RasterSettings& applied)
{
    const int prev_ws = GetWidescreenExtraCols();
    const bool prev_wide = static_cast<bool>(ActiveGPU().targets.wide_target);
    ApplyPendingWidescreen();
    if (ActiveGPU().present.display_target_dirty)
    {
        ApplyPendingInternalRes();
    }
    const GPUContext& gpu = ActiveGPU();
    if (gpu.disp_on && !gpu.targets.wide_target && CanUseWideDisplay(gpu))
    {
        (void)EnsureWideTarget();
    }
    const bool replayed = (gpu.textures && gpu.textures->ConsumePausedReplay()) ||
                          CurrentRasterSettings() != applied || gpu.motion_state.replay_dirty;
    if (replayed)
    {
        ReplayRecordedFrames();
    }
    if (replayed || prev_ws != GetWidescreenExtraCols() ||
        prev_wide != static_cast<bool>(ActiveGPU().targets.wide_target))
    {
        InvalidatePausedSceneCache();
    }
}

SDL_GPUTexture* PrepareFrameTargets(bool flush_pending, bool need_rgb24 = true,
                                    PresentMode mode = PresentMode::Running)
{
    if (flush_pending)
    {
        Draw_FlushBuffer();
    }
    const RasterSettings applied = CurrentRasterSettings();
    ApplyPendingInternalRes();
    ApplyPendingDisplaySettings();
    if (ActiveGPU().overlay_hooks != nullptr)
    {
        ActiveGPU().overlay_hooks->OnFrame();
        ApplyPendingInternalRes();
        ApplyPendingDisplaySettings();
    }
    if (mode == PresentMode::Paused)
    {
        PreparePausedTargets(applied);
    }
    return (need_rgb24 && ActiveGPU().disp_on && ActiveGPU().display_rgb24 &&
            !ActiveGPU().present.debug_show_vram)
               ? PrepareRgb24()
               : nullptr;
}

unsigned char* AllocRgb888Region(SDL_GPUTexture* tex, int x, int y, int w, int h,
                                 SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                 HdrSwapchainMode encoding = HdrSwapchainMode::Sdr)
{
    if (!ActiveGPU().res.device || tex == nullptr || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    const auto pixel_format = SDL_GetPixelFormatFromGPUTextureFormat(format);
    const auto stride = static_cast<unsigned>(SDL_BYTESPERPIXEL(pixel_format));
    const auto pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (stride == 0U || pixels > SDL_MAX_UINT32 / stride)
    {
        return nullptr;
    }
    auto out = core::memory::MakeUniqueMalloc<unsigned char>(pixels * kRgb24BytesPerPixel);
    std::vector<std::uint8_t> rgba(pixels * stride);
    if (!out || !DownloadTextureRegion(tex, x, y, w, h, rgba.data(), stride))
    {
        return nullptr;
    }
    // Composite captures already contain display RGB. Swapchain captures can carry scRGB or PQ.
    SDL_Colorspace space = SDL_COLORSPACE_SRGB;
    SDL_PropertiesID props = 0U;
    if (encoding != HdrSwapchainMode::Sdr)
    {
        const bool pq = encoding == HdrSwapchainMode::Hdr10Pq;
        space = pq ? SDL_COLORSPACE_HDR10 : SDL_COLORSPACE_SRGB_LINEAR;
        const float paper = ClampHdrPaperWhiteNits(ActiveGPU().present.hdr.paper_white_nits);
        props = SDL_CreateProperties();
        SDL_SetFloatProperty(props, SDL_PROP_SURFACE_SDR_WHITE_POINT_FLOAT,
                             pq ? paper : paper / kScRgbRefNits);
    }
    const bool ok = SDL_ConvertPixelsAndColorspace(
        w, h, pixel_format, space, props, rgba.data(), w * static_cast<int>(stride),
        SDL_PIXELFORMAT_RGB24, SDL_COLORSPACE_SRGB, 0U, out.get(), w * kRgb24BytesPerPixel);
    if (props != 0U)
    {
        SDL_DestroyProperties(props);
    }
    return ok ? out.release() : nullptr;
}

SDL_GPUTexture* EnsureCompositeTexture(unsigned w, unsigned h, SDL_GPUTextureFormat format)
{
    if (!ActiveGPU().res.device || w == 0U || h == 0U || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGPU().targets.composite_tex && ActiveGPU().targets.composite_tex_w == w &&
        ActiveGPU().targets.composite_tex_h == h &&
        ActiveGPU().targets.composite_tex_format == format)
    {
        return ActiveGPU().targets.composite_tex.Get();
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    ActiveGPU().targets.composite_tex.Reset(
        dev,
        CreateFrameTexture2D(dev, w, h, format, SDL_GPU_SAMPLECOUNT_1,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER));
    ActiveGPU().targets.composite_tex_w = ActiveGPU().targets.composite_tex ? w : 0U;
    ActiveGPU().targets.composite_tex_h = ActiveGPU().targets.composite_tex ? h : 0U;
    ActiveGPU().targets.composite_tex_format =
        ActiveGPU().targets.composite_tex ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGPU().targets.composite_tex.Get();
}

void UpdateFlashDamping()
{
    const std::uint64_t freq = std::max<std::uint64_t>(1ULL, SDL_GetPerformanceFrequency());
    const auto now_ns = static_cast<std::uint64_t>(
        (static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(freq)) * 1.0e9);
    ActiveGPU().present.StepFlashGovernor(now_ns);
}

bool HasVisibleSwapchain() noexcept
{
    if (!ActiveGPU().res.window_claim || ActiveGPU().res.window == nullptr ||
        !platform::IsHostWindowVisible())
    {
        return false;
    }
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(ActiveGPU().res.window);
    return (wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
}

void PresentToVisibleSwapchain(FrameCommands cmd, SDL_GPUTexture* rgb24, PresentMode mode)
{
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0;
    Uint32 sc_h = 0;
    const bool use_driver_vsync = ActiveGPU().present.use_driver_vsync;
    const std::uint64_t acquire_start = SDL_GetPerformanceCounter();
    const bool acquired =
        use_driver_vsync
            ? SDL_WaitAndAcquireGPUSwapchainTexture(cmd, ActiveGPU().res.window, &swapchain, &sc_w,
                                                    &sc_h)
            : SDL_AcquireGPUSwapchainTexture(cmd, ActiveGPU().res.window, &swapchain, &sc_w, &sc_h);
    ActiveGPU().present.acquire_wait_ticks = SDL_GetPerformanceCounter() - acquire_start;
    if (!acquired)
    {
        if (!ActiveGPU().res.swapchain_acquire_warned)
        {
            ActiveGPU().res.swapchain_acquire_warned = true;
            core::Log::Warn("psyz", "{} failed: {}",
                            use_driver_vsync ? "SDL_WaitAndAcquireGPUSwapchainTexture"
                                             : "SDL_AcquireGPUSwapchainTexture",
                            SDL_GetError());
        }
        return;
    }
    ActiveGPU().res.swapchain_acquire_warned = false;
    if (swapchain != nullptr && sc_w > 0U && sc_h > 0U)
    {
        SyncLiveWidescreenForSwapchain(static_cast<int>(sc_w), static_cast<int>(sc_h));
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGPU().res.device.get(), ActiveGPU().res.window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            PresentToSwapchain(cmd, swapchain, sc_fmt, sc_w, sc_h, rgb24, mode);
        }
    }
}

}

static void PresentFrame(bool flush_pending, PresentMode mode)
{
    ActiveGPU().present.acquire_wait_ticks = 0;
    ActiveGPU().present.stats.using_driver_vsync = false;
    if (!ActiveGPU().res.device && !InitPlatform())
    {
        return;
    }
    if (platform::IsHostInBackground())
    {
        ActiveGPU().present.finish_time = SDL_GetPerformanceCounter();
        return;
    }
    ConsumePendingSurfaceResume();
    // Some offscreen drivers can expose a nominal headless swapchain.
    // Honour the requested drawable and never wait for its synthetic VSync.
    const bool offscreen = ActiveGPU().present.continuous_offscreen;
    const bool visible = !offscreen && HasVisibleSwapchain();
    SDL_GPUTexture* rgb24 = PrepareFrameTargets(flush_pending, visible || offscreen, mode);
    ActiveGPU().present.stats.using_driver_vsync = visible && ActiveGPU().present.use_driver_vsync;
    if (ActiveGPU().present.frame_batches > 0U || ActiveGPU().present.frame_triangles > 0U ||
        ActiveGPU().present.frame_flash_peak > 0.0F || ActiveGPU().present.flash_damp_alpha > 0.0F)
    {
        ++ActiveGPU().targets.scene_content_gen;
    }
    if (visible)
    {
        const auto cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        PresentToVisibleSwapchain(cmd, rgb24, mode);
    }
    else if (offscreen)
    {
        // Match the visible SDR pass chain without a swapchain, per-frame
        // readback or a CPU wait. SubmitFrame bounds the GPU queue.
        const auto w = static_cast<Uint32>(ActiveGPU().present.win_w);
        const auto h = static_cast<Uint32>(ActiveGPU().present.win_h);
        constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        auto* target = EnsureCompositeTexture(w, h, kFormat);
        const auto cmd = AcquireCmd();
        if (target && cmd)
        {
            PresentToSwapchain(cmd, target, kFormat, w, h, rgb24, mode);
        }
    }
    UpdateFlashDamping();
    if (ActiveGPU().present.frame_batches > 0U || ActiveGPU().present.frame_triangles > 0U)
    {
        ActiveGPU().present.last_batches = ActiveGPU().present.frame_batches;
        ActiveGPU().present.last_triangles = ActiveGPU().present.frame_triangles;
        ActiveGPU().present.last_hazard_flushes = ActiveGPU().present.frame_hazard_flushes;
    }
    ActiveGPU().present.frame_batches = 0;
    ActiveGPU().present.frame_triangles = 0;
    ActiveGPU().present.frame_hazard_flushes = 0;
    ActiveGPU().present.finish_time = SDL_GetPerformanceCounter();
    if (ActiveGPU().res.cmd != nullptr)
    {
        SubmitFrame();
    }
    if (mode == PresentMode::Running)
    {
        // Change the game render extent only after the previous frame has been submitted.
        ApplyPendingWidescreen();
    }
}

}

namespace
{
constexpr Uint64 kPausedFallbackNs = 16666667ULL;
}

using namespace platform::gfx::detail;

static void PresentWithTiming(bool flush_pending, PresentMode mode)
{
    CORE_ZONE_SCOPED_N("GPU::PresentDisplay");
    if (ConsumeHostTimingReset(TimingResetConsumer::GPU))
    {
        ActiveGPU().present.last_frame_time = SDL_GetPerformanceCounter();
        ActiveGPU().present.finish_time = ActiveGPU().present.last_frame_time;
        if (ActiveGPU().res.IsReady())
        {
            ConfigureVSync(ActiveGPU().present.target_fps);
        }
    }
    const std::uint64_t draw_start = SDL_GetPerformanceCounter();
    PresentFrame(flush_pending, mode);
    if (ActiveGPU().present.perf_freq == 0)
    {
        return;
    }
    const std::uint64_t end = SDL_GetPerformanceCounter();
    const auto to_us = [](std::uint64_t a, std::uint64_t b)
    {
        return static_cast<double>(b - a) * kMicrosPerSecond /
               static_cast<double>(ActiveGPU().present.perf_freq);
    };
    ActiveGPU().present.stats.last_frame_time_us = to_us(ActiveGPU().present.last_frame_time, end);
    // finish_time stays stale when PresentFrame bails early; count that frame as zero.
    const std::uint64_t finish = std::max(draw_start, ActiveGPU().present.finish_time);
    const std::uint64_t draw_ticks = finish - draw_start;
    ActiveGPU().present.stats.last_draw_time_us =
        to_us(0U, draw_ticks - std::min(draw_ticks, ActiveGPU().present.acquire_wait_ticks));
    ActiveGPU().present.stats.target_frame_time_us = ActiveGPU().present.target_frame_us;
    ++ActiveGPU().present.stats.total_frames;
    ActiveGPU().present.last_frame_time = end;
}

void PresentDisplay(bool flush_pending)
{
    PresentWithTiming(flush_pending, PresentMode::Running);
}

void PresentPausedFrame()
{
    const Uint64 frame_start_ns = SDL_GetTicksNS();
    const bool software = SoftwareRendering();
    if (software)
    {
        HostVideo().Present(false);
    }
    else
    {
        PresentWithTiming(false, PresentMode::Paused);
    }
    if (software ? !platform::IsHostWindowVisible() : !HasVisibleSwapchain())
    {
        constexpr int kMinimizedPausedWaitMs = 50;
        SDL_WaitEventTimeout(nullptr, kMinimizedPausedWaitMs);
        return;
    }
    if (software || !ActiveGPU().present.use_driver_vsync)
    {
        const double hz = DisplayRefreshHz();
        const Uint64 budget_ns =
            hz > 0.0
                ? static_cast<Uint64>(std::llround(static_cast<double>(SDL_NS_PER_SECOND) / hz))
                : kPausedFallbackNs;
        const Uint64 elapsed_ns = SDL_GetTicksNS() - frame_start_ns;
        if (elapsed_ns < budget_ns)
        {
            SDL_DelayNS(budget_ns - elapsed_ns);
        }
    }
}

bool ResolveCompositeTargetParams(int& cap_w, int& cap_h, SDL_GPUTextureFormat& fmt)
{
    cap_w = ActiveGPU().present.win_w;
    cap_h = ActiveGPU().present.win_h;
    if (ActiveGPU().res.window != nullptr)
    {
        int px_w = 0;
        int px_h = 0;
        SDL_GetWindowSizeInPixels(ActiveGPU().res.window, &px_w, &px_h);
        if (px_w > 0 && px_h > 0)
        {
            cap_w = px_w;
            cap_h = px_h;
        }
    }
    if (cap_w <= 0 || cap_h <= 0)
    {
        return false;
    }
    fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (ActiveGPU().res.window_claim && ActiveGPU().res.window != nullptr)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGPU().res.device.get(), ActiveGPU().res.window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            fmt = sc_fmt;
        }
    }
    return true;
}

PresentLayout ComputePresentLayout(AspectMode mode, int win_w, int win_h, PresentRect full_src,
                                   int disp_w, int disp_h, float display_aspect) noexcept
{
    if (win_w <= 0 || win_h <= 0)
    {
        return {full_src, {0, 0, 0, 0}};
    }
    if (mode == AspectMode::Stretch)
    {
        return {full_src, {0, 0, win_w, win_h}};
    }
    if (mode == AspectMode::Integer)
    {
        return {full_src, platform::gfx::detail::IntegerRectInWindow(win_w, win_h, disp_w, disp_h,
                                                                     display_aspect)};
    }
    if (mode == AspectMode::ZoomFill)
    {
        return platform::gfx::detail::ZoomFillLayout(win_w, win_h, full_src, display_aspect);
    }
    return {full_src, platform::gfx::detail::FitRectToWindow(display_aspect, win_w, win_h)};
}

PresentRect MapSafeAreaToDrawable(PresentRect safe, int window_w, int window_h, int drawable_w,
                                  int drawable_h) noexcept
{
    const PresentRect full{0, 0, std::max(0, drawable_w), std::max(0, drawable_h)};
    if (window_w <= 0 || window_h <= 0 || drawable_w <= 0 || drawable_h <= 0 || safe.w <= 0 ||
        safe.h <= 0)
    {
        return full;
    }
    const auto scale_edge = [](std::int64_t pos, int window, int drawable, bool round_up)
    {
        const std::int64_t clamped = std::clamp<std::int64_t>(pos, 0, window);
        const std::int64_t numerator = clamped * drawable;
        return static_cast<int>((numerator + (round_up ? window - 1 : 0)) / window);
    };
    const std::int64_t safe_right = static_cast<std::int64_t>(safe.x) + safe.w;
    const std::int64_t safe_bottom = static_cast<std::int64_t>(safe.y) + safe.h;
    const int left = scale_edge(safe.x, window_w, drawable_w, true);
    const int top = scale_edge(safe.y, window_h, drawable_h, true);
    const int right = scale_edge(safe_right, window_w, drawable_w, false);
    const int bottom = scale_edge(safe_bottom, window_h, drawable_h, false);
    if (right <= left || bottom <= top)
    {
        return full;
    }
    return {left, top, right - left, bottom - top};
}

float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept
{
    const float active_h = is_pal ? kPalActiveHorizRange : kNtscActiveHorizRange;
    const float active_v = is_pal ? kPalVisibleLines : kNtscVisibleLines;
    const float h = disp_horiz > 0 ? static_cast<float>(disp_horiz) : kBaseHorizRange;
    const float v = disp_v_lines > 0 ? static_cast<float>(disp_v_lines) : active_v;
    return kAspectFourThirds * (h / active_h) * (active_v / v);
}

unsigned char* AllocVRAMDump(int& width, int& height)
{
    Draw_FlushBuffer();
    width = kVRAMWidth;
    height = kVRAMHeight;
    return AllocRgb888Region(ActiveGPU().targets.vram_1x.Get(), 0, 0, kVRAMWidth, kVRAMHeight);
}

unsigned char* AllocCapturedFrame(int& width, int& height)
{
    Draw_FlushBuffer();
    if (const auto cmd = AcquireCmd())
    {
        if (!ActiveGPU().display_rgb24)
        {
            PrepareFractionalMotionForPresent(cmd);
        }
        ResolveAllActiveMsaaTargets(cmd);
    }
    if (ActiveGPU().display_rgb24)
    {
        auto& gpu = ActiveGPU();
        if (gpu.movie.source && PrepareRgb24() != nullptr && gpu.movie.last_tick)
        {
            width = static_cast<int>(gpu.targets.rgb24_tex_w);
            height = static_cast<int>(gpu.targets.rgb24_tex_h);
            return AllocRgb888Region(gpu.targets.rgb24_tex.Get(), 0, 0, width, height);
        }
        width = ActiveGPU().disp_w;
        height = ActiveGPU().disp_h;
        return AllocRgb24Region(ActiveGPU().disp_x, ActiveGPU().disp_y, width, height);
    }
    if (PresentFieldMidpoint(ActiveGPU()) || WidePresentActive())
    {
        const auto src = ResolvePresentSource(nullptr);
        width = src.full_src.w;
        height = src.full_src.h;
        return AllocRgb888Region(src.tex, src.full_src.x, src.full_src.y, width, height);
    }
    const unsigned n = ActiveRenderScale();
    width = ActiveGPU().disp_w * static_cast<int>(n);
    height = ActiveGPU().disp_h * static_cast<int>(n);
    SDL_GPUTexture* src = HasDisplayTarget() ? ActiveGPU().targets.display_nx.Get()
                                             : ActiveGPU().targets.vram_1x.Get();
    return AllocRgb888Region(src, ActiveGPU().disp_x * static_cast<int>(n),
                             ActiveGPU().disp_y * static_cast<int>(n), width, height);
}

void SetHeadlessPresentationSize(int width, int height)
{
    auto& p = ActiveGPU().present;
    p.headless_drawable = width > 0 && height > 0;
    p.continuous_offscreen = false;
    GPUNotifyWindowResized(p.headless_drawable ? width : kDefaultWindowWidth,
                           p.headless_drawable ? height : kDefaultWindowHeight);
}

bool StartOffscreenPresentation(int width, int height)
{
    if (width <= 0 || height <= 0 ||
        !EnsureCompositeTexture(static_cast<unsigned>(width), static_cast<unsigned>(height),
                                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM))
    {
        detail::SetHostInitError("Offscreen presentation needs a GPU render target. Use the Vulkan "
                                 "renderer or omit --shot-present.");
        return false;
    }
    SetHeadlessPresentationSize(width, height);
    ActiveGPU().present.continuous_offscreen = true;
    return true;
}

namespace
{
unsigned char* CapturePresentedTarget(int width, int height, SDL_GPUTextureFormat fmt,
                                      HdrSwapchainMode encoding)
{
    Draw_FlushBuffer();
    SDL_GPUTexture* target =
        EnsureCompositeTexture(static_cast<unsigned>(width), static_cast<unsigned>(height), fmt);
    if (target == nullptr)
    {
        return nullptr;
    }
    SDL_GPUTexture* rgb24 = PrepareFrameTargets(false);
    const auto cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return nullptr;
    }
    PresentToSwapchain(cmd, target, fmt, static_cast<Uint32>(width), static_cast<Uint32>(height),
                       rgb24);
    SubmitCmdAndWait();
    return AllocRgb888Region(target, 0, 0, width, height, fmt, encoding);
}

bool NeedsHeadlessComposite(const GPUContext& gpu) noexcept
{
    if (!gpu.res.device || !gpu.res.headless_mode || !gpu.scene_filter_fn || gpu.display_rgb24 ||
        gpu.present.debug_show_vram || gpu.overlay_hooks != nullptr)
    {
        return false;
    }
    float motion_alpha = 0.0F;
    const int active_page_y = gfx::detail::CanPresentFieldMotion(gpu, motion_alpha)
                                  ? gpu.motion_state.motion.page
                                  : gpu.disp_y;
    const auto page_idx = DisplayPageIndex(active_page_y);
    const bool battle_reveal =
        gpu.present.BattleRevealActiveFor(gpu.present.pages[page_idx].environment.region);
    const bool layer_or_weather =
        HasActiveWeatherParticles() || gpu.present.pages[page_idx].HasOverlayLayers() ||
        gpu.present.layer_isolation_debug != LayerIsolationDebugMode::Composite;
    return gpu.LightingEnabled() || battle_reveal || layer_or_weather;
}

unsigned char* CaptureHeadlessComposite(const GPUContext& gpu, int& width, int& height)
{
    Draw_FlushBuffer();
    if (UseFlattenedGuestFrame(gpu))
    {
        return nullptr;
    }
    const auto cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return nullptr;
    }
    PrepareFractionalMotionForPresent(cmd);
    ResolveAllActiveMsaaTargets(cmd);
    const auto view = ResolvePresentSource(nullptr);
    const auto& rect = view.full_src;
    const SDL_Rect orig_src{rect.x, rect.y, rect.w, rect.h};
    PassSource src{view.tex, orig_src, view.tex_w, view.tex_h};
    const bool midpoint = view.tex == gpu.motion_state.motion.target.Get();
    const int page_y = midpoint ? gpu.motion_state.motion.page : gpu.disp_y;
    gpu.scene_filter_fn(cmd, src);
    if (gpu.post_filter_fn != nullptr)
    {
        // Always route headless composite capture through the exact same pre-scale, silhouette,
        // world-stylistic, Post-AA, and layer-composite order as live presentation.
        if (SDL_GPUTexture* comp_tex = EnsureCompositeTexture(static_cast<unsigned>(orig_src.w),
                                                              static_cast<unsigned>(orig_src.h),
                                                              SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM))
        {
            const SDL_Rect dst{0, 0, orig_src.w, orig_src.h};
            int nearest_filter = static_cast<int>(OutputFilter::Nearest);
            const DisplayEffect headless_effect =
                IsWorldStylisticDisplayEffect(gpu.present.display_effect)
                    ? gpu.present.display_effect
                    : DisplayEffect::None;
            (void)gpu.post_filter_fn(cmd, src, comp_tex, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, dst,
                                     gpu.present.post_aa_mode, headless_effect, nearest_filter,
                                     orig_src, page_y, midpoint);
            // Without isolated overlays a linear scene reaches the output shader directly.
            if (src.Linear() || src.facet_alpha != FacetAlpha::None)
            {
                DrawDisplayOutput(cmd, comp_tex, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, src, dst,
                                  nearest_filter, HdrSwapchainMode::Sdr);
                src = {comp_tex, dst, static_cast<unsigned>(dst.w), static_cast<unsigned>(dst.h),
                       SceneColor::DisplayRgb};
            }
        }
    }
    else if (gpu.layer_composite_fn != nullptr)
    {
        gpu.layer_composite_fn(cmd, src, orig_src, orig_src, page_y, midpoint);
    }
    width = src.rect.w;
    height = src.rect.h;
    const auto it = std::ranges::find_if(gpu.res.post_passes, [tex = src.tex](const auto& slot)
                                         { return slot.target.Get() == tex; });
    const auto format =
        it == gpu.res.post_passes.end() ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : it->target_format;
    return AllocRgb888Region(src.tex, src.rect.x, src.rect.y, width, height, format);
}
} // namespace

unsigned char* AllocCapturedCompositeFrame(int& width, int& height)
{
    const auto& gpu = ActiveGPU();
    if (NeedsHeadlessComposite(gpu))
    {
        if (unsigned char* out = CaptureHeadlessComposite(gpu, width, height))
        {
            return out;
        }
    }
    int cap_w = 0;
    int cap_h = 0;
    SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    if (!gpu.res.device || gpu.overlay_hooks == nullptr ||
        !ResolveCompositeTargetParams(cap_w, cap_h, fmt))
    {
        return AllocCapturedFrame(width, height);
    }
    if (unsigned char* out = CapturePresentedTarget(cap_w, cap_h, fmt, gpu.present.active_hdr_mode))
    {
        width = cap_w;
        height = cap_h;
        return out;
    }
    return AllocCapturedFrame(width, height);
}

unsigned char* AllocCapturedPresentFrame(int width, int height)
{
    if (!ActiveGPU().res.device || width <= 0 || height <= 0)
    {
        return nullptr;
    }
    return CapturePresentedTarget(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  HdrSwapchainMode::Sdr);
}

} // namespace platform::gfx
