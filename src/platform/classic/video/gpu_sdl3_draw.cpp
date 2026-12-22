#include "console/gpu/video.h"

#include "base/bits.h"
#include "base/math.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace platform::gfx::detail
{
namespace
{
void DrawBatchToVRAM(SDL_GPUCommandBuffer* cmd)
{
    constexpr float kHalfPixel = 0.5F;
    const SDL_GPUViewport viewport{
        .x = 0.0F,
        .y = 0.0F,
        .w = static_cast<float>(kVRAMWidth),
        .h = static_cast<float>(kVRAMHeight),
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = ActiveGPU().vram_1x.Get();
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, ActiveGPU().psx_pipe.Get());
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &ActiveGPU().scissor);

    const SDL_GPUBufferBinding vb{ActiveGPU().vbuf.Get(), ActiveGPU().batch_vbuf_offset};
    const SDL_GPUBufferBinding ib{ActiveGPU().ibuf.Get(), ActiveGPU().batch_ibuf_offset};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);

    const VertexUbo vubo{
        .draw_offset_x = static_cast<float>(ActiveGPU().draw_offset_x),
        .draw_offset_y = static_cast<float>(ActiveGPU().draw_offset_y),
        .half_pixel_x = kHalfPixel,
        .half_pixel_y = kHalfPixel,
        .target_width = static_cast<float>(kVRAMWidth),
        .target_height = static_cast<float>(kVRAMHeight),
        .poly_shift_x = kHalfPixel,
        .poly_shift_y = kHalfPixel,
    };
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));

    const std::array<SDL_GPUTextureSamplerBinding, 2> samplers = {{
        {ActiveGPU().vram_sample.Get(), ActiveGPU().sampler.Get()},
        {ActiveGPU().vram_sample.Get(), ActiveGPU().sampler.Get()},
    }};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));

    const FragUbo fubo{
        .set_mask = ActiveGPU().set_mask ? 1U : 0U,
        .check_mask = ActiveGPU().check_mask ? 1U : 0U,
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(ActiveGPU().index_count), 1, 0, 0, 0);
    SDL_EndGPURenderPass(pass);
}

bool OverlapsPendingTilesWrappedX(const VRAMTileMask& tiles, const SDL_Rect& rect) noexcept
{
    if (OverlapsTileBits(tiles, rect))
    {
        return true;
    }
    if (rect.x + rect.w > kVRAMWidth)
    {
        return OverlapsTileBits(tiles, {0, rect.y, rect.x + rect.w - kVRAMWidth, rect.h});
    }
    return false;
}

void MarkTileBitsWrappedX(VRAMTileMask& tiles, const SDL_Rect& rect) noexcept
{
    MarkTileBits(tiles, rect);
    if (rect.x + rect.w > kVRAMWidth)
    {
        MarkTileBits(tiles, {0, rect.y, rect.x + rect.w - kVRAMWidth, rect.h});
    }
}

void ComputeSampleRects(std::uint16_t tpage, std::uint16_t clut, SDL_Rect& page_out,
                        SDL_Rect& pal_out, bool& has_pal) noexcept
{
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kPageXMask = 15U;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;

    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & 3U), 2);
    page_out = {static_cast<int>(tpage & kPageXMask) * kPageUnitW,
                static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    has_pal = bpp < 2;
    if (has_pal)
    {
        pal_out = {static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                   static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                   bpp != 0 ? kClut8Colors : kClut4Colors, 1};
    }
}

bool PrimSamplesPendingTiles(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    if (ActiveGPU().pending_box.w <= 0 || ActiveGPU().pending_box.h <= 0)
    {
        return false;
    }
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    if (OverlapsPendingTilesWrappedX(ActiveGPU().pending_tiles, page))
    {
        return true;
    }
    return has_pal && OverlapsPendingTilesWrappedX(ActiveGPU().pending_tiles, pal);
}

void RecordSampledRegion(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    VRAMTileMask& sample_tiles = ActiveGPU().batch_sample_tiles;
    MarkTileBitsWrappedX(sample_tiles, page);
    if (has_pal)
    {
        MarkTileBitsWrappedX(sample_tiles, pal);
    }
}

SDL_Rect VerticesBoundsInClip(const GPUVertex* verts, std::size_t count, int offset_x_extra,
                              const SDL_Rect& clip)
{
    int min_x = verts[0].x + ActiveGPU().draw_offset_x + offset_x_extra;
    int max_x = min_x;
    int min_y = verts[0].y + ActiveGPU().draw_offset_y;
    int max_y = min_y;
    for (std::size_t i = 1; i < count; ++i)
    {
        const int vx = verts[i].x + ActiveGPU().draw_offset_x + offset_x_extra;
        const int vy = verts[i].y + ActiveGPU().draw_offset_y;
        min_x = std::min(min_x, vx);
        max_x = std::max(max_x, vx);
        min_y = std::min(min_y, vy);
        max_y = std::max(max_y, vy);
    }
    const SDL_Rect raw{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    if (!SDL_GetRectIntersection(&raw, &clip, &clipped))
    {
        return {0, 0, 0, 0};
    }
    return clipped;
}

SDL_Rect VerticesBounds(const GPUVertex* verts, std::size_t count)
{
    return VerticesBoundsInClip(verts, count, 0, ActiveGPU().scissor);
}

void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                    const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices)
{
    GPUContext& gpu = ActiveGPU();
    const bool overflow = gpu.vertex_count + need_verts > kMaxVertices ||
                          gpu.index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && PrimSamplesPendingTiles(tpage, clut);
    const bool blend_hazard =
        (is_semi || gpu.check_mask) && OverlapsTileBits(gpu.pending_tiles, box);
    if (overflow || tex_hazard || blend_hazard)
    {
        Classic_Draw_FlushBuffer();
    }
}

void AppendVertices(const GPUVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, const SDL_Rect& box,
                    std::uint16_t tpage = 0U, std::uint16_t clut = 0U)
{
    GPUContext& gpu = ActiveGPU();
    const auto base = static_cast<std::uint16_t>(gpu.vertex_count);
    std::memcpy(&gpu.vertices[gpu.vertex_count], verts, n_verts * sizeof(GPUVertex));
    std::uint16_t* dst_idx = &gpu.indices[gpu.index_count];
    for (std::size_t i = 0; i < n_idx; ++i)
    {
        dst_idx[i] = static_cast<std::uint16_t>(base + idx[i]);
    }
    gpu.vertex_count += n_verts;
    gpu.index_count += n_idx;
    gpu.batch_has_texture = gpu.batch_has_texture || is_textured;
    gpu.batch_has_semitrans = gpu.batch_has_semitrans || is_semi;
    gpu.pending_box = UnionRect(gpu.pending_box, box);
    MarkTileBits(gpu.pending_tiles, box);
    if (is_textured)
    {
        RecordSampledRegion(tpage, clut);
    }
}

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

void UnwrapAxisUv(std::array<GPUVertex, kQuadVertices>& verts, std::size_t n_verts,
                  std::int16_t GPUVertex::* uv_member, std::int16_t GPUVertex::* pos_member,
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
    const std::uint16_t packed_tpage = PackPolygonTpage(flags, tpage);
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

bool ValidTriangleSpan(const GPUVertex& a, const GPUVertex& b, const GPUVertex& c)
{
    const int dx = std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x});
    const int dy = std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y});
    return dx < kVRAMWidth && dy < kVRAMHeight;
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
    const int at = ParsePolygonVertices(packets, max_len, flags, n_verts, verts, clut, tpage);
    FinalizePolygonAttributes(verts, n_verts, flags, clut, tpage);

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
    if (n_idx == 0U)
    {
        return at;
    }
    const SDL_Rect box = VerticesBounds(verts.data(), n_verts);
    if (box.w <= 0 || box.h <= 0)
    {
        return at;
    }
    FlushForHazard(flags.textured, flags.semi, tpage, clut, box, n_verts, n_idx);
    AppendVertices(verts.data(), n_verts, indices.data(), n_idx, flags.textured, flags.semi, box,
                   tpage, clut);
    return at;
}

void EmitLineQuad(int x0, int y0, int x1, int y1, std::uint32_t color, std::uint16_t lt,
                  bool is_semi)
{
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
        SetVertexColor(v, color, true, is_semi);
        v.tpage = lt;
        v.twin = ActiveGPU().cur_twin;
    }
    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    if (box.w <= 0 || box.h <= 0)
    {
        return;
    }
    if (ActiveGPU().vertex_count + kQuadVertices > kMaxVertices ||
        ActiveGPU().index_count + kQuadIndices > kMaxIndices)
    {
        Classic_Draw_FlushBuffer();
    }
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 0, 2, 3};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), false, is_semi, box);
}

std::uint32_t LerpLineColor(std::uint32_t c0, std::uint32_t c1, int step, int steps)
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const auto interp = [step, steps](std::uint32_t a, std::uint32_t b) -> std::uint32_t
    {
        const auto da = static_cast<std::int64_t>(b) - static_cast<std::int64_t>(a);
        const std::int64_t inc = (da * kDdaOne) / steps;
        const std::int64_t val = (static_cast<std::int64_t>(a) * kDdaOne) + kDdaHalf + (inc * step);
        return static_cast<std::uint32_t>(
            core::Clamp<std::int64_t>(val >> kDdaShift, 0, kChannel8Max));
    };
    const std::uint32_t r = interp(c0 & kByteMask, c1 & kByteMask);
    const std::uint32_t g = interp((c0 >> kShiftG) & kByteMask, (c1 >> kShiftG) & kByteMask);
    const std::uint32_t b = interp((c0 >> kShiftB) & kByteMask, (c1 >> kShiftB) & kByteMask);
    return r | (g << kShiftG) | (b << kShiftB);
}

void EmitFlatLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t color,
                     std::uint16_t lt, bool is_semi)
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
                     std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, color, lt,
                     is_semi);
        run_x0 = run_x1 = px;
        run_y0 = run_y1 = py;
    }
    EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1), std::max(run_x0, run_x1) + 1,
                 std::max(run_y0, run_y1) + 1, color, lt, is_semi);
}

void EmitGouraudLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t c0,
                        std::uint32_t c1, std::uint16_t lt, bool is_semi)
{
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const std::int64_t step_x = (static_cast<std::int64_t>(dx) * kDdaOne) / steps;
    const std::int64_t step_y = (static_cast<std::int64_t>(dy) * kDdaOne) / steps;
    std::int64_t cx = (static_cast<std::int64_t>(x0) * kDdaOne) + kDdaHalf - (dx < 0 ? 1 : 0);
    std::int64_t cy = (static_cast<std::int64_t>(y0) * kDdaOne) + kDdaHalf - (dy < 0 ? 1 : 0);
    for (int i = 0; i <= steps; ++i)
    {
        const int px = static_cast<int>(cx >> kDdaShift);
        const int py = static_cast<int>(cy >> kDdaShift);
        EmitLineQuad(px, py, px + 1, py + 1, LerpLineColor(c0, c1, i, steps), lt, is_semi);
        cx += step_x;
        cy += step_y;
    }
}

void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                     std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = static_cast<int>(x1) - static_cast<int>(x0);
    const int dy = static_cast<int>(y1) - static_cast<int>(y0);
    if (std::abs(dx) >= kVRAMWidth || std::abs(dy) >= kVRAMHeight)
    {
        return;
    }
    const int min_x = std::min(static_cast<int>(x0), static_cast<int>(x1));
    const int min_y = std::min(static_cast<int>(y0), static_cast<int>(y1));
    const int max_x = std::max(static_cast<int>(x0), static_cast<int>(x1));
    const int max_y = std::max(static_cast<int>(y0), static_cast<int>(y1));
    const SDL_Rect raw{min_x + ActiveGPU().draw_offset_x, min_y + ActiveGPU().draw_offset_y,
                       max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect seg_box{0, 0, 0, 0};
    if (!SDL_GetRectIntersection(&raw, &ActiveGPU().scissor, &seg_box))
    {
        return;
    }
    FlushForHazard(false, is_semi, ActiveGPU().cur_tpage, 0, seg_box, kQuadVertices, kQuadIndices);

    auto lt = static_cast<std::uint16_t>((ActiveGPU().cur_tpage & kTpageMask) | kTpageNoTextureBit |
                                         kTpageCanDitherBit);
    if (ActiveGPU().dither_flag)
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    if (steps == 0)
    {
        EmitLineQuad(x0, y0, x0 + 1, y0 + 1, c0, lt, is_semi);
        return;
    }
    constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
    if ((c0 & kRgbMask) == (c1 & kRgbMask))
    {
        EmitFlatLineDda(x0, y0, dx, dy, steps, c0, lt, is_semi);
        return;
    }
    EmitGouraudLineDda(x0, y0, dx, dy, steps, c0, c1, lt, is_semi);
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

std::array<GPUVertex, kQuadVertices> BuildTileQuad(const GPUContext& gpu,
                                                   const TileSpec& tile) noexcept
{
    const int u0 = gpu.tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = gpu.tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = gpu.tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = gpu.tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);
    const std::uint16_t tpage =
        tile.textured
            ? static_cast<std::uint16_t>(gpu.cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);

    GPUVertex tmpl{};
    tmpl.clut = tile.clut;
    tmpl.tpage = tpage;
    tmpl.twin = gpu.cur_twin;
    tmpl.u_min = static_cast<std::int16_t>(gpu.tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    tmpl.v_min = static_cast<std::int16_t>(gpu.tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    tmpl.u_max = static_cast<std::int16_t>(gpu.tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    tmpl.v_max = static_cast<std::int16_t>(gpu.tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));
    SetVertexColor(tmpl, tile.color_word, tile.shade, tile.semi);

    const auto x0 = static_cast<std::int16_t>(tile.x);
    const auto x1 = static_cast<std::int16_t>(tile.x + tile.w);
    const auto y0 = static_cast<std::int16_t>(tile.y);
    const auto y1 = static_cast<std::int16_t>(tile.y + tile.h);
    const auto su0 = static_cast<std::int16_t>(u0);
    const auto su1 = static_cast<std::int16_t>(u1);
    const auto sv0 = static_cast<std::int16_t>(v0);
    const auto sv1 = static_cast<std::int16_t>(v1);

    std::array<GPUVertex, kQuadVertices> q = {tmpl, tmpl, tmpl, tmpl};
    constexpr std::size_t kV3 = 3U;
    q[0].x = x0;
    q[0].y = y0;
    q[0].u = su0;
    q[0].v = sv0;
    q[1].x = x1;
    q[1].y = y0;
    q[1].u = su1;
    q[1].v = sv0;
    q[2].x = x0;
    q[2].y = y1;
    q[2].u = su0;
    q[2].v = sv1;
    q[kV3].x = x1;
    q[kV3].y = y1;
    q[kV3].u = su1;
    q[kV3].v = sv1;
    return q;
}

void EmitTileQuad(const TileSpec& tile)
{
    GPUContext& gpu = ActiveGPU();
    const std::array<GPUVertex, kQuadVertices> q = BuildTileQuad(gpu, tile);
    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    if (box.w <= 0 || box.h <= 0)
    {
        return;
    }
    FlushForHazard(tile.textured, tile.semi, gpu.cur_tpage, tile.clut, box, kQuadVertices,
                   kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 2, 1, 3};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi, box,
                   gpu.cur_tpage, tile.clut);
}

int PushTile(const GPUPacketWord* packets, int max_len, std::uint8_t code)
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
    const int width = ActiveGPU().area_end_x - ActiveGPU().area_start_x + 1;
    const int height = ActiveGPU().area_end_y - ActiveGPU().area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVRAM({ActiveGPU().area_start_x, ActiveGPU().area_start_y, width, height});
    if (next.x == ActiveGPU().scissor.x && next.y == ActiveGPU().scissor.y &&
        next.w == ActiveGPU().scissor.w && next.h == ActiveGPU().scissor.h)
    {
        return;
    }
    if (!ActiveGPU().device && !Classic_InitPlatform())
    {
        return;
    }
    Classic_Draw_FlushBuffer();
    ActiveGPU().scissor = next;
}

bool CopyBatchToTransfer(GPUContext& gpu, Uint32 vtx_bytes, Uint32 idx_bytes, Uint32 vtx_aligned,
                         Uint32& xfer_off)
{
    SDL_GPUDevice* dev = gpu.device.get();
    bool xfer_cycle = true;
    AllocGPURingSlot(vtx_aligned + idx_bytes, kVtxTransferRingBytes, gpu.vtx_transfer_used,
                     gpu.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + xfer_off, gpu.vertices.data(), vtx_bytes);
    std::memcpy(mapped + xfer_off + vtx_aligned, gpu.indices.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(dev, gpu.vtx_transfer.Get());
    return true;
}

bool UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst)
{
    GPUContext& gpu = ActiveGPU();
    const auto vtx_bytes = static_cast<Uint32>(gpu.vertex_count * sizeof(GPUVertex));
    const auto idx_bytes = static_cast<Uint32>(gpu.index_count * sizeof(std::uint16_t));
    const Uint32 vtx_aligned = AlignRingBytes(vtx_bytes);
    Uint32 xfer_off = 0U;
    if (!CopyBatchToTransfer(gpu, vtx_bytes, idx_bytes, vtx_aligned, xfer_off))
    {
        return false;
    }

    bool vbuf_cycle = true;
    AllocGPURingSlot(vtx_bytes, kVbufRingBytes, gpu.vbuf_used, gpu.vbuf_cycle,
                     gpu.batch_vbuf_offset, vbuf_cycle);
    bool ibuf_cycle = true;
    AllocGPURingSlot(idx_bytes, kIbufRingBytes, gpu.ibuf_used, gpu.ibuf_cycle,
                     gpu.batch_ibuf_offset, ibuf_cycle);

    const bool sync_vram_tex =
        gpu.batch_has_texture && TilesOverlap(gpu.vram_dirty_tiles, gpu.batch_sample_tiles);
    SDL_Rect copy_1x = sync_vram_tex ? gpu.vram_dirty : SDL_Rect{0, 0, 0, 0};
    if (needs_dst)
    {
        copy_1x = UnionRect(copy_1x, ClampToVRAM(gpu.pending_box));
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion vdst{gpu.vbuf.Get(), gpu.batch_vbuf_offset, vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.vtx_transfer.Get(), xfer_off + vtx_aligned};
    const SDL_GPUBufferRegion idst{gpu.ibuf.Get(), gpu.batch_ibuf_offset, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
    CopyTextureRegion(copy, gpu.vram_1x.Get(), gpu.vram_sample.Get(), copy_1x);
    if (sync_vram_tex)
    {
        gpu.vram_dirty = {0, 0, 0, 0};
        gpu.vram_dirty_tiles.fill(0ULL);
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

bool HasEmptyScissor()
{
    return ActiveGPU().scissor.w <= 0 || ActiveGPU().scissor.h <= 0;
}

}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace platform::gfx::detail;

    void Classic_Draw_Reset(void)
    {
        Classic_Draw_FlushBuffer();
        ActiveGPU().cur_tpage = 0;
        ActiveGPU().cur_twin = kDefaultTwin;
        ActiveGPU().tex_flip_x = false;
        ActiveGPU().tex_flip_y = false;
        ActiveGPU().dither_flag = false;
        ActiveGPU().set_mask = false;
        ActiveGPU().check_mask = false;
    }

    void Classic_Draw_DisplayEnable(unsigned int on)
    {
        ActiveGPU().disp_on = on != 0;
    }

    void Classic_Draw_DisplayArea(unsigned int x, unsigned int y)
    {
        if (std::cmp_not_equal(ActiveGPU().disp_x, x) || std::cmp_not_equal(ActiveGPU().disp_y, y))
        {
            ActiveGPU().disp_x = static_cast<int>(x);
            ActiveGPU().disp_y = static_cast<int>(y);
            ActiveGPU().rgb24_dirty = true;
        }
    }

    void Classic_Draw_DisplayHorizontalRange(unsigned int start, unsigned int end)
    {
        ActiveGPU().disp_horiz = static_cast<int>(end - start) / kHorizRangeDivisor;
    }

    void Classic_Draw_DisplayVerticalRange(unsigned int start, unsigned int end)
    {
        if (end > start)
        {
            ActiveGPU().disp_v_lines = static_cast<int>(end - start);
        }
    }

    void Classic_Draw_SetDisplayMode(const psx::VideoDisplayMode* mode)
    {
        const bool prev_rgb24 = ActiveGPU().display_rgb24;
        const int prev_w = ActiveGPU().disp_w;
        const int prev_h = ActiveGPU().disp_h;
        ActiveGPU().display_rgb24 = mode->rgb24 != 0;
        ActiveGPU().display_pal = mode->pal != 0;
        constexpr std::array<int, 4> kWidths = {
            static_cast<int>(kDefaultDisplayWidth),
            static_cast<int>(kWidth320),
            static_cast<int>(kWidth512),
            static_cast<int>(kWidth640),
        };
        ActiveGPU().disp_w = mode->horizontal_resolution_384 != 0
                                 ? static_cast<int>(kWidth384)
                                 : kWidths[mode->horizontal_resolution & kTwoBitMask];
        ActiveGPU().disp_h = mode->vertical_resolution != 0
                                 ? static_cast<int>(kHeight480)
                                 : static_cast<int>(kDefaultDisplayHeight);
        if (prev_rgb24 != ActiveGPU().display_rgb24 || prev_w != ActiveGPU().disp_w ||
            prev_h != ActiveGPU().disp_h)
        {
            ActiveGPU().rgb24_dirty = true;
        }
        HandleRgb24ModeTransition(prev_rgb24);
        ActiveGPU().target_fps = mode->pal != 0 ? kPalFps : kNtscFps;
    }

    void Classic_Draw_SetTexpageMode(const psx::VideoTexpageMode* p)
    {
        constexpr unsigned kTexYShift = 4U;
        constexpr unsigned kSemiShift = 5U;
        constexpr unsigned kBppShift = 7U;
        constexpr unsigned kDitherShift = 9U;
        constexpr unsigned kDfeShift = 10U;
        constexpr unsigned kExtraVRAMShift = 11U;
        constexpr std::uint32_t kMask4 = 0xFU;
        constexpr std::uint32_t kMask2 = 0x3U;
        const auto mode = static_cast<std::uint16_t>(
            (p->tex_x & kMask4) | ((p->tex_y & 1U) << kTexYShift) |
            ((p->semi_transparency & kMask2) << kSemiShift) | ((p->bpp & kMask2) << kBppShift) |
            ((p->dither & 1U) << kDitherShift) | ((p->dfe & 1U) << kDfeShift) |
            ((p->tex_y_extra_vram & 1U) << kExtraVRAMShift));
        ActiveGPU().dither_flag = (mode & kTpageDitherFlag) != 0;
        ActiveGPU().cur_tpage = static_cast<std::uint16_t>(mode & kTpageMask);
        ActiveGPU().tex_flip_x = p->tex_flip_x != 0;
        ActiveGPU().tex_flip_y = p->tex_flip_y != 0;
    }

    void Classic_Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                       unsigned int off_y)
    {
        constexpr unsigned kMask5 = 0x1FU;
        constexpr unsigned kStep = 8U;
        const auto mx = static_cast<std::uint8_t>(~((mask_x & kMask5) * kStep));
        const auto my = static_cast<std::uint8_t>(~((mask_y & kMask5) * kStep));
        const auto ox = static_cast<std::uint8_t>(((off_x & mask_x) & kMask5) * kStep);
        const auto oy = static_cast<std::uint8_t>(((off_y & mask_y) & kMask5) * kStep);
        ActiveGPU().cur_twin = static_cast<std::uint32_t>(mx) |
                               (static_cast<std::uint32_t>(my) << kByteShift) |
                               (static_cast<std::uint32_t>(ox) << kHalfWordShift) |
                               (static_cast<std::uint32_t>(oy) << kTopByteShift);
    }

    void Classic_Draw_SetAreaStart(int x, int y)
    {
        ActiveGPU().area_start_x = x;
        ActiveGPU().area_start_y = y;
        UpdateScissor();
    }

    void Classic_Draw_SetAreaEnd(int x, int y)
    {
        ActiveGPU().area_end_x = x;
        ActiveGPU().area_end_y = y;
        UpdateScissor();
    }

    void Classic_Draw_SetOffset(int x, int y)
    {
        const int next_x = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        const int next_y = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
        if (next_x != ActiveGPU().draw_offset_x || next_y != ActiveGPU().draw_offset_y)
        {
            Classic_Draw_FlushBuffer();
            ActiveGPU().draw_offset_x = next_x;
            ActiveGPU().draw_offset_y = next_y;
        }
    }

    void Classic_Draw_SetMask(int set_mask, int check_mask)
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != ActiveGPU().set_mask || next_check != ActiveGPU().check_mask)
        {
            Classic_Draw_FlushBuffer();
            ActiveGPU().set_mask = next_set;
            ActiveGPU().check_mask = next_check;
        }
    }

    void Classic_Draw_ResetBuffer(void)
    {
        platform::GPUContext& gpu = ActiveGPU();
        gpu.vertex_count = 0;
        gpu.index_count = 0;
        gpu.batch_has_texture = false;
        gpu.batch_has_semitrans = false;
        gpu.pending_box = {0, 0, 0, 0};
        gpu.pending_tiles.fill(0ULL);
        gpu.batch_sample_tiles.fill(0ULL);
    }

    int Classic_Draw_PushPrim(const GPUPacketWord* packets, int max_len)
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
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

    void Classic_Draw_FlushBuffer(void)
    {
        if (ActiveGPU().vertex_count == 0 || ActiveGPU().index_count == 0)
        {
            return;
        }
        if (HasEmptyScissor())
        {
            Classic_Draw_ResetBuffer();
            return;
        }
        if (!ActiveGPU().device && !Classic_InitPlatform())
        {
            Classic_Draw_ResetBuffer();
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        const bool needs_dst = ActiveGPU().batch_has_semitrans || ActiveGPU().check_mask;
        if (cmd == nullptr || !UploadBatchGeometry(cmd, needs_dst))
        {
            return;
        }

        DrawBatchToVRAM(cmd);
        const SDL_Rect dirty_box = ClampToVRAM(ActiveGPU().pending_box);
        MarkShadowTilesInvalid(dirty_box);
        MarkVRAMDirty(dirty_box);
        Classic_Draw_ResetBuffer();
    }
}
// NOLINTEND(readability-identifier-naming)
