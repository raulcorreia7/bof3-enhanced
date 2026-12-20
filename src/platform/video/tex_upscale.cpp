#include "platform/video/tex_upscale.h"

#include "base/math.h"
#include "platform/video/video.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace frontend
{
namespace
{

constexpr int kVramWidth = 1024;
constexpr int kVramHeight = 512;
constexpr int kVramMaskX = kVramWidth - 1;
constexpr int kVramMaskY = kVramHeight - 1;
constexpr unsigned kMask5 = 0x1FU;
constexpr unsigned kMask4 = 0x0FU;
constexpr unsigned kMask8 = 0xFFU;
constexpr unsigned kShiftG = 5U;
constexpr unsigned kShiftB = 10U;
constexpr unsigned kExpandHi = 3U;
constexpr unsigned kExpandLo = 2U;
constexpr unsigned kByteShiftG = 8U;
constexpr unsigned kByteShiftB = 16U;
constexpr unsigned kByteShiftA = 24U;
constexpr std::uint32_t kOpaqueAlphaWord = 0xFF000000U;
constexpr unsigned kClutMaskX = 63U;
constexpr unsigned kClutMaskY = 511U;
constexpr unsigned kClutShiftY = 6U;
constexpr int kClutUnitX = 16;
constexpr int kClut4Colors = 16;
constexpr int kClut8Colors = 256;
constexpr std::uint16_t kStpMask = 0x8000U;
constexpr int kScale2x = 2;
constexpr int kScale4x = 4;
constexpr int kScale8x = 8;
constexpr int kScale16x = 16;
constexpr std::size_t kBlock2xPixels = 4U;
constexpr int kRotTr = 3;
constexpr unsigned kNibbleBits = 4U;

std::uint32_t Rgb5551ToRgba32(std::uint16_t v) noexcept
{
    if (v == 0U)
    {
        return 0U;
    }
    const unsigned r5 = v & kMask5;
    const unsigned g5 = (v >> kShiftG) & kMask5;
    const unsigned b5 = (v >> kShiftB) & kMask5;
    const std::uint32_t r8 = (r5 << kExpandHi) | (r5 >> kExpandLo);
    const std::uint32_t g8 = (g5 << kExpandHi) | (g5 >> kExpandLo);
    const std::uint32_t b8 = (b5 << kExpandHi) | (b5 >> kExpandLo);
    const std::uint32_t a8 = (v & kStpMask) != 0U ? kOpaqueAlphaWord : 0U;
    return r8 | (g8 << kByteShiftG) | (b8 << kByteShiftB) | a8;
}

std::uint16_t FetchVramWord(std::span<const std::uint16_t> shadow, int x, int y) noexcept
{
    const int wx = x & kVramMaskX;
    const int wy = y & kVramMaskY;
    return shadow[(static_cast<std::size_t>(wy) * kVramWidth) + static_cast<std::size_t>(wx)];
}

void DecodeClutTable(std::span<const std::uint16_t> shadow, std::uint16_t clut, int count,
                     std::array<std::uint32_t, kClut8Colors>& table) noexcept
{
    const int cx = static_cast<int>(clut & kClutMaskX) * kClutUnitX;
    const int cy = static_cast<int>((clut >> kClutShiftY) & kClutMaskY);
    for (int i = 0; i < count; ++i)
    {
        table[static_cast<std::size_t>(i)] = Rgb5551ToRgba32(FetchVramWord(shadow, cx + i, cy));
    }
}


struct Block2x
{
    std::array<std::uint32_t, kBlock2xPixels> px{};
};

struct Patch5x5
{
    std::uint32_t a1 = 0U, b1 = 0U, c1 = 0U;
    std::uint32_t a0 = 0U, a = 0U, b = 0U, c = 0U, c4 = 0U;
    std::uint32_t d0 = 0U, d = 0U, e = 0U, f = 0U, f4 = 0U;
    std::uint32_t g0 = 0U, g = 0U, h = 0U, i = 0U, i4 = 0U;
    std::uint32_t g5 = 0U, h5 = 0U, i5 = 0U;
};

std::uint32_t SampleSrc(std::span<const std::uint32_t> src, int w, int h,
                        const TexWindowParams& twin, int x, int y) noexcept
{
    int sx = x;
    int sy = y;
    if (twin.active)
    {
        const auto gu = static_cast<unsigned>(twin.origin_u + x) & kMask8;
        const auto gv = static_cast<unsigned>(twin.origin_v + y) & kMask8;
        sx = static_cast<int>((gu & twin.mask_x) | twin.off_x) - twin.origin_u;
        sy = static_cast<int>((gv & twin.mask_y) | twin.off_y) - twin.origin_v;
    }
    sx = core::Clamp(sx, 0, w - 1);
    sy = core::Clamp(sy, 0, h - 1);
    return src[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(w)) +
               static_cast<std::size_t>(sx)];
}

Patch5x5 LoadPatch5x5Interior(const std::uint32_t* base, std::size_t stride, int x, int y) noexcept
{
    const auto ux = static_cast<std::size_t>(x);
    const auto uy = static_cast<std::size_t>(y);
    const auto* rm2 = base + ((uy - 2U) * stride) + ux;
    const auto* rm1 = base + ((uy - 1U) * stride) + ux;
    const auto* r0 = base + (uy * stride) + ux;
    const auto* rp1 = base + ((uy + 1U) * stride) + ux;
    const auto* rp2 = base + ((uy + 2U) * stride) + ux;
    return Patch5x5{
        rm2[-1], rm2[0], rm2[1],  rm1[-2], rm1[-1], rm1[0], rm1[1], rm1[2],  r0[-2], r0[-1], r0[0],
        r0[1],   r0[2],  rp1[-2], rp1[-1], rp1[0],  rp1[1], rp1[2], rp2[-1], rp2[0], rp2[1],
    };
}

Patch5x5 LoadPatch5x5(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                      int x, int y) noexcept
{
    if (!twin.active && x >= 2 && x + 2 < w && y >= 2 && y + 2 < h)
    {
        return LoadPatch5x5Interior(src.data(), static_cast<std::size_t>(w), x, y);
    }
    const auto at = [&](int dx, int dy) { return SampleSrc(src, w, h, twin, x + dx, y + dy); };
    Patch5x5 p{};
    p.a1 = at(-1, -2);
    p.b1 = at(0, -2);
    p.c1 = at(1, -2);
    p.a0 = at(-2, -1);
    p.a = at(-1, -1);
    p.b = at(0, -1);
    p.c = at(1, -1);
    p.c4 = at(2, -1);
    p.d0 = at(-2, 0);
    p.d = at(-1, 0);
    p.e = at(0, 0);
    p.f = at(1, 0);
    p.f4 = at(2, 0);
    p.g0 = at(-2, 1);
    p.g = at(-1, 1);
    p.h = at(0, 1);
    p.i = at(1, 1);
    p.i4 = at(2, 1);
    p.g5 = at(-1, 2);
    p.h5 = at(0, 2);
    p.i5 = at(1, 2);
    return p;
}

void WriteFlatBlock(std::span<std::uint32_t> dst, std::size_t dst_stride, int x, int y, int scale,
                    std::uint32_t color) noexcept
{
    const auto s = static_cast<std::size_t>(scale);
    const std::size_t bx = static_cast<std::size_t>(x) * s;
    const std::size_t by = static_cast<std::size_t>(y) * s;
    for (std::size_t ry = 0; ry < s; ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        std::fill_n(row, s, color);
    }
}

void WriteBlock2x(std::span<std::uint32_t> dst, std::size_t dst_stride, int x, int y,
                  const Block2x& blk) noexcept
{
    const std::size_t bx = static_cast<std::size_t>(x) * kScale2x;
    const std::size_t by = static_cast<std::size_t>(y) * kScale2x;
    for (std::size_t ry = 0; ry < static_cast<std::size_t>(kScale2x); ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        row[0] = blk.px[ry * kScale2x];
        row[1] = blk.px[(ry * kScale2x) + 1U];
    }
}

std::uint32_t MmpxLuma(std::uint32_t c) noexcept
{
    if (c == 0U)
    {
        return 0U;
    }
    const std::uint32_t r = c & kMask8;
    const std::uint32_t g = (c >> kByteShiftG) & kMask8;
    const std::uint32_t b = (c >> kByteShiftB) & kMask8;
    return r + g + b + 1U;
}

bool AnyEq3(std::uint32_t v, std::uint32_t a, std::uint32_t b, std::uint32_t c) noexcept
{
    return v == a || v == b || v == c;
}

bool NoneEq4(std::uint32_t v, std::uint32_t a, std::uint32_t b, std::uint32_t c,
             std::uint32_t d) noexcept
{
    return v != a && v != b && v != c && v != d;
}

struct MmpxQuad
{
    std::uint32_t e = 0U;
    std::uint32_t s1 = 0U;
    std::uint32_t s2 = 0U;
    std::uint32_t o1 = 0U;
    std::uint32_t o2 = 0U;
    std::uint32_t d0 = 0U;
    std::uint32_t d1 = 0U;
    std::uint32_t d2 = 0U;
    std::uint32_t p1 = 0U;
    std::uint32_t p2 = 0U;
};

std::uint32_t EvalMmpxCorner(const MmpxQuad& q) noexcept
{
    if (q.s1 != q.s2 || q.s1 == q.o1 || q.s1 == q.o2)
    {
        return q.e;
    }
    const std::uint32_t le = MmpxLuma(q.e);
    const std::uint32_t ls = MmpxLuma(q.s1);
    const bool luma_ok = (le >= ls) || (q.e == q.d0);
    const bool diag_ok = AnyEq3(q.e, q.d0, q.d1, q.d2);
    const bool sharp_ok = (le < ls) || (q.d0 != q.s1) || (q.e != q.p1) || (q.e != q.p2);
    return (luma_ok && diag_ok && sharp_ok) ? q.s1 : q.e;
}

void ApplyMmpxSlopes(const Patch5x5& p, Block2x& blk) noexcept
{
    if (p.e != p.f && p.e == p.c && p.e == p.i && p.e == p.d && p.e == p.d0 && p.f == p.b &&
        p.f == p.h && p.f != p.f4)
    {
        blk.px[1] = p.f;
        blk.px[kRotTr] = p.f;
    }
    if (p.e != p.d && p.e == p.a && p.e == p.g && p.e == p.f && p.e == p.f4 && p.d == p.b &&
        p.d == p.h && p.d != p.d0)
    {
        blk.px[0] = p.d;
        blk.px[2] = p.d;
    }
    if (p.e != p.h && p.e == p.g && p.e == p.i && p.e == p.b && p.e == p.b1 && p.h == p.d &&
        p.h == p.f && p.h != p.h5)
    {
        blk.px[2] = p.h;
        blk.px[kRotTr] = p.h;
    }
    if (p.e != p.b && p.e == p.a && p.e == p.c && p.e == p.h && p.e == p.h5 && p.b == p.d &&
        p.b == p.f && p.b != p.b1)
    {
        blk.px[0] = p.b;
        blk.px[1] = p.b;
    }
}

void ApplyMmpxCrossings(const Patch5x5& p, Block2x& blk) noexcept
{
    if (p.b == p.h || p.d == p.f)
    {
        return;
    }
    if (p.e != p.b && p.e != p.h && p.e != p.d && p.e != p.f)
    {
        return;
    }
    if (p.d == p.b && NoneEq4(p.e, p.d, p.b, p.a, p.c) && p.d == p.g)
    {
        blk.px[0] = p.d;
    }
    if (p.b == p.f && NoneEq4(p.e, p.b, p.f, p.c, p.a) && p.f == p.i)
    {
        blk.px[1] = p.f;
    }
    if (p.d == p.h && NoneEq4(p.e, p.d, p.h, p.g, p.i) && p.d == p.a)
    {
        blk.px[2] = p.d;
    }
    if (p.h == p.f && NoneEq4(p.e, p.h, p.f, p.i, p.g) && p.f == p.c)
    {
        blk.px[kRotTr] = p.f;
    }
}

bool IsFlat3x3(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin, int x,
               int y, std::uint32_t& out_center) noexcept
{
    if (!twin.active && x >= 1 && x + 1 < w && y >= 1 && y + 1 < h)
    {
        const auto stride = static_cast<std::size_t>(w);
        const auto* r0 =
            src.data() + (static_cast<std::size_t>(y) * stride) + static_cast<std::size_t>(x);
        const auto* rm1 = r0 - stride;
        const auto* rp1 = r0 + stride;
        const std::uint32_t e = r0[0];
        out_center = e;
        return e == rm1[-1] && e == rm1[0] && e == rm1[1] && e == r0[-1] && e == r0[1] &&
               e == rp1[-1] && e == rp1[0] && e == rp1[1];
    }
    return false;
}

void UpscaleMmpx2x(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                   std::span<std::uint32_t> dst) noexcept
{
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale2x;
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            std::uint32_t center = 0U;
            if (IsFlat3x3(src, w, h, twin, x, y, center))
            {
                WriteFlatBlock(dst, dst_stride, x, y, kScale2x, center);
                continue;
            }
            const Patch5x5 p = LoadPatch5x5(src, w, h, twin, x, y);
            if (p.e == p.b && p.e == p.d && p.e == p.f && p.e == p.h && p.e == p.a && p.e == p.c &&
                p.e == p.g && p.e == p.i)
            {
                WriteFlatBlock(dst, dst_stride, x, y, kScale2x, p.e);
                continue;
            }
            Block2x blk{};
            blk.px[0] = EvalMmpxCorner({p.e, p.d, p.b, p.h, p.f, p.a, p.c, p.g, p.b1, p.d0});
            blk.px[1] = EvalMmpxCorner({p.e, p.b, p.f, p.d, p.h, p.c, p.a, p.i, p.b1, p.f4});
            blk.px[2] = EvalMmpxCorner({p.e, p.h, p.d, p.f, p.b, p.g, p.i, p.a, p.d0, p.h5});
            blk.px[kRotTr] = EvalMmpxCorner({p.e, p.f, p.h, p.b, p.d, p.i, p.g, p.c, p.f4, p.h5});
            ApplyMmpxCrossings(p, blk);
            ApplyMmpxSlopes(p, blk);
            WriteBlock2x(dst, dst_stride, x, y, blk);
        }
    }
}

void UpscaleMmpx(std::span<const std::uint32_t> src, int w, int h, int scale,
                 const TexWindowParams& twin, std::span<std::uint32_t> dst,
                 std::span<std::uint32_t> scratch) noexcept
{
    if (scale == kScale2x)
    {
        UpscaleMmpx2x(src, w, h, twin, dst);
        return;
    }
    std::vector<std::uint32_t> owned_mid;
    const auto half_scale = static_cast<std::size_t>(scale / kScale2x);
    const std::size_t need_scratch =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * half_scale * half_scale;
    std::span<std::uint32_t> mid;
    if (scratch.size() >= need_scratch)
    {
        mid = scratch.subspan(0U, need_scratch);
    }
    else
    {
        owned_mid.resize(need_scratch);
        mid = owned_mid;
    }
    const TexWindowParams no_twin{};
    if (scale == kScale4x)
    {
        UpscaleMmpx2x(src, w, h, twin, mid);
        UpscaleMmpx2x(mid, w * kScale2x, h * kScale2x, no_twin, dst);
        return;
    }
    if (scale == kScale8x)
    {
        UpscaleMmpx2x(src, w, h, twin, dst);
        UpscaleMmpx2x(dst, w * kScale2x, h * kScale2x, no_twin, mid);
        UpscaleMmpx2x(mid, w * kScale4x, h * kScale4x, no_twin, dst);
        return;
    }
    UpscaleMmpx2x(src, w, h, twin, mid);
    UpscaleMmpx2x(mid, w * kScale2x, h * kScale2x, no_twin, dst);
    UpscaleMmpx2x(dst, w * kScale4x, h * kScale4x, no_twin, mid);
    UpscaleMmpx2x(mid, w * kScale8x, h * kScale8x, no_twin, dst);
}

}

void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept
{
    if (vram_shadow.size() < static_cast<std::size_t>(kVramWidth) * kVramHeight || w <= 0 ||
        h <= 0 || out_rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h))
    {
        return;
    }
    std::array<std::uint32_t, kClut8Colors> pal{};
    if (bpp == 0)
    {
        DecodeClutTable(vram_shadow, clut, kClut4Colors, pal);
    }
    else if (bpp == 1)
    {
        DecodeClutTable(vram_shadow, clut, kClut8Colors, pal);
    }
    for (int row = 0; row < h; ++row)
    {
        const int vy = page_y + v0 + row;
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        for (int col = 0; col < w; ++col)
        {
            const int u = u0 + col;
            if (bpp == 0)
            {
                const std::uint16_t word = FetchVramWord(vram_shadow, page_x + (u >> 2), vy);
                const unsigned idx =
                    (word >> (static_cast<unsigned>(u & 3) * kNibbleBits)) & kMask4;
                dst_row[col] = pal[idx];
            }
            else if (bpp == 1)
            {
                const std::uint16_t word = FetchVramWord(vram_shadow, page_x + (u >> 1), vy);
                const unsigned idx =
                    (word >> (static_cast<unsigned>(u & 1) * kByteShiftG)) & kMask8;
                dst_row[col] = pal[idx];
            }
            else
            {
                dst_row[col] = Rgb5551ToRgba32(FetchVramWord(vram_shadow, page_x + u, vy));
            }
        }
    }
}

namespace
{

bool IsValidUpscaleRequest(const TextureUpscaleRequest& req) noexcept
{
    const bool valid_scale = req.scale == kScale2x || req.scale == kScale4x ||
                             req.scale == kScale8x || req.scale == kScale16x;
    if (req.width <= 0 || req.height <= 0 || !valid_scale)
    {
        return false;
    }
    const auto src_need =
        static_cast<std::size_t>(req.width) * static_cast<std::size_t>(req.height);
    const auto scale_u = static_cast<std::size_t>(req.scale);
    return req.src.size() >= src_need && req.dst.size() >= src_need * scale_u * scale_u;
}

class CMmpxTextureUpscaler final : public ITextureUpscaler
{
public:
    [[nodiscard]] const char* Name() const noexcept override { return "mmpx"; }

    [[nodiscard]] UpscalerComputeKind ComputeKind() const noexcept override
    {
        return UpscalerComputeKind::Mmpx;
    }

    [[nodiscard]] std::size_t ScratchPixels(int width, int height,
                                            int scale) const noexcept override
    {
        if (width <= 0 || height <= 0 || scale <= kScale2x)
        {
            return 0U;
        }
        const auto half_scale = static_cast<std::size_t>(scale / kScale2x);
        return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * half_scale *
               half_scale;
    }

    void Upscale(const TextureUpscaleRequest& req) const noexcept override
    {
        if (!IsValidUpscaleRequest(req))
        {
            return;
        }
        UpscaleMmpx(req.src, req.width, req.height, req.scale, req.twin, req.dst, req.scratch);
    }
};

constexpr std::size_t kUpscalerSlotCount = 1U;
const CMmpxTextureUpscaler kMmpxUpscaler{};
const std::array<const ITextureUpscaler*, kUpscalerSlotCount> kDefaultUpscalers = {&kMmpxUpscaler};
std::array<const ITextureUpscaler*, kUpscalerSlotCount> s_upscalers = kDefaultUpscalers;

std::size_t UpscalerSlot(TextureScaleAlgo /*algo*/) noexcept
{
    return 0U;
}

} // namespace

const ITextureUpscaler* FindTextureUpscaler(TextureScaleAlgo algo) noexcept
{
    return s_upscalers[UpscalerSlot(algo)];
}

void RegisterTextureUpscalerImpl(TextureScaleAlgo algo, const ITextureUpscaler* impl) noexcept
{
    const std::size_t slot = UpscalerSlot(algo);
    s_upscalers[slot] = impl != nullptr ? impl : kDefaultUpscalers[slot];
}

std::size_t TextureUpscalerScratchPixels(TextureScaleAlgo algo, int width, int height,
                                         int scale) noexcept
{
    const ITextureUpscaler* upscaler = FindTextureUpscaler(algo);
    return upscaler != nullptr ? upscaler->ScratchPixels(width, height, scale) : 0U;
}

void UpscaleTextureRgba(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, std::span<std::uint32_t> dst,
                        TextureScaleAlgo algo, std::span<std::uint32_t> scratch) noexcept
{
    const ITextureUpscaler* upscaler = FindTextureUpscaler(algo);
    if (upscaler == nullptr)
    {
        return;
    }
    upscaler->Upscale({.src = src,
                       .width = w,
                       .height = h,
                       .scale = scale,
                       .twin = twin,
                       .dst = dst,
                       .scratch = scratch});
}

namespace gpu_detail
{
using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using ResolveUpscalerFn = const ITextureUpscaler* (*)(TextureScaleAlgo algo) noexcept;
void SetTextureUpscaler(DecodePsxFn decode_fn, ResolveUpscalerFn resolve_fn) noexcept;
}

void RegisterTextureUpscaler() noexcept
{
    gpu_detail::SetTextureUpscaler(&DecodePsxRegionToRgba, &FindTextureUpscaler);
}

}
