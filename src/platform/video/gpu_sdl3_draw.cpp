#include "console/gpu/precision.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/bits.h"
#include "base/fs.h"
#include "base/math.h"
#include "base/os.h"
#include "base/profile.h"
#include "gpu_sdl3_internal.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace frontend::gpu_detail
{
namespace
{
struct BatchTargetSpec
{
    SDL_GPUTexture* target = nullptr;
    SDL_GPUTexture* dst_tex = nullptr;
    SDL_GPUTexture* msaa_target = nullptr;
    SDL_GPUTexture* msaa_dst_tex = nullptr;
    SDL_Rect* msaa_dirty_rect = nullptr;
    bool* msaa_needs_resolve = nullptr;
    Uint32 vbuf_offset = 0U;
    Uint32 ibuf_offset = 0U;
    unsigned scale = 1U;
    int offset_x_extra = 0;
    int target_w = kVramWidth;
    int target_h = kVramHeight;
    SDL_Rect scissor_1x{0, 0, 0, 0};
    bool use_upscaled = false;
    bool canonical = false;
    bool needs_dst = false;
    SDL_GPUGraphicsPipeline* light_mask = nullptr;
    float units_per_pixel = 1.0F;
};

std::uint32_t DitherOverrideBits() noexcept
{
    const int mode = ActiveGpu().dither_setting;
    if (mode == static_cast<int>(DitherMode::Off))
    {
        return 1U;
    }
    if (mode == static_cast<int>(DitherMode::On))
    {
        return 2U;
    }
    return 0U;
}

GlowColors BrightmapKeys(unsigned render_scale, int texture_scale, bool canonical) noexcept
{
    const auto& gpu = ActiveGpu();
    GlowColors keys{-1, -1, -1, -1};
    if (canonical || render_scale <= 1U || texture_scale <= 1 ||
        gpu.display_effect != DisplayEffect::SelectiveGlow || gpu.glow_colors.front() < 0)
    {
        return keys;
    }
    const auto to_five_bits = [](unsigned channel)
    {
        constexpr unsigned kChannelMax = 31U;
        return (((channel & kByteMask) * kChannelMax) + (kByteMask / 2U)) / kByteMask;
    };
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    for (std::size_t i = 0; i < keys.size() && gpu.glow_colors[i] >= 0; ++i)
    {
        const auto key = static_cast<unsigned>(gpu.glow_colors[i]);
        keys[i] = static_cast<int>(to_five_bits(key >> kHalfWordShift) |
                                   (to_five_bits(key >> kByteShift) << kGreenShift) |
                                   (to_five_bits(key) << kBlueShift));
    }
    return keys;
}

bool IsHwBlendMode(PsxBlendMode mode) noexcept
{
    return mode == PsxBlendMode::HwAdd || mode == PsxBlendMode::HwAddTex ||
           mode == PsxBlendMode::HwSub;
}

void PushFragUniforms(SDL_GPUCommandBuffer* cmd, unsigned dither_scale, int tex_scale,
                      const SDL_Rect& texel_rect, bool canonical, bool use_msaa, int offset_x_extra,
                      bool hw_blend)
{
    constexpr std::uint32_t kTex3dFilterMask = 3U;
    constexpr std::uint32_t kTexScaleMask = 7U;
    constexpr unsigned kTexScaleShift = 3U;
    constexpr unsigned kDitherShift = 6U;
    constexpr std::uint32_t kMsaaFlagBit = 1U << 8U;
    constexpr unsigned kDitherOffShift = 9U;
    constexpr unsigned kTexPolicyShift = 11U;
    constexpr std::uint32_t kHwBlendFlagBit = 1U << 13U;
    const std::uint32_t dither_off_x = static_cast<std::uint32_t>(offset_x_extra) & kTwoBitMask;
    const std::uint32_t tex_policy =
        static_cast<std::uint32_t>(ActiveGpu().texture_policy) & kTwoBitMask;
    std::uint32_t tex_scale_shift = 0U;
    for (int s = tex_scale; s > 1; s >>= 1)
    {
        ++tex_scale_shift;
    }
    const std::uint32_t base_flags =
        canonical
            ? 0U
            : ((ActiveGpu().color_24bit ? 1U : 0U) |
               ((static_cast<std::uint32_t>(ActiveGpu().tex_3d_filter) & kTex3dFilterMask) << 1U) |
               ((tex_scale_shift & kTexScaleMask) << kTexScaleShift) |
               (DitherOverrideBits() << kDitherShift) | (use_msaa ? kMsaaFlagBit : 0U) |
               (dither_off_x << kDitherOffShift) | (tex_policy << kTexPolicyShift));
    const std::uint32_t shader_flags = base_flags | (hw_blend ? kHwBlendFlagBit : 0U);
    const FragUbo fubo{
        .set_mask = ActiveGpu().set_mask ? 1U : 0U,
        .check_mask = ActiveGpu().check_mask ? 1U : 0U,
        .flags = shader_flags,
        .dither_scale = dither_scale,
        .tex_origin_u = texel_rect.x,
        .tex_origin_v = texel_rect.y,
        .tex_width = texel_rect.w,
        .tex_height = texel_rect.h,
        .brightmap_keys = BrightmapKeys(dither_scale, tex_scale, canonical),
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
}

void PushVertexUniforms(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec, bool use_msaa)
{
    constexpr float kHalfPixel = 0.5F;
    const float grid_x =
        static_cast<float>(ActiveGpu().grid_dst_w) / static_cast<float>(ActiveGpu().grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    const float half_x = kHalfPixel / (rscale * grid_x);
    const float half_y = kHalfPixel / rscale;
    const float units = spec.units_per_pixel;
    const VertexUbo vubo{
        .draw_offset_x =
            static_cast<float>(ActiveGpu().draw_offset_x + spec.offset_x_extra) * units,
        .draw_offset_y = static_cast<float>(ActiveGpu().draw_offset_y) * units,
        .half_pixel_x = half_x,
        .half_pixel_y = half_y,
        .target_width = static_cast<float>(spec.target_w) * units,
        .target_height = static_cast<float>(spec.target_h) * units,
        .poly_shift_x = use_msaa ? 0.0F : half_x * units,
        .poly_shift_y = use_msaa ? 0.0F : half_y * units,
    };
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));
}

void BindFragmentTextures(SDL_GPURenderPass* pass, SDL_GPUTexture* dst_tex,
                          SDL_GPUTexture* upscaled_tex)
{
    SDL_GPUTexture* slot2 = upscaled_tex != nullptr ? upscaled_tex : ActiveGpu().vram_sample.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 3> samplers = {{
        {ActiveGpu().vram_sample.Get(), ActiveGpu().sampler.Get()},
        {dst_tex, ActiveGpu().sampler.Get()},
        {slot2, ActiveGpu().sampler.Get()},
    }};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));
}

SDL_GPUGraphicsPipeline* PipelineForRun(PsxBlendMode blend, bool use_msaa,
                                        bool use_msaa_blend) noexcept
{
    if (blend == PsxBlendMode::Software)
    {
        if (use_msaa_blend)
        {
            return ActiveGpu().psx_msaa_blend_pipe.Get();
        }
        return use_msaa ? ActiveGpu().psx_msaa_pipes[0].Get() : ActiveGpu().psx_pipes[0].Get();
    }
    const auto idx = static_cast<std::size_t>(blend);
    return use_msaa ? ActiveGpu().psx_msaa_pipes[idx].Get() : ActiveGpu().psx_pipes[idx].Get();
}

SDL_GPUTexture* DstTextureForRun(const BatchTargetSpec& spec, PsxBlendMode blend,
                                 bool use_msaa_blend) noexcept
{
    if (blend == PsxBlendMode::Software && use_msaa_blend)
    {
        return spec.msaa_dst_tex;
    }
    return spec.dst_tex;
}

void EmitUpscaledBatchRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                           const BatchTargetSpec& spec, bool use_msaa, bool use_msaa_blend)
{
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    SDL_GPUTexture* bound_dst = nullptr;
    SDL_GPUTexture* bound_tex = nullptr;
    bool bound_any = false;
    for (const BatchTexRun& run : ActiveGpu().batch_tex_runs)
    {
        SDL_GPUGraphicsPipeline* pipe = PipelineForRun(run.blend, use_msaa, use_msaa_blend);
        if (pipe != bound_pipe)
        {
            SDL_BindGPUGraphicsPipeline(pass, pipe);
            bound_pipe = pipe;
        }
        SDL_GPUTexture* dst = DstTextureForRun(spec, run.blend, use_msaa_blend);
        if (!bound_any || run.tex != bound_tex || dst != bound_dst)
        {
            BindFragmentTextures(pass, dst, run.tex);
            bound_dst = dst;
            bound_tex = run.tex;
            bound_any = true;
        }
        PushFragUniforms(cmd, spec.scale, run.scale, run.texel_rect, spec.canonical, use_msaa,
                         spec.offset_x_extra, IsHwBlendMode(run.blend));
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void EmitDrawRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec,
                  bool use_msaa, bool use_msaa_blend)
{
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    SDL_GPUTexture* bound_dst = nullptr;
    bool pushed_hw = false;
    bool has_pushed = false;
    for (const BatchDrawRun& run : ActiveGpu().batch_runs)
    {
        SDL_GPUGraphicsPipeline* pipe = PipelineForRun(run.blend, use_msaa, use_msaa_blend);
        if (pipe != bound_pipe)
        {
            SDL_BindGPUGraphicsPipeline(pass, pipe);
            bound_pipe = pipe;
        }
        SDL_GPUTexture* dst = DstTextureForRun(spec, run.blend, use_msaa_blend);
        if (dst != bound_dst)
        {
            BindFragmentTextures(pass, dst, nullptr);
            bound_dst = dst;
        }
        const bool hw = IsHwBlendMode(run.blend);
        if (!has_pushed || hw != pushed_hw)
        {
            PushFragUniforms(cmd, spec.scale, 0, {0, 0, 0, 0}, spec.canonical, use_msaa,
                             spec.offset_x_extra, hw);
            pushed_hw = hw;
            has_pushed = true;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

SDL_GPUViewport MakeBatchViewport(const BatchTargetSpec& spec) noexcept
{
    const float grid_x =
        static_cast<float>(ActiveGpu().grid_dst_w) / static_cast<float>(ActiveGpu().grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    return {
        .x = static_cast<float>(ActiveGpu().draw_offset_x + spec.offset_x_extra) * rscale *
             (1.0F - grid_x),
        .y = 0.0F,
        .w = static_cast<float>(spec.target_w) * rscale * grid_x,
        .h = static_cast<float>(spec.target_h) * rscale,
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
}

void EmitLightMask(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                   SDL_GPUGraphicsPipeline* pipe)
{
    const auto& gpu = ActiveGpu();
    const SDL_GPUTextureSamplerBinding binding{gpu.vram_sample.Get(), gpu.sampler.Get()};
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    const auto page = static_cast<std::size_t>(gpu.scissor.y / (kWideBaseHeight / 2));
    const auto& field = gpu.environment[page];
    const FragUbo ubo{.flags = gpu.scene_layer == psx::SceneLayer::World ? 1U : 0U,
                      .dither_scale = field.frame,
                      .tex_origin_u = field.region == SceneCamp ? 1 : 0,
                      .tex_origin_v =
                          field.region == SceneBattle || field.region == SceneOutdoorBattle ? 1 : 0,
                      .tex_width = field.region == SceneMap ? 1 : 0};
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(gpu.index_count), 1, 0, 0, 0);
}

void DrawBatchToTarget(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec)
{
    const bool use_msaa = spec.msaa_target != nullptr && ActiveGpu().psx_msaa_pipes[0];
    const bool use_msaa_blend = use_msaa && spec.needs_dst && spec.msaa_dst_tex != nullptr &&
                                static_cast<bool>(ActiveGpu().psx_msaa_blend_pipe);
    const SDL_Rect scissor = ScaleRect(spec.scissor_1x, spec.scale);
    if (use_msaa && spec.msaa_dirty_rect != nullptr &&
        RectsIntersect(*spec.msaa_dirty_rect, scissor))
    {
        SeedMsaaTargetRect(
            cmd, spec.target, spec.msaa_target, static_cast<unsigned>(spec.target_w) * spec.scale,
            static_cast<unsigned>(spec.target_h) * spec.scale, *spec.msaa_dirty_rect);
    }
    const SDL_GPUViewport viewport = MakeBatchViewport(spec);
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = use_msaa ? spec.msaa_target : spec.target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &scissor);
    const SDL_GPUBufferBinding vb{ActiveGpu().vbuf.Get(), spec.vbuf_offset};
    const SDL_GPUBufferBinding ib{ActiveGpu().ibuf.Get(), spec.ibuf_offset};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    PushVertexUniforms(cmd, spec, use_msaa);
    if (spec.light_mask)
    {
        EmitLightMask(pass, cmd, spec.light_mask);
    }
    else if (spec.use_upscaled && !ActiveGpu().batch_tex_runs.empty())
    {
        EmitUpscaledBatchRuns(pass, cmd, spec, use_msaa, use_msaa_blend);
    }
    else
    {
        EmitDrawRuns(pass, cmd, spec, use_msaa, use_msaa_blend);
    }
    SDL_EndGPURenderPass(pass);
    if (use_msaa && spec.msaa_needs_resolve != nullptr)
    {
        *spec.msaa_needs_resolve = true;
    }
}

bool RectsIntersectWrappedX(const SDL_Rect& rect, const SDL_Rect& area)
{
    if (RectsIntersect(rect, area))
    {
        return true;
    }
    if (rect.x + rect.w > kVramWidth)
    {
        return RectsIntersect({0, rect.y, rect.x + rect.w - kVramWidth, rect.h}, area);
    }
    return false;
}

bool PrimSamplesRect(std::uint16_t tpage, std::uint16_t clut, const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return false;
    }
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;

    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & 3U), 2);
    const SDL_Rect page{static_cast<int>(tpage & 0xFU) * kPageUnitW,
                        static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                        kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    if (RectsIntersectWrappedX(page, area))
    {
        return true;
    }
    if (bpp < 2)
    {
        const SDL_Rect pal{static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                           static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                           bpp != 0 ? kClut8Colors : kClut4Colors, 1};
        return RectsIntersectWrappedX(pal, area);
    }
    return false;
}

SDL_Rect VerticesBoundsInClip(const GpuVertex* verts, std::size_t count, int offset_x_extra,
                              const SDL_Rect& clip, int units = 1)
{
    int min_x = verts[0].x / units;
    int max_x = min_x;
    int min_y = verts[0].y / units;
    int max_y = min_y;
    const auto include = [&](int x, int y)
    {
        min_x = std::min(min_x, x);
        max_x = std::max(max_x, x);
        min_y = std::min(min_y, y);
        max_y = std::max(max_y, y);
    };
    const float scale = 1.0F / static_cast<float>(units);
    for (const auto& vertex : std::span{verts, count})
    {
        include(vertex.x / units, vertex.y / units);
        const auto& point = vertex.projected;
        if (point.depth > 0)
        {
            include(static_cast<int>(std::floor(point.x * scale)),
                    static_cast<int>(std::floor(point.y * scale)));
        }
    }
    const SDL_Rect raw{min_x + ActiveGpu().draw_offset_x + offset_x_extra,
                       min_y + ActiveGpu().draw_offset_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    if (!SDL_GetRectIntersection(&raw, &clip, &clipped))
    {
        return {0, 0, 0, 0};
    }
    return clipped;
}

SDL_Rect VerticesBounds(const GpuVertex* verts, std::size_t count)
{
    return VerticesBoundsInClip(verts, count, 0, ActiveGpu().scissor);
}

SDL_Rect BatchWideClip(int extra) noexcept
{
    const auto& gpu = ActiveGpu();
    SDL_Rect clip = gpu.scissor;
    if (gpu.clip_to_viewport)
    {
        clip.x += extra;
        return clip;
    }
    return WideScissorRect(clip, extra);
}

SDL_Rect WideVerticesBounds(const GpuVertex* verts, std::size_t count)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || !IsMainDisplayScissor(ActiveGpu().scissor))
    {
        return {0, 0, 0, 0};
    }
    return VerticesBoundsInClip(verts, count, extra, BatchWideClip(extra));
}

SDL_Rect ActiveLineClipRect() noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra > 0 && IsFullWidthMainDisplayScissor(ActiveGpu().scissor))
    {
        return {-extra, ActiveGpu().scissor.y, WideLogicalWidth(), ActiveGpu().scissor.h};
    }
    return ActiveGpu().scissor;
}

std::uint64_t PendingTileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::Clamp(x0 >> kVramTileShift, 0, kVramTileCols - 1);
    const int t1 = core::Clamp((x1 - 1) >> kVramTileShift, t0, kVramTileCols - 1);
    const int count = t1 - t0 + 1;
    if (count >= kVramTileCols)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

void MarkPendingTiles(std::array<std::uint64_t, kShadowTileRows>& tiles,
                      const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = PendingTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVramTileShift;
    const int r1 = (c.y + c.h - 1) >> kVramTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

bool OverlapsPendingTiles(const std::array<std::uint64_t, kShadowTileRows>& tiles,
                          const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = PendingTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVramTileShift;
    const int r1 = (c.y + c.h - 1) >> kVramTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        if ((tiles[static_cast<std::size_t>(row)] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

bool HwBlendDepthAllows(const SDL_Rect& box) noexcept
{
    const SDL_Rect c = ClampToVram(box);
    if (c.w <= 0 || c.h <= 0)
    {
        return true;
    }
    const int tx0 = c.x >> kHwDepthTileShift;
    const int tx1 = (c.x + c.w - 1) >> kHwDepthTileShift;
    const int ty0 = c.y >> kHwDepthTileShift;
    const int ty1 = (c.y + c.h - 1) >> kHwDepthTileShift;
    const auto& depth = ActiveGpu().hw_blend_depth;
    for (int ty = ty0; ty <= ty1; ++ty)
    {
        const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
        for (int tx = tx0; tx <= tx1; ++tx)
        {
            if (depth[row + static_cast<std::size_t>(tx)] >= kMaxHwBlendDepth)
            {
                return false;
            }
        }
    }
    return true;
}

void RecordHwBlendDepth(const SDL_Rect& box, const SDL_Rect& wide_box) noexcept
{
    GpuContext& gpu = ActiveGpu();
    if (wide_box.w > 0 && wide_box.h > 0)
    {
        gpu.wide_hw_blend_dirty_box = UnionRect(gpu.wide_hw_blend_dirty_box, wide_box);
    }
    const SDL_Rect c = ClampToVram(box);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    gpu.hw_blend_dirty_box = UnionRect(gpu.hw_blend_dirty_box, c);
    const int tx0 = c.x >> kHwDepthTileShift;
    const int tx1 = (c.x + c.w - 1) >> kHwDepthTileShift;
    const int ty0 = c.y >> kHwDepthTileShift;
    const int ty1 = (c.y + c.h - 1) >> kHwDepthTileShift;
    auto& depth = gpu.hw_blend_depth;
    for (int ty = ty0; ty <= ty1; ++ty)
    {
        const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
        for (int tx = tx0; tx <= tx1; ++tx)
        {
            auto& cell = depth[row + static_cast<std::size_t>(tx)];
            if (cell < kMaxHwBlendDepth)
            {
                ++cell;
            }
        }
    }
}

struct SnapTargetSpec
{
    SDL_GPUTexture* target = nullptr;
    SDL_GPUTexture* dst_tex = nullptr;
    SDL_GPUTexture* msaa_target = nullptr;
    SDL_GPUTexture* msaa_dst_tex = nullptr;
    SDL_Rect* msaa_dirty_rect = nullptr;
    bool* msaa_needs_resolve = nullptr;
    unsigned scale = 1U;
    int target_w = kVramWidth;
    int target_h = kVramHeight;
    SDL_Rect area_1x{0, 0, 0, 0};
};

void PrepareSnap5Msaa(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec, bool use_msaa_dst,
                      const SDL_Rect& scaled, unsigned tw, unsigned th)
{
    if (spec.msaa_dirty_rect == nullptr)
    {
        return;
    }
    if (use_msaa_dst)
    {
        if (RectsIntersect(*spec.msaa_dirty_rect, scaled))
        {
            SeedMsaaTargetRect(cmd, spec.target, spec.msaa_target, tw, th, *spec.msaa_dirty_rect);
        }
    }
    else if (spec.msaa_needs_resolve != nullptr)
    {
        ResolveMsaaTargetIfNeeded(cmd, spec.msaa_target, spec.target, tw, th, *spec.msaa_dirty_rect,
                                  *spec.msaa_needs_resolve);
    }
}

bool UploadSnap5QuadAndCopyDst(SDL_GPUCommandBuffer* cmd, const SDL_Rect& area_1x,
                               SDL_GPUTexture* src_copy, SDL_GPUTexture* dst_copy,
                               const SDL_Rect& scaled, Uint32& out_vbuf_off, Uint32& out_ibuf_off)
{
    GpuContext& gpu = ActiveGpu();
    const auto x0 = static_cast<std::int16_t>(area_1x.x);
    const auto y0 = static_cast<std::int16_t>(area_1x.y);
    const auto x1 = static_cast<std::int16_t>(area_1x.x + area_1x.w);
    const auto y1 = static_cast<std::int16_t>(area_1x.y + area_1x.h);
    const std::array<GpuVertex, kQuadVertices> q = {
        GpuVertex{.x = x0, .y = y0}, GpuVertex{.x = x1, .y = y0}, GpuVertex{.x = x0, .y = y1},
        GpuVertex{.x = x1, .y = y1}};
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    const auto vtx_bytes = static_cast<Uint32>(sizeof(q));
    const auto idx_bytes = static_cast<Uint32>(sizeof(kIdx));
    const Uint32 vtx_aligned = (vtx_bytes + kGeomAlign - 1U) & ~(kGeomAlign - 1U);
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGpuRingSlot(vtx_aligned + idx_bytes, kVtxTransferRingBytes, gpu.vtx_transfer_used,
                     gpu.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + xfer_off, q.data(), vtx_bytes);
    std::memcpy(mapped + xfer_off + vtx_aligned, kIdx.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get());

    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
    AllocGpuRingSlot(vtx_bytes, kVbufRingBytes, gpu.vbuf_used, gpu.vbuf_cycle, out_vbuf_off,
                     vbuf_cycle);
    AllocGpuRingSlot(idx_bytes, kIbufRingBytes, gpu.ibuf_used, gpu.ibuf_cycle, out_ibuf_off,
                     ibuf_cycle);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion vdst{gpu.vbuf.Get(), out_vbuf_off, vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.vtx_transfer.Get(), xfer_off + vtx_aligned};
    const SDL_GPUBufferRegion idst{gpu.ibuf.Get(), out_ibuf_off, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
    CopyTextureRegion(copy, src_copy, dst_copy, scaled);
    SDL_EndGPUCopyPass(copy);
    return true;
}

void DrawSnap5QuadPass(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec, bool use_msaa,
                       bool use_msaa_dst, SDL_GPUTexture* dst_copy, const SDL_Rect& scaled,
                       unsigned tw, unsigned th, Uint32 vbuf_off, Uint32 ibuf_off)
{
    GpuContext& gpu = ActiveGpu();
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = use_msaa ? spec.msaa_target : spec.target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_GPUGraphicsPipeline* pipe = gpu.psx_pipes[0].Get();
    if (use_msaa_dst)
    {
        pipe = gpu.psx_msaa_blend_pipe.Get();
    }
    else if (use_msaa)
    {
        pipe = gpu.psx_msaa_pipes[0].Get();
    }
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    const SDL_GPUViewport viewport{0.0F, 0.0F, static_cast<float>(tw), static_cast<float>(th),
                                   0.0F, 1.0F};
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &scaled);
    const SDL_GPUBufferBinding vb{gpu.vbuf.Get(), vbuf_off};
    const SDL_GPUBufferBinding ib{gpu.ibuf.Get(), ibuf_off};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    constexpr float kHalfPixel = 0.5F;
    const VertexUbo vubo{0.0F,
                         0.0F,
                         kHalfPixel,
                         kHalfPixel,
                         static_cast<float>(spec.target_w),
                         static_cast<float>(spec.target_h),
                         0.0F,
                         0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));
    BindFragmentTextures(pass, dst_copy, nullptr);
    constexpr std::uint32_t kSnap5FlagBit = 1U << 14U;
    const FragUbo fubo{.flags = kSnap5FlagBit, .dither_scale = spec.scale};
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(kQuadIndices), 1, 0, 0, 0);
    SDL_EndGPURenderPass(pass);
    if (use_msaa && spec.msaa_needs_resolve != nullptr)
    {
        *spec.msaa_needs_resolve = true;
    }
}

void EmitSnap5Pass(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec)
{
    GpuContext& gpu = ActiveGpu();
    const bool use_msaa = spec.msaa_target != nullptr && static_cast<bool>(gpu.psx_msaa_pipes[0]);
    const bool use_msaa_dst =
        use_msaa && spec.msaa_dst_tex != nullptr && static_cast<bool>(gpu.psx_msaa_blend_pipe);
    SDL_GPUTexture* src_copy = use_msaa_dst ? spec.msaa_target : spec.target;
    SDL_GPUTexture* dst_copy = use_msaa_dst ? spec.msaa_dst_tex : spec.dst_tex;
    if (cmd == nullptr || spec.target == nullptr || dst_copy == nullptr || spec.area_1x.w <= 0 ||
        spec.area_1x.h <= 0)
    {
        return;
    }
    const SDL_Rect scaled = ScaleRect(spec.area_1x, spec.scale);
    const unsigned tw = static_cast<unsigned>(spec.target_w) * spec.scale;
    const unsigned th = static_cast<unsigned>(spec.target_h) * spec.scale;
    if (use_msaa)
    {
        PrepareSnap5Msaa(cmd, spec, use_msaa_dst, scaled, tw, th);
    }
    Uint32 vbuf_off = 0U;
    Uint32 ibuf_off = 0U;
    if (!UploadSnap5QuadAndCopyDst(cmd, spec.area_1x, src_copy, dst_copy, scaled, vbuf_off,
                                   ibuf_off))
    {
        return;
    }

    DrawSnap5QuadPass(cmd, spec, use_msaa, use_msaa_dst, dst_copy, scaled, tw, th, vbuf_off,
                      ibuf_off);
}

void SnapWideAndMotionHwTargets(SDL_GPUCommandBuffer* cmd, const SDL_Rect& wide_area)
{
    GpuContext& gpu = ActiveGpu();
    if (gpu.color_24bit || wide_area.w <= 0 || wide_area.h <= 0)
    {
        return;
    }
    if (gpu.wide_target && EnsureWideDst())
    {
        EmitSnap5Pass(cmd, {.target = gpu.wide_target.Get(),
                            .dst_tex = gpu.wide_dst.Get(),
                            .msaa_target = gpu.wide_msaa_target.Get(),
                            .msaa_dst_tex = gpu.wide_msaa_dst.Get(),
                            .msaa_dirty_rect = &gpu.wide_msaa_dirty_rect,
                            .msaa_needs_resolve = &gpu.wide_msaa_needs_resolve,
                            .scale = gpu.wide_target_scale,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .area_1x = wide_area});
    }
    if (gpu.motion.rendering && gpu.motion.target && gpu.motion.dst)
    {
        EmitSnap5Pass(cmd, {.target = gpu.motion.target.Get(),
                            .dst_tex = gpu.motion.dst.Get(),
                            .msaa_target = gpu.motion.msaa_target.Get(),
                            .msaa_dst_tex = gpu.motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &gpu.motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &gpu.motion.msaa_needs_resolve,
                            .scale = gpu.motion.scale,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .area_1x = wide_area});
    }
}

void SnapHwBlendTargets()
{
    GpuContext& gpu = ActiveGpu();
    if (!gpu.device || !gpu.init_ok)
    {
        ClearAllHwBlendDepth();
        return;
    }
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    const SDL_Rect area = ClampToVram(gpu.hw_blend_dirty_box);
    if (area.w > 0 && area.h > 0)
    {
        EmitSnap5Pass(cmd, {.target = gpu.vram_1x.Get(),
                            .dst_tex = gpu.vram_sample.Get(),
                            .scale = 1U,
                            .target_w = kVramWidth,
                            .target_h = kVramHeight,
                            .area_1x = area});
        if (!gpu.color_24bit && HasDisplayTarget() && EnsureDstNx())
        {
            EmitSnap5Pass(cmd, {.target = gpu.display_nx.Get(),
                                .dst_tex = gpu.dst_nx.Get(),
                                .msaa_target = gpu.msaa_target.Get(),
                                .msaa_dst_tex = gpu.msaa_dst.Get(),
                                .msaa_dirty_rect = &gpu.msaa_dirty_rect,
                                .msaa_needs_resolve = &gpu.msaa_needs_resolve,
                                .scale = ActiveRenderScale(),
                                .target_w = kVramWidth,
                                .target_h = kVramHeight,
                                .area_1x = area});
        }
    }
    SnapWideAndMotionHwTargets(cmd, ClampToWide(gpu.wide_hw_blend_dirty_box));
    ClearAllHwBlendDepth();
}

PsxBlendMode ResolveBlendMode(bool is_textured, bool is_semi, std::uint16_t tpage,
                              const SDL_Rect& box)
{
    const GpuContext& gpu = ActiveGpu();
    if (gpu.check_mask)
    {
        return PsxBlendMode::Software;
    }
    if (!is_semi)
    {
        return PsxBlendMode::Opaque;
    }
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrSub = 2U;
    const unsigned abr = (static_cast<unsigned>(tpage) >> kAbrShift) & kTwoBitMask;
    if (abr == 0U)
    {
        return PsxBlendMode::Software;
    }
    PsxBlendMode candidate = PsxBlendMode::Software;
    if (abr == kAbrSub)
    {
        candidate = is_textured ? PsxBlendMode::Software : PsxBlendMode::HwSub;
    }
    else if (!is_textured)
    {
        candidate = PsxBlendMode::HwAdd;
    }
    else
    {
        candidate = gpu.set_mask ? PsxBlendMode::Software : PsxBlendMode::HwAddTex;
    }
    if (IsHwBlendMode(candidate) && !HwBlendDepthAllows(box))
    {
        Draw_FlushBuffer();
        SnapHwBlendTargets();
    }
    return candidate;
}

void RecordSampledBounds(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;

    const auto add_wrapped = [](const SDL_Rect& rect) noexcept
    {
        ActiveGpu().batch_sample_box = UnionRect(ActiveGpu().batch_sample_box, ClampToVram(rect));
        if (rect.x + rect.w > kVramWidth)
        {
            ActiveGpu().batch_sample_box = UnionRect(
                ActiveGpu().batch_sample_box, {0, rect.y, rect.x + rect.w - kVramWidth, rect.h});
        }
    };
    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & kTwoBitMask), 2);
    const SDL_Rect page{static_cast<int>(tpage & 0xFU) * kPageUnitW,
                        static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                        kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    add_wrapped(page);
    if (bpp < 2)
    {
        const SDL_Rect pal{static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                           static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                           bpp != 0 ? kClut8Colors : kClut4Colors, 1};
        add_wrapped(pal);
    }
}

void FlushForHazard(bool is_textured, PsxBlendMode blend, std::uint16_t tpage, std::uint16_t clut,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::size_t need_verts,
                    std::size_t need_indices)
{
    const bool overflow = ActiveGpu().vertex_count + need_verts > kMaxVertices ||
                          ActiveGpu().index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && PrimSamplesRect(tpage, clut, ActiveGpu().pending_box);
    const bool blend_hazard = blend == PsxBlendMode::Software &&
                              (OverlapsPendingTiles(ActiveGpu().pending_tiles, box) ||
                               (psx::WidescreenHostExtraCols() > 0 &&
                                OverlapsPendingTiles(ActiveGpu().wide_pending_tiles, wide_box)));
    if (overflow || tex_hazard || blend_hazard)
    {
        if (tex_hazard || blend_hazard)
        {
            ++ActiveGpu().frame_hazard_flushes;
        }
        Draw_FlushBuffer();
    }
}

void TrackFlashPrimitive(const GpuVertex* verts, std::size_t n_verts, bool is_textured,
                         const SDL_Rect& box)
{
    if (!ActiveGpu().flash_reduction || n_verts == 0U || is_textured)
    {
        return;
    }
    const int disp_area = std::max(1, ActiveGpu().disp_w * ActiveGpu().disp_h);
    if ((box.w * box.h) * 2 < disp_area)
    {
        return;
    }
    constexpr int kChannels = 3;
    constexpr int kFlashThreshold = 216;
    constexpr float kMaxChannel = 255.0F;
    const int luma = (static_cast<int>(verts[0].r) + static_cast<int>(verts[0].g) +
                      static_cast<int>(verts[0].b)) /
                     kChannels;
    if (luma >= kFlashThreshold)
    {
        const float peak = static_cast<float>(luma) / kMaxChannel;
        ActiveGpu().frame_flash_peak = std::max(ActiveGpu().frame_flash_peak, peak);
    }
}

bool SameSurface(std::span<const GpuVertex> a, std::span<const GpuVertex> b)
{
    if (a.size() != b.size() || a.front().a != b.front().a)
    {
        return false;
    }
    constexpr int kMaxTravel = 12;
    constexpr int kMaxWarp = 2;
    const int dx = a.front().x - b.front().x;
    const int dy = a.front().y - b.front().y;
    if (std::abs(dx) > kMaxTravel || std::abs(dy) > kMaxTravel)
    {
        return false;
    }
    // A projected seam may collapse or reopen between frames. Its high UV bytes
    // are a sampling correction, not part of the original texture coordinates.
    const bool seam = ((a.front().tpage | b.front().tpage) & kTpageTileSeamBit) != 0U;
    const int uv_mask = seam ? static_cast<int>(kByteMask) : -1;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if ((a[i].u & uv_mask) != (b[i].u & uv_mask) || (a[i].v & uv_mask) != (b[i].v & uv_mask) ||
            a[i].twin != b[i].twin || std::abs(a[i].x - b[i].x - dx) > kMaxWarp ||
            std::abs(a[i].y - b[i].y - dy) > kMaxWarp)
        {
            return false;
        }
    }
    return true;
}

bool AxisAligned(std::span<const GpuVertex> q)
{
    return q.size() == kQuadVertices && q[0].x == q[2].x && q[0].y == q[1].y &&
           q[1].x == q.back().x && q[2].y == q.back().y;
}

void SetFieldMidpoint(FieldMotion& motion, std::span<const GpuVertex> origin,
                      std::span<const GpuVertex> current)
{
    // Use one rounding rule for every shared edge. At 1x stay on the pixel grid
    // to avoid filtering sprites. Scaled targets can represent half pixels.
    const bool snap = motion.scale == 1U;
    const auto position = [snap](std::int16_t from, std::int16_t to)
    { return static_cast<std::int16_t>(snap ? 2 * std::midpoint(from, to) : from + to); };
    bool moved = false;
    for (std::size_t i = 0; i < origin.size(); ++i)
    {
        auto& vertex = motion.vertices[ActiveGpu().vertex_count + i];
        vertex.x = position(origin[i].x, current[i].x);
        vertex.y = position(origin[i].y, current[i].y);
        const auto& a = origin[i].projected;
        const auto& b = current[i].projected;
        vertex.projected =
            a.depth > 0 && b.depth > 0
                ? ProjectedPoint{a.x + b.x, a.y + b.y, std::midpoint(a.depth, b.depth)}
                : ProjectedPoint{};
        moved |= vertex.projected.depth > 0 && (a.x != b.x || a.y != b.y);
        moved |= vertex.x != 2 * origin[i].x || vertex.y != 2 * origin[i].y;
    }
    if (moved)
    {
        ++motion.moved;
    }
}

int SurfaceTravel(std::span<const GpuVertex> a, std::span<const GpuVertex> b)
{
    int distance = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        distance = std::max({distance, std::abs(a[i].x - b[i].x), std::abs(a[i].y - b[i].y)});
    }
    return distance;
}

FieldMotion::Surface* FindPreviousSurface(FieldMotion::Page& previous, std::size_t bucket,
                                          std::uint32_t key, std::span<const GpuVertex> points)
{
    FieldMotion::Surface* match = nullptr;
    constexpr int kNoMatch = std::numeric_limits<int>::max();
    int nearest = kNoMatch;
    int next = kNoMatch;
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        if (surface.matched || surface.name != 0U || surface.key != key ||
            !SameSurface(surface.Points(), points))
        {
            continue;
        }
        const int distance = SurfaceTravel(surface.Points(), points);
        if (distance < nearest)
        {
            next = nearest;
            nearest = distance;
            match = &surface;
        }
        else
        {
            next = std::min(next, distance);
        }
    }
    // Holding one repeated terrain tile still opens cracks as its neighbors scroll.
    // Only resolve duplicates when one tile travels less than half as far as the rest.
    if (next != kNoMatch && (AxisAligned(points) || 2 * nearest >= next))
    {
        return nullptr;
    }
    return match;
}

FieldMotion::Surface* FindNamedSurface(FieldMotion::Page& previous, std::size_t bucket,
                                       const FieldMotion::Surface& current)
{
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        if (surface.name == current.name && surface.part == current.part &&
            surface.count == current.count && !surface.matched)
        {
            return &surface;
        }
    }
    return nullptr;
}

void TrackAnchoredVertices(FieldMotion& motion, std::size_t count)
{
    const auto& owner = motion.owner;
    const auto named = [&owner](const FieldMotion::Anchor& anchor)
    { return anchor.name == owner.name; };
    if (std::ranges::none_of(motion.current.anchors, named))
    {
        motion.current.anchors.push_back({owner.name, owner.anchor_x, owner.anchor_y});
    }
    ++motion.tracked;
    const auto origin = std::ranges::find_if(motion.previous.anchors, named);
    if (!motion.rendering || origin == motion.previous.anchors.end())
    {
        return;
    }
    ++motion.matched;
    const int snap = motion.scale == 1U ? 2 : 1;
    const int dx = (owner.anchor_x - origin->x) / snap * snap;
    const int dy = (owner.anchor_y - origin->y) / snap * snap;
    if (dx == 0 && dy == 0)
    {
        return;
    }
    ++motion.moved;
    for (std::size_t i = 0; i < count; ++i)
    {
        auto& vertex = motion.vertices[ActiveGpu().vertex_count + i];
        vertex.x = static_cast<std::int16_t>(vertex.x - dx);
        vertex.y = static_cast<std::int16_t>(vertex.y - dy);
    }
}

const GpuVertex* PreviousCorner(const FieldMotion::Page& page, std::uint64_t key)
{
    if (page.corner_heads.empty())
    {
        return nullptr;
    }
    auto index = page.corner_heads[key % page.corner_heads.size()];
    while (index != 0U)
    {
        const auto& corner = page.corners[index - 1U];
        if (corner.key == key)
        {
            return &page.surfaces[corner.surface].vertices[corner.index];
        }
        index = corner.next;
    }
    return nullptr;
}

void TrackCorners(FieldMotion& motion, std::span<const GpuVertex> points)
{
    std::array<GpuVertex, kQuadVertices> origin{};
    auto& page = motion.current;
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const auto key = motion.sources[i];
        auto& head = page.corner_heads[key % page.corner_heads.size()];
        page.corners.push_back({key, head, page.surfaces.size() - 1U, i});
        head = page.corners.size();
        const auto* previous = PreviousCorner(motion.previous, key);
        origin[i] = previous ? *previous : points[i];
    }
    if (motion.rendering)
    {
        SetFieldMidpoint(motion, std::span{origin}.first(points.size()), points);
    }
}

void TrackFieldSurface(FieldMotion& motion, std::span<const GpuVertex> points)
{
    const auto& first = points.front();
    constexpr auto kProjectionFlags =
        kTpageTileSeamBit | kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit;
    const auto page = static_cast<std::uint32_t>(first.tpage & ~kProjectionFlags);
    constexpr auto kFlatSurface = static_cast<std::uint32_t>(kTpageNoTextureBit) << kHalfWordShift;
    const auto key = (first.tpage & kTpageNoTextureBit) != 0U
                         ? kFlatSurface | (static_cast<std::uint32_t>(first.r) << kHalfWordShift) |
                               (static_cast<std::uint32_t>(first.g) << kByteShift) | first.b
                         : (page << kHalfWordShift) | first.clut;
    // Only the low UV bytes are common to both normal and seam-corrected tiles.
    // The full surface comparison below still rejects collisions.
    const std::uint32_t uv = (static_cast<std::uint32_t>(first.u) & kByteMask) |
                             ((static_cast<std::uint32_t>(first.v) & kByteMask) << kByteShift);
    const std::uint64_t name = motion.owner.name;
    const std::uint32_t part = motion.owner_part++;
    const auto bucket = static_cast<std::size_t>((name != 0U ? name + part : key ^ uv) %
                                                 motion.current.heads.size());
    auto& head = motion.current.heads[bucket];
    auto& surface = motion.current.surfaces.emplace_back(
        FieldMotion::Surface{{}, key, head, points.size(), name, part});
    std::ranges::copy(points, surface.vertices.begin());
    head = motion.current.surfaces.size();
    ++motion.current.remaining;
    ++motion.tracked;
    const bool shared = motion.sources.front() != 0;
    if (shared)
    {
        TrackCorners(motion, points);
    }
    if (!motion.rendering)
    {
        return;
    }
    auto* match = name != 0U ? FindNamedSurface(motion.previous, bucket, surface)
                             : FindPreviousSurface(motion.previous, bucket, key, points);
    if (match == nullptr)
    {
        return;
    }
    ++motion.matched;
    if (!shared)
    {
        SetFieldMidpoint(motion, match->Points(), points);
    }
    match->matched = true;
    --motion.previous.remaining;
}

void AppendHalfPixelVertices(FieldMotion& motion, std::span<const GpuVertex> verts)
{
    // Signed 11-bit positions fit in half-pixel units. Unmatched geometry stays at
    // its endpoint. For matched quads the sum gives the exact midpoint in these units.
    for (const auto& source : verts)
    {
        auto& vertex = motion.vertices.emplace_back(source);
        vertex.projected.x *= 2;
        vertex.projected.y *= 2;
        vertex.x = static_cast<std::int16_t>(vertex.x * 2);
        vertex.y = static_cast<std::int16_t>(vertex.y * 2);
    }
}

void TrackFieldVertices(const GpuVertex* verts, std::size_t count, bool textured)
{
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion;
    if (!IsMainDisplayScissor(gpu.scissor) || gpu.scissor.y < motion.page ||
        gpu.scissor.y + gpu.scissor.h > motion.page + kWideBaseHeight / 2)
    {
        motion.rendering = false;
        return;
    }
    if (motion.rendering)
    {
        AppendHalfPixelVertices(motion, {verts, count});
    }
    if (gpu.draw_offset_x != 0 || gpu.draw_offset_y != motion.page)
    {
        return;
    }
    if (motion.owner.anchored && motion.owner.name != 0U)
    {
        TrackAnchoredVertices(motion, count);
        return;
    }
    if (count != kTriVertices && count != kQuadVertices)
    {
        return;
    }
    // Opaque flat polygons can back a textured wall tile. They need the same camera motion
    // so the backing stays covered at the midpoint.
    constexpr auto kFlatPolygonMask = kTpagePolygonBit | kTpageCanDitherBit;
    const bool flat_opaque =
        (verts->tpage & kFlatPolygonMask) == kTpagePolygonBit && verts->a == kOpaqueAlpha;
    if (textured || flat_opaque || motion.sources.front() != 0)
    {
        TrackFieldSurface(motion, {verts, count});
    }
}

bool TraceGeometry()
{
    static const char* const s_ticks = core::GetEnv("GPU_GEOMETRY_TICKS");
    static const bool s_configured = s_ticks && core::GetEnv("GPU_GEOMETRY_TRACE");
    if (!s_configured)
    {
        return false;
    }
    static std::uint64_t s_last = 0;
    static bool s_enabled = false;
    const auto tick = CurrentVideoTick();
    if (tick != s_last)
    {
        s_last = tick;
        s_enabled = std::string_view(s_ticks).contains(std::format(",{},", tick));
    }
    return s_enabled;
}

ProjectedPoint TracePosition(const GpuVertex& vertex, bool scaled)
{
    if (scaled && vertex.projected.depth > 0)
    {
        return vertex.projected;
    }
    return {static_cast<float>(vertex.x), static_cast<float>(vertex.y), 0};
}

void LogGeometry(std::span<const GpuVertex> input)
{
    const auto& gpu = ActiveGpu();
    const auto& motion = gpu.motion;
    const auto& owner = motion.owner;
    if (!owner.name || input.size() != kQuadVertices)
    {
        return;
    }
    const bool paired =
        motion.rendering && motion.vertices.size() >= gpu.vertex_count + input.size();
    std::string row = std::format("{} {} {} {} {} {}", CurrentVideoTick(), owner.name,
                                  owner.anchored, owner.anchor_x, owner.anchor_y, paired);
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        const auto& v = input[i];
        const auto& m = paired ? motion.vertices[gpu.vertex_count + i] : v;
        const bool scaled = gpu.wide_target_scale > 1U || ActiveRenderScale() > 1U;
        const auto current = TracePosition(v, scaled);
        const auto mid = TracePosition(m, scaled);
        const float unit = paired ? 0.5F : 1.0F;
        row += std::format(" {} {} {} {} {} {} {}", v.x, v.y, current.x, current.y, mid.x * unit,
                           mid.y * unit, motion.sources[i]);
    }
    static const auto s_trace = core::OpenFile(core::GetEnv("GPU_GEOMETRY_TRACE"), "w");
    if (s_trace)
    {
        std::fprintf(s_trace.get(), "%s\n", row.c_str());
        std::fflush(s_trace.get());
    }
}

void AppendBatchRun(std::uint32_t first_index, std::uint32_t index_count, PsxBlendMode blend)
{
    auto& runs = ActiveGpu().batch_runs;
    if (!runs.empty() && runs.back().blend == blend)
    {
        runs.back().index_count += index_count;
        return;
    }
    runs.push_back(BatchDrawRun{first_index, index_count, blend});
}

bool IsLantern(const GpuVertex& v)
{
    constexpr auto kPageMask = 0x1FFU;
    constexpr auto kFlamePage = 0x1BU;
    constexpr auto kFlameClut = 0x78C7U;
    constexpr auto kLampPage = 0x95U;
    constexpr auto kLampClut = 0x7900U;
    constexpr std::array<int, 4> kFlame{240, 20, 248, 31};
    constexpr std::array<int, 4> kLeft{96, 128, 111, 175};
    constexpr std::array<int, 4> kRight{112, 128, 127, 175};
    const auto page = v.tpage & kPageMask;
    if (page != kFlamePage && page != kLampPage)
    {
        return false;
    }
    const std::array<int, 4> bounds{v.u_min, v.v_min, v.u_max, v.v_max};
    return (page == kFlamePage && v.clut == kFlameClut && bounds == kFlame) ||
           (page == kLampPage && v.clut == kLampClut && (bounds == kLeft || bounds == kRight));
}

void RecordLightSource()
{
    auto& gpu = ActiveGpu();
    if (IsMainDisplayScissor(gpu.scissor))
    {
        gpu.light_sources[static_cast<std::size_t>(gpu.scissor.y / (kWideBaseHeight / 2))] = true;
    }
}

void SetLightTag(std::span<GpuVertex> vertices, std::uint8_t tag)
{
    for (auto& vertex : vertices)
    {
        vertex.a = tag;
    }
}

void TagLightVertices(std::span<GpuVertex> vertices, bool semi, const SDL_Rect& box)
{
    constexpr int kMaxSourceSize = kWideBaseWidth / 2;
    constexpr int kActorAlpha = 192;
    constexpr auto kRaisedAlpha = kOpaqueAlpha - 1;
    constexpr auto kLampAlpha = kRaisedAlpha - 1;
    constexpr int kMaxHeight = kLampAlpha - kActorAlpha - 1;
    const auto& owner = ActiveGpu().motion.owner;
    const bool broad = box.w > kMaxSourceSize || box.h > kMaxSourceSize;
    if (semi && broad)
    {
        SetLightTag(vertices, 0);
        return;
    }
    if (semi)
    {
        constexpr unsigned kAbrShift = 5U;
        if (((vertices.front().tpage >> kAbrShift) & kTwoBitMask) == 1U)
        {
            RecordLightSource();
        }
    }
    else if (owner.raised && IsLantern(vertices.front()))
    {
        RecordLightSource();
        SetLightTag(vertices, kLampAlpha);
    }
    else if (owner.raised)
    {
        SetLightTag(vertices, kRaisedAlpha);
    }
    else if (owner.anchored)
    {
        for (auto& vertex : vertices)
        {
            const int height = std::clamp(owner.anchor_y - vertex.y, 0, kMaxHeight);
            vertex.a = static_cast<std::uint8_t>(kActorAlpha + height);
        }
    }
}

void PrepareLightVertices(std::size_t n_verts, bool is_semi, const SDL_Rect& box)
{
    if (ActiveGpu().scene_layer == psx::SceneLayer::World)
    {
        auto& gpu = ActiveGpu();
        TagLightVertices({&gpu.vertices[gpu.vertex_count], n_verts}, is_semi, box);
        if (gpu.motion.rendering)
        {
            for (std::size_t i = 0; i < n_verts; ++i)
            {
                const auto index = gpu.vertex_count + i;
                gpu.motion.vertices[index].a = gpu.vertices[index].a;
            }
        }
    }
}

void AppendVertices(const GpuVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, PsxBlendMode blend,
                    const SDL_Rect& box, const SDL_Rect& wide_box)
{
    TrackFlashPrimitive(verts, n_verts, is_textured, box);
    if (ActiveGpu().motion.tracking)
    {
        TrackFieldVertices(verts, n_verts, is_textured);
    }
    if (TraceGeometry())
    {
        LogGeometry({verts, n_verts});
    }
    const auto base = static_cast<std::uint16_t>(ActiveGpu().vertex_count);
    const auto first_index = static_cast<std::uint32_t>(ActiveGpu().index_count);
    std::memcpy(&ActiveGpu().vertices[ActiveGpu().vertex_count], verts,
                n_verts * sizeof(GpuVertex));
    PrepareLightVertices(n_verts, is_semi, box);
    for (std::size_t i = 0; i < n_idx; ++i)
    {
        ActiveGpu().indices[ActiveGpu().index_count + i] =
            static_cast<std::uint16_t>(base + idx[i]);
    }
    ActiveGpu().vertex_count += n_verts;
    ActiveGpu().index_count += n_idx;
    AppendBatchRun(first_index, static_cast<std::uint32_t>(n_idx), blend);
    ActiveGpu().batch_has_texture = ActiveGpu().batch_has_texture || is_textured;
    ActiveGpu().batch_has_semitrans = ActiveGpu().batch_has_semitrans || is_semi;
    ActiveGpu().batch_needs_dst = ActiveGpu().batch_needs_dst || (blend == PsxBlendMode::Software);
    ActiveGpu().pending_box = UnionRect(ActiveGpu().pending_box, box);
    ActiveGpu().wide_pending_box = UnionRect(ActiveGpu().wide_pending_box, wide_box);
    MarkPendingTiles(ActiveGpu().pending_tiles, box);
    if (wide_box.w > 0 && wide_box.h > 0)
    {
        MarkPendingTiles(ActiveGpu().wide_pending_tiles, wide_box);
    }
}

void EmitWideWingQuad(int x0, int x1, int y0, int y1, const GpuVertex& top_ref,
                      const GpuVertex& bot_ref, bool is_semi)
{
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    std::array<GpuVertex, kQuadVertices> wing = {top_ref, top_ref, bot_ref, bot_ref};
    constexpr std::size_t kV3 = 3U;
    wing[0].x = static_cast<std::int16_t>(x0);
    wing[0].y = static_cast<std::int16_t>(y0);
    wing[1].x = static_cast<std::int16_t>(x1);
    wing[1].y = static_cast<std::int16_t>(y0);
    wing[2].x = static_cast<std::int16_t>(x0);
    wing[2].y = static_cast<std::int16_t>(y1);
    wing[kV3].x = static_cast<std::int16_t>(x1);
    wing[kV3].y = static_cast<std::int16_t>(y1);
    const SDL_Rect wide_box = WideVerticesBounds(wing.data(), wing.size());
    const PsxBlendMode blend =
        ResolveBlendMode(false, is_semi, ActiveGpu().cur_tpage, {0, 0, 0, 0});
    FlushForHazard(false, blend, ActiveGpu().cur_tpage, 0, {0, 0, 0, 0}, wide_box, kQuadVertices,
                   kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    AppendVertices(wing.data(), wing.size(), kIdx.data(), kIdx.size(), false, is_semi, blend,
                   {0, 0, 0, 0}, wide_box);
}

void ComputeQuadExtents(const GpuVertex* verts, int& min_x, int& max_x, int& min_y, int& max_y)
{
    min_x = max_x = verts[0].x;
    min_y = max_y = verts[0].y;
    for (std::size_t i = 1; i < kQuadVertices; ++i)
    {
        min_x = std::min<int>(min_x, verts[i].x);
        max_x = std::max<int>(max_x, verts[i].x);
        min_y = std::min<int>(min_y, verts[i].y);
        max_y = std::max<int>(max_y, verts[i].y);
    }
}

bool FindAlignedFullscreenCorners(const GpuVertex* verts, int& min_x, int& max_x, int& min_y,
                                  int& max_y, std::array<const GpuVertex*, kQuadVertices>& corners)
{
    constexpr int kWideMinCoverW = 319;
    constexpr int kWideMinCoverH = 239;
    ComputeQuadExtents(verts, min_x, max_x, min_y, max_y);
    if (min_x > 0 || max_x < kWideMinCoverW || min_y > 0 || max_y < kWideMinCoverH)
    {
        return false;
    }
    corners.fill(nullptr);
    for (std::size_t i = 0; i < kQuadVertices; ++i)
    {
        const bool is_left = verts[i].x == min_x;
        const bool is_right = verts[i].x == max_x;
        const bool is_top = verts[i].y == min_y;
        const bool is_bot = verts[i].y == max_y;
        if ((!is_left && !is_right) || (!is_top && !is_bot))
        {
            return false;
        }
        corners[(is_right ? 1U : 0U) | (is_bot ? 2U : 0U)] = &verts[i];
    }
    return std::ranges::all_of(corners, [](const GpuVertex* p) { return p != nullptr; });
}

void MaybeAppendWideFadeWings(const GpuVertex* verts, std::size_t n_verts, bool is_textured,
                              bool is_semi)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || is_textured || n_verts != kQuadVertices || ActiveGpu().draw_offset_x != 0 ||
        !IsFullWidthMainDisplayScissor(ActiveGpu().scissor))
    {
        return;
    }
    int min_x = 0;
    int max_x = 0;
    int min_y = 0;
    int max_y = 0;
    std::array<const GpuVertex*, kQuadVertices> corners{};
    if (!FindAlignedFullscreenCorners(verts, min_x, max_x, min_y, max_y, corners))
    {
        return;
    }
    constexpr std::size_t kCornerBR = 3U;
    EmitWideWingQuad(-extra, min_x, min_y, max_y, *corners[0], *corners[2], is_semi);
    const int right_x0 = std::max(max_x, kWideBaseWidth);
    EmitWideWingQuad(right_x0, kWideBaseWidth + extra, min_y, max_y, *corners[1],
                     *corners[kCornerBR], is_semi);
}

void SetVertexColor(GpuVertex& v, std::uint32_t word, bool shade_tex, bool is_semi)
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

void DecodeVertexUv(GpuVertex& v, std::uint32_t uv, std::size_t index, std::uint16_t& clut,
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

int ParsePolygonVertices(const GpuPacketWord* packets, int max_len, const PolygonFlags& flags,
                         std::size_t n_verts, std::array<GpuVertex, kQuadVertices>& verts,
                         std::uint16_t& clut, std::uint16_t& tpage)
{
    auto color_word = static_cast<std::uint32_t>(packets[0]);
    int at = 1;
    for (std::size_t i = 0; i < n_verts && at < max_len; ++i)
    {
        SetVertexColor(verts[i], color_word, flags.shade, flags.semi);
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

void UnwrapAxisUv(std::array<GpuVertex, kQuadVertices>& verts, std::size_t n_verts,
                  std::int16_t GpuVertex::* uv_member, std::int16_t GpuVertex::* pos_member,
                  std::int16_t& uv_min, std::int16_t& uv_max)
{
    constexpr std::int16_t kUvWrapPeriod = 256;
    constexpr std::int16_t kUvWrapHalf = 128;
    if (uv_max - uv_min <= kUvWrapHalf)
    {
        return;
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
            : ((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit | kTpagePolygonBit));
    if (flags.shade && (flags.gouraud || flags.textured))
    {
        packed = static_cast<std::uint16_t>(packed | kTpageCanDitherBit);
        if (ActiveGpu().dither_flag)
        {
            packed = static_cast<std::uint16_t>(packed | kTpageDitherBit);
        }
    }
    return packed;
}

bool ProjectedCellAxis(int pixels, int texels) noexcept
{
    // Area_DrawObjectSprite uses 8, 16, 24 or 32 texels per cell axis. Beyond
    // 1.875x it clips the last UV, so the trailing coordinate is no longer exclusive.
    constexpr int kCellUnit = 8;
    constexpr int kMaxCellSize = 32;
    constexpr int kMaxProjectedUnit = 15;
    return texels > 0 && texels <= kMaxCellSize && texels % kCellUnit == 0 &&
           pixels * kCellUnit <= texels * kMaxProjectedUnit;
}

std::uint16_t SpriteQuadFlags(const std::array<GpuVertex, kQuadVertices>& verts,
                              std::uint16_t tpage) noexcept
{
    const auto& [tl, tr, bl, br] = verts;
    const int dx = tr.x - tl.x;
    const int dy = bl.y - tl.y;
    const int du = tr.u - tl.u;
    const int dv = bl.v - tl.v;
    if (tl.x != bl.x || tr.x != br.x || tl.y != tr.y || bl.y != br.y || tl.u != bl.u ||
        tr.u != br.u || tl.v != tr.v || bl.v != br.v || dx == 0 || dy <= 0)
    {
        return 0;
    }
    // Projected paletted cells keep their atlas bounds as the camera moves.
    constexpr std::uint16_t kDirectColor = 0x100U;
    const bool one_to_one = std::abs(dx) == std::abs(du) && dy == dv;
    if (!one_to_one &&
        ((tpage & kDirectColor) != 0U || !ProjectedCellAxis(std::abs(dx), std::abs(du)) ||
         !ProjectedCellAxis(dy, dv)))
    {
        return 0;
    }
    return static_cast<std::uint16_t>(kTpageSpriteQuadBit |
                                      ((dx > 0) != (du > 0) ? kTpageSpriteQuadFlipUBit : 0U));
}

void FinalizePolygonAttributes(std::array<GpuVertex, kQuadVertices>& verts, std::size_t n_verts,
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
        if ((ActiveGpu().cur_twin & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::u, &GpuVertex::x, u_min, u_max);
        }
        if (((ActiveGpu().cur_twin >> kByteShift) & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y, v_min, v_max);
        }
    }
    const bool sprite_candidate =
        flags.textured && flags.quad && ActiveGpu().cur_twin == kDefaultTwin;
    const auto sprite_flags = sprite_candidate ? SpriteQuadFlags(verts, tpage) : 0U;
    const auto packed_tpage =
        static_cast<std::uint16_t>(PackPolygonTpage(flags, tpage) | sprite_flags);
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        verts[i].clut = clut;
        verts[i].tpage = packed_tpage;
        verts[i].twin = ActiveGpu().cur_twin;
        verts[i].u_min = u_min;
        verts[i].v_min = v_min;
        verts[i].u_max = u_max;
        verts[i].v_max = v_max;
    }
}

void PackTileSeamUv(std::array<GpuVertex, kQuadVertices>& verts) noexcept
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

bool ValidTriangleSpan(const GpuVertex& a, const GpuVertex& b, const GpuVertex& c)
{
    const int dx = std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x});
    const int dy = std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y});
    return dx < kVramWidth && dy < kVramHeight;
}

void ApplyProjection(const GpuPacketWord* packets, std::span<GpuVertex> vertices)
{
    const auto* points = psx::FindProjection(packets);
    if (!points)
    {
        return;
    }
    constexpr float kTolerance = 1.5F;
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        const auto& v = vertices[i];
        const auto& point = points[i];
        const auto packed =
            static_cast<std::uint16_t>(v.x) | (static_cast<std::uint32_t>(v.y) << kHalfWordShift);
        const bool valid = point.depth > 0 &&
                           std::abs(point.x - static_cast<float>(v.x)) < kTolerance &&
                           std::abs(point.y - static_cast<float>(v.y)) < kTolerance;
        if (point.packed != packed || !valid)
        {
            return;
        }
    }
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        if (psx::PrecisionEnabled())
        {
            vertices[i].projected = {points[i].x, points[i].y, points[i].depth};
        }
        ActiveGpu().motion.sources[i] = points[i].source;
    }
}

template <typename Point>
bool SameSideOfQuadDiagonal(const Point& a, const Point& b, const Point& c, const Point& d)
{
    const auto side = [&](const Point& p)
    { return ((c.x - b.x) * (p.y - b.y)) - ((c.y - b.y) * (p.x - b.x)); };
    const auto first = side(a);
    const auto last = side(d);
    return (first < 0 && last < 0) || (first > 0 && last > 0);
}

bool QuadTrianglesOverlap(const std::array<GpuVertex, kQuadVertices>& vertices)
{
    const auto& [a, b, c, d] = vertices;
    return SameSideOfQuadDiagonal(a, b, c, d) ||
           (a.projected.depth > 0 &&
            SameSideOfQuadDiagonal(a.projected, b.projected, c.projected, d.projected));
}

bool BypassesViewportClip(const GpuVertex* verts, std::size_t n_verts, bool textured) noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    const auto& gpu = ActiveGpu();
    if (!gpu.clip_to_viewport || extra <= 0 || textured || n_verts != kQuadVertices ||
        gpu.draw_offset_x != 0 || !IsFullWidthMainDisplayScissor(gpu.scissor))
    {
        return false;
    }
    int min_x = 0;
    int max_x = 0;
    int min_y = 0;
    int max_y = 0;
    ComputeQuadExtents(verts, min_x, max_x, min_y, max_y);
    if (min_x <= -extra && max_x >= kWideBaseWidth + extra - 1)
    {
        return true;
    }
    std::array<const GpuVertex*, kQuadVertices> corners{};
    return FindAlignedFullscreenCorners(verts, min_x, max_x, min_y, max_y, corners);
}

void CommitPrimitive(const std::array<GpuVertex, kQuadVertices>& vertices, std::size_t n_verts,
                     const std::uint16_t* idx, std::size_t n_idx, bool textured, bool semi,
                     std::uint16_t tpage, std::uint16_t clut)
{
    const auto* verts = vertices.data();
    const bool bypass_clip = BypassesViewportClip(verts, n_verts, textured);
    if (bypass_clip)
    {
        Draw_FlushBuffer();
        ActiveGpu().clip_to_viewport = false;
    }
    const SDL_Rect box = VerticesBounds(verts, n_verts);
    const SDL_Rect wide_box = WideVerticesBounds(verts, n_verts);
    const bool overlap =
        textured && semi && n_idx == kQuadIndices && QuadTrianglesOverlap(vertices);
    const auto blend =
        overlap ? PsxBlendMode::Software : ResolveBlendMode(textured, semi, tpage, box);
    FlushForHazard(textured, blend, tpage, clut, box, wide_box, n_verts, n_idx);
    if (textured)
    {
        RecordSampledBounds(tpage, clut);
    }
    if (IsHwBlendMode(blend))
    {
        RecordHwBlendDepth(box, wide_box);
    }
    AppendVertices(verts, n_verts, idx, n_idx, textured, semi, blend, box, wide_box);
    MaybeAppendWideFadeWings(verts, n_verts, textured, semi);
    if (bypass_clip)
    {
        Draw_FlushBuffer();
        ActiveGpu().clip_to_viewport = true;
    }
}

int PushPolygon(const GpuPacketWord* packets, int max_len, std::uint8_t code)
{
    const PolygonFlags flags{
        .textured = (code & kPrimTextured) != 0,
        .gouraud = (code & kPrimGouraud) != 0,
        .semi = (code & kPrimSemiTrans) != 0,
        .quad = (code & kPrimExtraVertex) != 0,
        .shade = (code & 1U) == 0 || (code & kPrimTextured) == 0,
    };
    const std::size_t n_verts = flags.quad ? kQuadVertices : kTriVertices;
    std::array<GpuVertex, kQuadVertices> verts{};
    std::uint16_t clut = 0;
    std::uint16_t tpage = ActiveGpu().cur_tpage;
    const int at = ParsePolygonVertices(packets, max_len, flags, n_verts, verts, clut, tpage);
    FinalizePolygonAttributes(verts, n_verts, flags, clut, tpage);
    ApplyProjection(packets, std::span{verts}.first(n_verts));
    if (flags.textured && flags.quad && !flags.gouraud &&
        (!flags.semi || ActiveGpu().motion.sources.front() != 0))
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
    if (flags.quad && ValidTriangleSpan(verts[1], verts[kQuadV3], verts[2]))
    {
        indices[n_idx++] = 1;
        indices[n_idx++] = kQuadI3;
        indices[n_idx++] = 2;
    }
    if (n_idx > 0U)
    {
        CommitPrimitive(verts, n_verts, indices.data(), n_idx, flags.textured, flags.semi, tpage,
                        clut);
    }
    return at;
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
                                            y1 + ctx.off_y, ActiveGpu().scissor);
    const SDL_Rect wide_box =
        ctx.wide_extra > 0
            ? ClipAxisAlignedBox(x0 + ctx.off_x + ctx.wide_extra, y0 + ctx.off_y,
                                 x1 + ctx.off_x + ctx.wide_extra, y1 + ctx.off_y, ctx.wide_clip)
            : SDL_Rect{0, 0, 0, 0};
    if (box.w <= 0 && wide_box.w <= 0)
    {
        return;
    }
    if (ActiveGpu().vertex_count + kQuadVertices > kMaxVertices ||
        ActiveGpu().index_count + kQuadIndices > kMaxIndices)
    {
        Draw_FlushBuffer();
    }
    std::array<GpuVertex, kQuadVertices> q{};
    constexpr std::size_t kV3 = 3U;
    q[0].x = static_cast<std::int16_t>(x0);
    q[0].y = static_cast<std::int16_t>(y0);
    q[1].x = static_cast<std::int16_t>(x1);
    q[1].y = static_cast<std::int16_t>(y0);
    q[2].x = static_cast<std::int16_t>(x1);
    q[2].y = static_cast<std::int16_t>(y1);
    q[kV3].x = static_cast<std::int16_t>(x0);
    q[kV3].y = static_cast<std::int16_t>(y1);
    for (GpuVertex& v : q)
    {
        SetVertexColor(v, color, true, ctx.is_semi);
        v.tpage = ctx.lt;
        v.twin = ActiveGpu().cur_twin;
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
    if (extra <= 0 || !IsMainDisplayScissor(ActiveGpu().scissor))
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
    auto lt = static_cast<std::uint16_t>((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit |
                                         kTpageCanDitherBit);
    if (ActiveGpu().dither_flag)
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    const int extra =
        IsMainDisplayScissor(ActiveGpu().scissor) ? psx::WidescreenHostExtraCols() : 0;
    return {
        .lt = lt,
        .is_semi = is_semi,
        .blend = blend,
        .off_x = ActiveGpu().draw_offset_x,
        .off_y = ActiveGpu().draw_offset_y,
        .wide_extra = extra,
        .wide_clip = extra > 0 ? BatchWideClip(extra) : SDL_Rect{0, 0, 0, 0},
    };
}

void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                     std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = static_cast<int>(x1) - static_cast<int>(x0);
    const int dy = static_cast<int>(y1) - static_cast<int>(y0);
    if (std::abs(dx) >= kVramWidth || std::abs(dy) >= kVramHeight)
    {
        return;
    }
    const int min_x = std::min(static_cast<int>(x0), static_cast<int>(x1));
    const int min_y = std::min(static_cast<int>(y0), static_cast<int>(y1));
    const int max_x = std::max(static_cast<int>(x0), static_cast<int>(x1));
    const int max_y = std::max(static_cast<int>(y0), static_cast<int>(y1));
    const SDL_Rect raw{min_x + ActiveGpu().draw_offset_x, min_y + ActiveGpu().draw_offset_y,
                       max_x - min_x + 1, max_y - min_y + 1};
    const SDL_Rect line_clip = ActiveLineClipRect();
    SDL_Rect seg_clip{};
    if (!SDL_GetRectIntersection(&raw, &line_clip, &seg_clip))
    {
        return;
    }
    SDL_Rect seg_box{0, 0, 0, 0};
    (void)SDL_GetRectIntersection(&raw, &ActiveGpu().scissor, &seg_box);
    const SDL_Rect seg_wide_box = ClipLineBoxToWide(raw);
    const PsxBlendMode blend = ResolveBlendMode(false, is_semi, ActiveGpu().cur_tpage, seg_box);
    FlushForHazard(false, blend, ActiveGpu().cur_tpage, 0, seg_box, seg_wide_box, kQuadVertices,
                   kQuadIndices);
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

int PushLine(const GpuPacketWord* packets, int max_len, std::uint8_t code)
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

int DecodeTileSize(std::uint8_t code, const GpuPacketWord* packets, int& at, int max_len, int& w,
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
        w = static_cast<int>(wh & kTileWidthMask);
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
};

void EmitTileQuad(const TileSpec& tile)
{
    const int u0 = ActiveGpu().tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = ActiveGpu().tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = ActiveGpu().tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = ActiveGpu().tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);
    const auto u_min =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    const auto u_max =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    const auto v_min =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    const auto v_max =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));

    const std::uint16_t tpage =
        tile.textured
            ? static_cast<std::uint16_t>(ActiveGpu().cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit);

    std::array<GpuVertex, kQuadVertices> q{};
    const std::array<int, kQuadVertices> vx = {tile.x, tile.x + tile.w, tile.x, tile.x + tile.w};
    const std::array<int, kQuadVertices> vy = {tile.y, tile.y, tile.y + tile.h, tile.y + tile.h};
    const std::array<int, kQuadVertices> vu = {u0, u1, u0, u1};
    const std::array<int, kQuadVertices> vv = {v0, v0, v1, v1};
    for (std::size_t i = 0; i < q.size(); ++i)
    {
        q[i].x = static_cast<std::int16_t>(vx[i]);
        q[i].y = static_cast<std::int16_t>(vy[i]);
        q[i].u = static_cast<std::int16_t>(vu[i]);
        q[i].v = static_cast<std::int16_t>(vv[i]);
        q[i].clut = tile.clut;
        q[i].tpage = tpage;
        q[i].twin = ActiveGpu().cur_twin;
        q[i].u_min = u_min;
        q[i].v_min = v_min;
        q[i].u_max = u_max;
        q[i].v_max = v_max;
        SetVertexColor(q[i], tile.color_word, tile.shade, tile.semi);
    }

    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    CommitPrimitive(q, q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi,
                    ActiveGpu().cur_tpage, tile.clut);
}

int PushTile(const GpuPacketWord* packets, int max_len, std::uint8_t code)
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
        EmitTileQuad(tile);
    }
    return at;
}

void UpdateScissor()
{
    const int width = ActiveGpu().area_end_x - ActiveGpu().area_start_x + 1;
    const int height = ActiveGpu().area_end_y - ActiveGpu().area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVram({ActiveGpu().area_start_x, ActiveGpu().area_start_y, width, height});
    if (next.x == ActiveGpu().scissor.x && next.y == ActiveGpu().scissor.y &&
        next.w == ActiveGpu().scissor.w && next.h == ActiveGpu().scissor.h)
    {
        return;
    }
    if (!ActiveGpu().device && !InitPlatform())
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().scissor = next;
}

void PrepareSingleDstMsaa(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* resolved_tex,
                          SDL_GPUTexture* msaa_tex, unsigned w, unsigned h, bool use_msaa_dst,
                          const SDL_Rect& copy_rect, SDL_Rect& dirty_rect, bool& needs_resolve)
{
    if (msaa_tex == nullptr)
    {
        return;
    }
    if (!use_msaa_dst)
    {
        ResolveMsaaTargetIfNeeded(cmd, msaa_tex, resolved_tex, w, h, dirty_rect, needs_resolve);
        return;
    }
    if (RectsIntersect(dirty_rect, copy_rect))
    {
        SeedMsaaTargetRect(cmd, resolved_tex, msaa_tex, w, h, dirty_rect);
    }
}

struct StagedBatchSlices
{
    Uint32 xfer_off = 0U;
    Uint32 vtx_bytes = 0U;
    Uint32 vtx_aligned = 0U;
    Uint32 idx_bytes = 0U;
    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
};

bool StageBatchSlices(StagedBatchSlices& out)
{
    GpuContext& gpu = ActiveGpu();
    out.vtx_bytes = static_cast<Uint32>(gpu.vertex_count * sizeof(GpuVertex));
    out.idx_bytes = static_cast<Uint32>(gpu.index_count * sizeof(std::uint16_t));
    out.vtx_aligned = (out.vtx_bytes + kGeomAlign - 1U) & ~(kGeomAlign - 1U);
    bool xfer_cycle = true;
    AllocGpuRingSlot(out.vtx_aligned + out.idx_bytes, kVtxTransferRingBytes, gpu.vtx_transfer_used,
                     gpu.vtx_transfer_cycle, out.xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out.xfer_off, gpu.vertices.data(), out.vtx_bytes);
    std::memcpy(mapped + out.xfer_off + out.vtx_aligned, gpu.indices.data(), out.idx_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get());
    AllocGpuRingSlot(out.vtx_bytes, kVbufRingBytes, gpu.vbuf_used, gpu.vbuf_cycle,
                     gpu.batch_vbuf_offset, out.vbuf_cycle);
    AllocGpuRingSlot(out.idx_bytes, kIbufRingBytes, gpu.ibuf_used, gpu.ibuf_cycle,
                     gpu.batch_ibuf_offset, out.ibuf_cycle);
    return true;
}

struct BatchDstCopyPlan
{
    SDL_GPUTexture* nx_src = nullptr;
    SDL_GPUTexture* nx_dst = nullptr;
    SDL_Rect nx_rect{0, 0, 0, 0};
    SDL_GPUTexture* wide_src = nullptr;
    SDL_GPUTexture* wide_dst = nullptr;
    SDL_Rect wide_rect{0, 0, 0, 0};
};

void PlanSingleDstCopy(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUTexture* dst_tex,
                       SDL_GPUTexture* msaa_target, SDL_GPUTexture* msaa_dst, unsigned tw,
                       unsigned th, const SDL_Rect& copy_rect, SDL_Rect& msaa_dirty_rect,
                       bool& msaa_needs_resolve, SDL_GPUTexture*& out_src, SDL_GPUTexture*& out_dst)
{
    const bool use_msaa_dst = msaa_target != nullptr && msaa_dst != nullptr &&
                              static_cast<bool>(ActiveGpu().psx_msaa_blend_pipe);
    PrepareSingleDstMsaa(cmd, target, msaa_target, tw, th, use_msaa_dst, copy_rect, msaa_dirty_rect,
                         msaa_needs_resolve);
    out_src = use_msaa_dst ? msaa_target : target;
    out_dst = use_msaa_dst ? msaa_dst : dst_tex;
}

BatchDstCopyPlan PrepareBatchDstCopies(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide,
                                       const SDL_Rect& dst_box)
{
    BatchDstCopyPlan plan{};
    GpuContext& gpu = ActiveGpu();
    if (!needs_dst)
    {
        return plan;
    }
    if (HasDisplayTarget() && EnsureDstNx())
    {
        const unsigned rs = ActiveRenderScale();
        plan.nx_rect = ScaleRect(dst_box, rs);
        PlanSingleDstCopy(cmd, gpu.display_nx.Get(), gpu.dst_nx.Get(), gpu.msaa_target.Get(),
                          gpu.msaa_dst.Get(), static_cast<unsigned>(kVramWidth) * rs,
                          static_cast<unsigned>(kVramHeight) * rs, plan.nx_rect,
                          gpu.msaa_dirty_rect, gpu.msaa_needs_resolve, plan.nx_src, plan.nx_dst);
    }
    if (draw_wide && EnsureWideDst())
    {
        plan.wide_rect = ScaleRect(ClampToWide(gpu.wide_pending_box), gpu.wide_target_scale);
        PlanSingleDstCopy(cmd, gpu.wide_target.Get(), gpu.wide_dst.Get(),
                          gpu.wide_msaa_target.Get(), gpu.wide_msaa_dst.Get(), gpu.wide_target_w,
                          gpu.wide_target_h, plan.wide_rect, gpu.wide_msaa_dirty_rect,
                          gpu.wide_msaa_needs_resolve, plan.wide_src, plan.wide_dst);
    }
    return plan;
}

bool UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide)
{
    StagedBatchSlices staged{};
    if (!StageBatchSlices(staged))
    {
        return false;
    }
    GpuContext& gpu = ActiveGpu();
    const bool sync_vram_tex =
        gpu.batch_has_texture && RectsIntersect(gpu.vram_dirty, gpu.batch_sample_box);
    const SDL_Rect dst_box = ClampToVram(gpu.pending_box);
    SDL_Rect copy_1x = sync_vram_tex ? gpu.vram_dirty : SDL_Rect{0, 0, 0, 0};
    if (needs_dst)
    {
        copy_1x = UnionRect(copy_1x, dst_box);
    }
    const BatchDstCopyPlan plan = PrepareBatchDstCopies(cmd, needs_dst, draw_wide, dst_box);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{gpu.vtx_transfer.Get(), staged.xfer_off};
    const SDL_GPUBufferRegion vdst{gpu.vbuf.Get(), gpu.batch_vbuf_offset, staged.vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, staged.vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.vtx_transfer.Get(),
                                             staged.xfer_off + staged.vtx_aligned};
    const SDL_GPUBufferRegion idst{gpu.ibuf.Get(), gpu.batch_ibuf_offset, staged.idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, staged.ibuf_cycle);
    CopyTextureRegion(copy, gpu.vram_1x.Get(), gpu.vram_sample.Get(), copy_1x);
    if (sync_vram_tex)
    {
        gpu.vram_dirty = {0, 0, 0, 0};
    }
    if (plan.nx_src != nullptr)
    {
        CopyTextureRegion(copy, plan.nx_src, plan.nx_dst, plan.nx_rect);
    }
    if (plan.wide_src != nullptr)
    {
        CopyTextureRegion(copy, plan.wide_src, plan.wide_dst, plan.wide_rect);
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

bool StageMotionVertexSlice(Uint32& out_xfer_off, Uint32& out_vbuf_off, Uint32& out_bytes,
                            bool& out_vbuf_cycle)
{
    GpuContext& gpu = ActiveGpu();
    out_bytes = static_cast<Uint32>(gpu.motion.vertices.size() * sizeof(GpuVertex));
    bool xfer_cycle = true;
    AllocGpuRingSlot(out_bytes, kVtxTransferRingBytes, gpu.vtx_transfer_used,
                     gpu.vtx_transfer_cycle, out_xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out_xfer_off, gpu.motion.vertices.data(), out_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.device.get(), gpu.vtx_transfer.Get());
    AllocGpuRingSlot(out_bytes, kVbufRingBytes, gpu.vbuf_used, gpu.vbuf_cycle, out_vbuf_off,
                     out_vbuf_cycle);
    return true;
}

// The canonical passes have already consumed the original geometry. Sub-allocate just the vertex
// slice for this extra pass and reuse the indices, texture samples and ordering of the batch.
void UploadFieldMidpointPass(SDL_GPUCommandBuffer* cmd, Uint32 xfer_off, Uint32 vbuf_off,
                             Uint32 bytes, bool vbuf_cycle, bool needs_dst, int extra,
                             const SDL_Rect& clip, int units_per_pixel)
{
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion;
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    SDL_Rect dst_rect{};
    if (needs_dst)
    {
        dst_rect = ScaleRect(VerticesBoundsInClip(motion.vertices.data(), motion.vertices.size(),
                                                  extra, clip, units_per_pixel),
                             motion.scale);
        PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                          motion.msaa_dst.Get(), motion.width * motion.scale,
                          static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                          motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{gpu.vbuf.Get(), vbuf_off, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, vbuf_cycle);
    if (dst_src != nullptr)
    {
        CopyTextureRegion(copy, dst_src, dst_copy, dst_rect);
    }
    SDL_EndGPUCopyPass(copy);
}

void DispatchLightMask(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units)
{
    const auto& gpu = ActiveGpu();
    const auto& mask = PostPass(slot);
    auto* pipe = PostPass(PostSlot::LightMask).pipe.Get();
    if (!mask.target || !pipe || !IsMainDisplayScissor(gpu.scissor) ||
        !std::cmp_equal(mask.target_w, WideLogicalWidth()))
    {
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    DrawBatchToTarget(cmd, {.target = mask.target.Get(),
                            .vbuf_offset = offset,
                            .ibuf_offset = gpu.batch_ibuf_offset,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = BatchWideClip(extra),
                            .light_mask = pipe,
                            .units_per_pixel = units});
}

void DrawFieldMidpoint(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_upscaled)
{
    constexpr int kHalfPixelUnits = 2;
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion;
    Uint32 xfer_off = 0U;
    Uint32 vbuf_off = 0U;
    Uint32 bytes = 0U;
    bool vbuf_cycle = true;
    if (!StageMotionVertexSlice(xfer_off, vbuf_off, bytes, vbuf_cycle))
    {
        motion.rendering = false;
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    const auto clip = BatchWideClip(extra);
    UploadFieldMidpointPass(cmd, xfer_off, vbuf_off, bytes, vbuf_cycle, needs_dst, extra, clip,
                            kHalfPixelUnits);
    DrawBatchToTarget(cmd, {.target = motion.target.Get(),
                            .dst_tex = motion.dst.Get(),
                            .msaa_target = motion.msaa_target.Get(),
                            .msaa_dst_tex = motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &motion.msaa_needs_resolve,
                            .vbuf_offset = vbuf_off,
                            .ibuf_offset = gpu.batch_ibuf_offset,
                            .scale = motion.scale,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = clip,
                            .use_upscaled = draw_upscaled,
                            .canonical = !HasDisplayTarget() && extra == 0,
                            .needs_dst = needs_dst,
                            .units_per_pixel = kHalfPixelUnits});
    if (gpu.scene_layer != psx::SceneLayer::Inactive)
    {
        DispatchLightMask(cmd, PostSlot::LightMidpoint, vbuf_off, kHalfPixelUnits);
    }
}

bool HasEmptyScissor()
{
    return ActiveGpu().scissor.w <= 0 || ActiveGpu().scissor.h <= 0;
}

}

psx::PrimitiveOwner ResolvePrimitiveOwner(const GpuPacketWord* packets)
{
    const auto& gpu = ActiveGpu();
    const bool track =
        gpu.motion.tracking || TraceGeometry() || gpu.scene_layer == psx::SceneLayer::World;
    return track && packets ? psx::FindPrimitiveOwner(packets) : psx::PrimitiveOwner{};
}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace frontend::gpu_detail;

    void Draw_Reset(void)
    {
        Draw_FlushBuffer();
        frontend::ResetFieldMotion();
        ActiveGpu().scene_layer = psx::SceneLayer::Inactive;
        ActiveGpu().light_pages = {};
        ActiveGpu().cur_tpage = 0;
        ActiveGpu().cur_twin = kDefaultTwin;
        ActiveGpu().tex_flip_x = false;
        ActiveGpu().tex_flip_y = false;
        ActiveGpu().dither_flag = false;
        ActiveGpu().set_mask = false;
        ActiveGpu().check_mask = false;
    }

    void Draw_DisplayEnable(unsigned int on)
    {
        ActiveGpu().disp_on = on != 0;
        if (ActiveGpu().disp_on)
        {
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayArea(unsigned int x, unsigned int y)
    {
        ActiveGpu().motion.tracking = false;
        ActiveGpu().motion.rendering = false;
        if (std::cmp_not_equal(ActiveGpu().disp_x, x) || std::cmp_not_equal(ActiveGpu().disp_y, y))
        {
            auto& gpu = ActiveGpu();
            if (gpu.movie && gpu.display_rgb24 && gpu.disp_on && !gpu.movie_start)
            {
                gpu.movie_start = frontend::CurrentVideoTick();
            }
            ActiveGpu().disp_x = static_cast<int>(x);
            ActiveGpu().disp_y = static_cast<int>(y);
            ActiveGpu().rgb24_dirty = true;
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end)
    {
        ActiveGpu().SetHorizontalRange(start, end);
        ApplyDisplayPendingChanges();
    }

    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end)
    {
        if (end > start)
        {
            ActiveGpu().disp_v_lines = static_cast<int>(end - start);
        }
    }

    void Draw_SetDisplayMode(const psx::VideoDisplayMode* mode)
    {
        const bool prev_rgb24 = ActiveGpu().display_rgb24;
        const int prev_w = ActiveGpu().disp_w;
        const int prev_h = ActiveGpu().disp_h;
        ActiveGpu().SetDisplayMode(*mode);
        ActiveGpu().display_pal = mode->pal != 0;
        if (prev_rgb24 != ActiveGpu().display_rgb24 || prev_w != ActiveGpu().disp_w ||
            prev_h != ActiveGpu().disp_h)
        {
            ActiveGpu().rgb24_dirty = true;
        }
        HandleRgb24ModeTransition(prev_rgb24);
        ApplyDisplayPendingChanges();
        const double fps = mode->pal != 0 ? kPalFps : kNtscFps;
        if (fps != ActiveGpu().target_fps)
        {
            UpdateTargetFramerate(fps);
        }
    }

    void Draw_SetTexpageMode(const psx::VideoTexpageMode* p)
    {
        ActiveGpu().SetTexpageMode(*p);
    }

    void Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                               unsigned int off_y)
    {
        ActiveGpu().SetTextureWindow(mask_x, mask_y, off_x, off_y);
    }

    void Draw_SetAreaStart(int x, int y)
    {
        ActiveGpu().area_start_x = x;
        ActiveGpu().area_start_y = y;
        UpdateScissor();
    }

    void Draw_SetAreaEnd(int x, int y)
    {
        ActiveGpu().area_end_x = x;
        ActiveGpu().area_end_y = y;
        UpdateScissor();
    }

    void Draw_SetOffset(int x, int y)
    {
        const int next_x = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        const int next_y = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
        if (next_x != ActiveGpu().draw_offset_x || next_y != ActiveGpu().draw_offset_y)
        {
            Draw_FlushBuffer();
            ActiveGpu().draw_offset_x = next_x;
            ActiveGpu().draw_offset_y = next_y;
        }
    }

    int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width)
    {
        if (source_width == 0 || target_width == 0)
        {
            return -1;
        }
        if (ActiveGpu().grid_src_w != source_width || ActiveGpu().grid_dst_w != target_width)
        {
            Draw_FlushBuffer();
            ActiveGpu().grid_src_w = source_width;
            ActiveGpu().grid_dst_w = target_width;
        }
        return 0;
    }

    void Draw_SetMask(int set_mask, int check_mask)
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != ActiveGpu().set_mask || next_check != ActiveGpu().check_mask)
        {
            Draw_FlushBuffer();
            ActiveGpu().set_mask = next_set;
            ActiveGpu().check_mask = next_check;
        }
    }

    void Draw_ResetBuffer(void)
    {
        frontend::GpuContext& gpu = ActiveGpu();
        gpu.motion.vertices.clear();
        gpu.batch_runs.clear();
        gpu.vertex_count = 0;
        gpu.index_count = 0;
        gpu.batch_has_texture = false;
        gpu.batch_has_semitrans = false;
        gpu.batch_needs_dst = false;
        gpu.pending_box = {0, 0, 0, 0};
        gpu.wide_pending_box = {0, 0, 0, 0};
        gpu.batch_sample_box = {0, 0, 0, 0};
        gpu.pending_tiles.fill(0ULL);
        gpu.wide_pending_tiles.fill(0ULL);
    }

    int Draw_PushPrim(const GpuPacketWord* packets, int max_len)
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
        auto& motion = ActiveGpu().motion;
        motion.sources = {};
        motion.owner_part = 0;
        const auto code = static_cast<std::uint8_t>((packets[0] >> kTopByteShift) & kByteMask);
        if ((code & kPrimLineFlag) == 0 && (code & kPrimTriangle) != 0)
        {
            return PushPolygon(packets, max_len, code);
        }
        if ((code & kPrimTypeMask) == kPrimLineFlag)
        {
            return PushLine(packets, max_len, code);
        }
        if ((code & kPrimTypeMask) == kPrimTileFlag)
        {
            return PushTile(packets, max_len, code);
        }
        return 1;
    }

    void DispatchScaledFlushTarget(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_upscaled)
    {
        frontend::GpuContext& gpu = ActiveGpu();
        if (!HasDisplayTarget() || (needs_dst && !gpu.dst_nx))
        {
            return;
        }
        DrawBatchToTarget(cmd, {.target = gpu.display_nx.Get(),
                                .dst_tex = needs_dst ? gpu.dst_nx.Get() : gpu.vram_sample.Get(),
                                .msaa_target = gpu.msaa_target.Get(),
                                .msaa_dst_tex = needs_dst ? gpu.msaa_dst.Get() : nullptr,
                                .msaa_dirty_rect = &gpu.msaa_dirty_rect,
                                .msaa_needs_resolve = &gpu.msaa_needs_resolve,
                                .vbuf_offset = gpu.batch_vbuf_offset,
                                .ibuf_offset = gpu.batch_ibuf_offset,
                                .scale = ActiveRenderScale(),
                                .offset_x_extra = 0,
                                .target_w = kVramWidth,
                                .target_h = kVramHeight,
                                .scissor_1x = gpu.scissor,
                                .use_upscaled = draw_upscaled,
                                .canonical = false,
                                .needs_dst = needs_dst});
    }

    void DispatchWideFlushTarget(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide,
                                 bool draw_upscaled)
    {
        frontend::GpuContext& gpu = ActiveGpu();
        if (!draw_wide || (needs_dst && !gpu.wide_dst))
        {
            return;
        }
        const int extra = psx::WidescreenHostExtraCols();
        DrawBatchToTarget(cmd, {.target = gpu.wide_target.Get(),
                                .dst_tex = needs_dst ? gpu.wide_dst.Get() : gpu.vram_sample.Get(),
                                .msaa_target = gpu.wide_msaa_target.Get(),
                                .msaa_dst_tex = needs_dst ? gpu.wide_msaa_dst.Get() : nullptr,
                                .msaa_dirty_rect = &gpu.wide_msaa_dirty_rect,
                                .msaa_needs_resolve = &gpu.wide_msaa_needs_resolve,
                                .vbuf_offset = gpu.batch_vbuf_offset,
                                .ibuf_offset = gpu.batch_ibuf_offset,
                                .scale = gpu.wide_target_scale,
                                .offset_x_extra = extra,
                                .target_w = WideLogicalWidth(),
                                .target_h = kWideBaseHeight,
                                .scissor_1x = BatchWideClip(extra),
                                .use_upscaled = draw_upscaled,
                                .canonical = false,
                                .needs_dst = needs_dst});
    }

    void DispatchFlushTargets(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide,
                              bool draw_upscaled)
    {
        frontend::GpuContext& gpu = ActiveGpu();
        DrawBatchToTarget(cmd, {.target = gpu.vram_1x.Get(),
                                .dst_tex = gpu.vram_sample.Get(),
                                .vbuf_offset = gpu.batch_vbuf_offset,
                                .ibuf_offset = gpu.batch_ibuf_offset,
                                .scale = 1U,
                                .offset_x_extra = 0,
                                .target_w = kVramWidth,
                                .target_h = kVramHeight,
                                .scissor_1x = gpu.scissor,
                                .use_upscaled = false,
                                .canonical = true,
                                .needs_dst = needs_dst});
        DispatchScaledFlushTarget(cmd, needs_dst, draw_upscaled);
        DispatchWideFlushTarget(cmd, needs_dst, draw_wide, draw_upscaled);
        if (gpu.scene_layer != psx::SceneLayer::Inactive)
        {
            DispatchLightMask(cmd, PostSlot::LightMask, gpu.batch_vbuf_offset, 1.0F);
        }
    }

    bool ShouldDrawUpscaledBatch(bool draw_wide) noexcept
    {
        const bool has_hi_target = (HasDisplayTarget() && ActiveRenderScale() > 1U) || draw_wide;
        return ActiveGpu().texture_scale > 1 && ActiveGpu().batch_has_texture && has_hi_target;
    }

    void Draw_FlushBuffer(void)
    {
        if (ActiveGpu().vertex_count == 0 || ActiveGpu().index_count == 0)
        {
            return;
        }
        if (HasEmptyScissor())
        {
            Draw_ResetBuffer();
            return;
        }
        BOF3_ZONE_SCOPED_N("GPU::FlushBatch");
        if (!ActiveGpu().device && !InitPlatform())
        {
            Draw_ResetBuffer();
            return;
        }
        const bool draw_wide = psx::WidescreenHostExtraCols() > 0 && !ActiveGpu().display_rgb24 &&
                               IsMainDisplayScissor(ActiveGpu().scissor) && EnsureWideTarget();
        const bool draw_upscaled = ShouldDrawUpscaledBatch(draw_wide);
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        const bool needs_dst = ActiveGpu().batch_needs_dst;
        if (cmd == nullptr || !UploadBatchGeometry(cmd, needs_dst, draw_wide))
        {
            return;
        }
        if (draw_upscaled)
        {
            PrepareBatchTexScaleRuns(cmd);
        }

        DispatchFlushTargets(cmd, needs_dst, draw_wide, draw_upscaled);
        if (ActiveGpu().motion.rendering)
        {
            DrawFieldMidpoint(cmd, needs_dst, draw_upscaled);
        }
        ++ActiveGpu().frame_batches;
        ActiveGpu().frame_triangles +=
            static_cast<std::uint32_t>(ActiveGpu().index_count / kTriIndices);
        const SDL_Rect dirty_box = ClampToVram(ActiveGpu().pending_box);
        MarkShadowTilesInvalid(dirty_box);
        MarkVramDirty(dirty_box);
        Draw_ResetBuffer();
    }
}
// NOLINTEND(readability-identifier-naming)
