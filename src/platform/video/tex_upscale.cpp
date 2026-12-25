#include "platform/video/tex_upscale.h"

#include "base/jobs/task_pool.h"
#include "base/math/math.h"
#include "base/os/cpu.h"
#include "platform/video/video.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
  #include <immintrin.h>
#elif defined(__ARM_NEON)
  #include <arm_neon.h>
#endif

namespace platform::gfx
{
namespace
{

constexpr int kVRAMWidth = 1024;
constexpr int kVRAMHeight = 512;
constexpr int kVRAMMaskX = kVRAMWidth - 1;
constexpr int kVRAMMaskY = kVRAMHeight - 1;
constexpr unsigned kMask5 = 0x1FU;
constexpr unsigned kMask4 = 0x0FU;
constexpr unsigned kMask8 = 0xFFU;
constexpr unsigned kShiftG = 5U;
constexpr unsigned kShiftB = 10U;
constexpr unsigned kExpandHi = 3U;
constexpr unsigned kExpandLo = 2U;
constexpr unsigned kByteShiftG = 8U;
constexpr unsigned kByteShiftB = 16U;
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

std::uint16_t FetchVRAMWord(std::span<const std::uint16_t> shadow, int x, int y) noexcept
{
    const int wx = x & kVRAMMaskX;
    const int wy = y & kVRAMMaskY;
    return shadow[(static_cast<std::size_t>(wy) * kVRAMWidth) + static_cast<std::size_t>(wx)];
}

void DecodeClutTable(std::span<const std::uint16_t> shadow, std::uint16_t clut, int count,
                     std::array<std::uint32_t, kClut8Colors>& table) noexcept
{
    const int cx = static_cast<int>(clut & kClutMaskX) * kClutUnitX;
    const int cy = static_cast<int>((clut >> kClutShiftY) & kClutMaskY);
    for (int i = 0; i < count; ++i)
    {
        table[static_cast<std::size_t>(i)] = Rgb5551ToRgba32(FetchVRAMWord(shadow, cx + i, cy));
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

constexpr std::size_t kParallelUpscaleMinPixels = 16384U;
constexpr int kParallelUpscaleMinHeight = 32;
constexpr std::size_t kParallelUpscaleRowGrain = 16U;

void UpscaleMmpx2xRows(std::span<const std::uint32_t> src, int w, int h,
                       const TexWindowParams& twin, std::span<std::uint32_t> dst, int y_begin,
                       int y_end) noexcept
{
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale2x;
    for (int y = y_begin; y < y_end; ++y)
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

void UpscaleMmpx2x(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                   std::span<std::uint32_t> dst) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (pixels < kParallelUpscaleMinPixels || h < kParallelUpscaleMinHeight)
    {
        UpscaleMmpx2xRows(src, w, h, twin, dst, 0, h);
        return;
    }
    core::jobs::SharedTaskPool().ParallelFor(
        static_cast<std::size_t>(h), kParallelUpscaleRowGrain,
        [src, w, h, &twin, dst](std::size_t begin, std::size_t end)
        {
            UpscaleMmpx2xRows(src, w, h, twin, dst, static_cast<int>(begin), static_cast<int>(end));
        });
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
        thread_local std::vector<std::uint32_t> s_mid_scratch;
        if (s_mid_scratch.size() < need_scratch)
        {
            s_mid_scratch.resize(need_scratch);
        }
        mid = std::span<std::uint32_t>(s_mid_scratch.data(), need_scratch);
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

constexpr int kLane3 = 3;

void Decode4bppRowTail(const std::uint16_t* vram_row, int page_x, int u0, int col_start, int w,
                       const std::array<std::uint32_t, kClut8Colors>& pal,
                       std::uint32_t* dst_row) noexcept
{
    for (int col = col_start; col < w; ++col)
    {
        const int u = u0 + col;
        const int wx = (page_x + (u >> 2)) & kVRAMMaskX;
        const unsigned idx =
            (vram_row[wx] >> (static_cast<unsigned>(u & kLane3) * kNibbleBits)) & kMask4;
        dst_row[col] = pal[idx];
    }
}

void Decode8bppRowWrap(const std::uint16_t* vram_row, int page_x, int u0, int w,
                       const std::array<std::uint32_t, kClut8Colors>& pal,
                       std::uint32_t* dst_row) noexcept
{
    for (int col = 0; col < w; ++col)
    {
        const int u = u0 + col;
        const int wx = (page_x + (u >> 1)) & kVRAMMaskX;
        const unsigned idx =
            (vram_row[wx] >> (static_cast<unsigned>(u & 1) * kByteShiftG)) & kMask8;
        dst_row[col] = pal[idx];
    }
}

void Decode16bppRowTail(const std::uint16_t* vram_row, int page_x, int u0, int col_start, int w,
                        std::uint32_t* dst_row) noexcept
{
    for (int col = col_start; col < w; ++col)
    {
        const int wx = (page_x + u0 + col) & kVRAMMaskX;
        dst_row[col] = Rgb5551ToRgba32(vram_row[wx]);
    }
}

void DecodePsxRegionScalarImpl(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                               int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                               std::span<std::uint32_t> out_rgba) noexcept
{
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
        const int wy = (page_y + v0 + row) & kVRAMMaskY;
        const auto* vram_row = vram_shadow.data() + (static_cast<std::size_t>(wy) * kVRAMWidth);
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        if (bpp == 0)
        {
            Decode4bppRowTail(vram_row, page_x, u0, 0, w, pal, dst_row);
        }
        else if (bpp == 1)
        {
            Decode8bppRowWrap(vram_row, page_x, u0, w, pal, dst_row);
        }
        else
        {
            Decode16bppRowTail(vram_row, page_x, u0, 0, w, dst_row);
        }
    }
}

struct SplitClut4
{
    std::array<std::uint8_t, kClut4Colors> r{};
    std::array<std::uint8_t, kClut4Colors> g{};
    std::array<std::uint8_t, kClut4Colors> b{};
    std::array<std::uint8_t, kClut4Colors> a{};
};

constexpr unsigned kByteShiftA = 24U;
constexpr int kSpan4 = 4;
[[maybe_unused]] constexpr int kSpan8 = 8;
[[maybe_unused]] constexpr int kSpan12 = 12;
[[maybe_unused]] constexpr int kSpan16 = 16;
[[maybe_unused]] constexpr int kSpan24 = 24;
[[maybe_unused]] constexpr int kSpan32 = 32;
constexpr int k4bppAlignMask = 3;

SplitClut4 BuildSplitClut4(const std::array<std::uint32_t, kClut8Colors>& pal) noexcept
{
    SplitClut4 lut{};
    for (std::size_t i = 0; i < kClut4Colors; ++i)
    {
        const std::uint32_t px = pal[i];
        lut.r[i] = static_cast<std::uint8_t>(px & kMask8);
        lut.g[i] = static_cast<std::uint8_t>((px >> kByteShiftG) & kMask8);
        lut.b[i] = static_cast<std::uint8_t>((px >> kByteShiftB) & kMask8);
        lut.a[i] = static_cast<std::uint8_t>((px >> kByteShiftA) & kMask8);
    }
    return lut;
}

enum class TexDecodeIsa : std::uint8_t
{
    Scalar = 0U,
    Sse2 = 1U,
    Sse41 = 2U,
    Avx2 = 3U,
    Neon = 4U,
};

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((target("sse4.1"))) void Decode4bppSpanSse41(const std::uint8_t* src_bytes,
                                                           const SplitClut4& lut,
                                                           std::uint32_t* dst) noexcept
{
    const __m128i raw = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src_bytes));
    const __m128i mask_lo = _mm_set1_epi8(0x0F);
    const __m128i lo = _mm_and_si128(raw, mask_lo);
    const __m128i hi = _mm_and_si128(_mm_srli_epi16(raw, 4), mask_lo);
    const __m128i idx = _mm_unpacklo_epi8(lo, hi);
    const __m128i r =
        _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.r.data())), idx);
    const __m128i g =
        _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.g.data())), idx);
    const __m128i b =
        _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.b.data())), idx);
    const __m128i a =
        _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.a.data())), idx);
    const __m128i rg_lo = _mm_unpacklo_epi8(r, g);
    const __m128i rg_hi = _mm_unpackhi_epi8(r, g);
    const __m128i ba_lo = _mm_unpacklo_epi8(b, a);
    const __m128i ba_hi = _mm_unpackhi_epi8(b, a);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), _mm_unpacklo_epi16(rg_lo, ba_lo));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + kSpan4), _mm_unpackhi_epi16(rg_lo, ba_lo));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + kSpan8), _mm_unpacklo_epi16(rg_hi, ba_hi));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + kSpan12), _mm_unpackhi_epi16(rg_hi, ba_hi));
}

__attribute__((target("avx2"))) void Decode4bppSpanAvx2(const std::uint8_t* src_bytes,
                                                        const SplitClut4& lut,
                                                        std::uint32_t* dst) noexcept
{
    const __m128i raw16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src_bytes));
    const __m128i mask_lo = _mm_set1_epi8(0x0F);
    const __m128i lo = _mm_and_si128(raw16, mask_lo);
    const __m128i hi = _mm_and_si128(_mm_srli_epi16(raw16, 4), mask_lo);
    const __m256i idx = _mm256_set_m128i(_mm_unpackhi_epi8(lo, hi), _mm_unpacklo_epi8(lo, hi));
    const __m256i lr = _mm256_broadcastsi128_si256(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.r.data())));
    const __m256i lg = _mm256_broadcastsi128_si256(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.g.data())));
    const __m256i lb = _mm256_broadcastsi128_si256(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.b.data())));
    const __m256i la = _mm256_broadcastsi128_si256(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(lut.a.data())));
    const __m256i r = _mm256_shuffle_epi8(lr, idx);
    const __m256i g = _mm256_shuffle_epi8(lg, idx);
    const __m256i b = _mm256_shuffle_epi8(lb, idx);
    const __m256i a = _mm256_shuffle_epi8(la, idx);
    const __m256i rg_lo = _mm256_unpacklo_epi8(r, g);
    const __m256i rg_hi = _mm256_unpackhi_epi8(r, g);
    const __m256i ba_lo = _mm256_unpacklo_epi8(b, a);
    const __m256i ba_hi = _mm256_unpackhi_epi8(b, a);
    const __m256i p0 = _mm256_unpacklo_epi16(rg_lo, ba_lo);
    const __m256i p1 = _mm256_unpackhi_epi16(rg_lo, ba_lo);
    const __m256i p2 = _mm256_unpacklo_epi16(rg_hi, ba_hi);
    const __m256i p3 = _mm256_unpackhi_epi16(rg_hi, ba_hi);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst), _mm256_permute2x128_si256(p0, p1, 0x20));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + kSpan8),
                        _mm256_permute2x128_si256(p2, p3, 0x20));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + kSpan16),
                        _mm256_permute2x128_si256(p0, p1, 0x31));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + kSpan24),
                        _mm256_permute2x128_si256(p2, p3, 0x31));
}

void Decode16bppSpanSse2(const std::uint16_t* src, std::uint32_t* dst) noexcept
{
    const __m128i mask5 = _mm_set1_epi16(0x001F);
    const __m128i mask_ff = _mm_set1_epi16(0x00FF);
    const __m128i zero = _mm_setzero_si128();
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
    const __m128i r5 = _mm_and_si128(v, mask5);
    const __m128i g5 = _mm_and_si128(_mm_srli_epi16(v, 5), mask5);
    const __m128i b5 = _mm_and_si128(_mm_srli_epi16(v, 10), mask5);
    const __m128i r8 = _mm_or_si128(_mm_slli_epi16(r5, 3), _mm_srli_epi16(r5, 2));
    const __m128i g8 = _mm_or_si128(_mm_slli_epi16(g5, 3), _mm_srli_epi16(g5, 2));
    const __m128i b8 = _mm_or_si128(_mm_slli_epi16(b5, 3), _mm_srli_epi16(b5, 2));
    const __m128i a8 = _mm_and_si128(_mm_cmplt_epi16(v, zero), mask_ff);
    const __m128i rg = _mm_or_si128(r8, _mm_slli_epi16(g8, 8));
    const __m128i ba = _mm_or_si128(b8, _mm_slli_epi16(a8, 8));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), _mm_unpacklo_epi16(rg, ba));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + kSpan4), _mm_unpackhi_epi16(rg, ba));
}

__attribute__((target("avx2"))) void Decode16bppSpanAvx2(const std::uint16_t* src,
                                                         std::uint32_t* dst) noexcept
{
    const __m256i mask5 = _mm256_set1_epi16(0x001F);
    const __m256i mask_ff = _mm256_set1_epi16(0x00FF);
    const __m256i zero = _mm256_setzero_si256();
    const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src));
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
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst),
                        _mm256_permute2x128_si256(u_lo, u_hi, 0x20));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + kSpan8),
                        _mm256_permute2x128_si256(u_lo, u_hi, 0x31));
}

TexDecodeIsa SelectTexDecodeIsa() noexcept
{
    const core::CPUFeatureSet cpu = core::CPUFeatures();
    if (cpu.avx2)
    {
        return TexDecodeIsa::Avx2;
    }
    if (cpu.sse4_1)
    {
        return TexDecodeIsa::Sse41;
    }
    if (cpu.sse2)
    {
        return TexDecodeIsa::Sse2;
    }
    return TexDecodeIsa::Scalar;
}

int Decode4bppRowSimd(const std::uint16_t* src_row, int w, const SplitClut4& lut,
                      std::uint32_t* dst_row, TexDecodeIsa isa) noexcept
{
    int col = 0;
    const auto* src_bytes = reinterpret_cast<const std::uint8_t*>(src_row);
    if (isa == TexDecodeIsa::Avx2)
    {
        for (; col + kSpan32 <= w; col += kSpan32)
        {
            Decode4bppSpanAvx2(src_bytes + (col >> 1), lut, dst_row + col);
        }
    }
    if (isa == TexDecodeIsa::Avx2 || isa == TexDecodeIsa::Sse41)
    {
        for (; col + kSpan16 <= w; col += kSpan16)
        {
            Decode4bppSpanSse41(src_bytes + (col >> 1), lut, dst_row + col);
        }
    }
    return col;
}

int Decode16bppRowSimd(const std::uint16_t* src, int w, std::uint32_t* dst_row,
                       TexDecodeIsa isa) noexcept
{
    int col = 0;
    if (isa == TexDecodeIsa::Avx2)
    {
        for (; col + kSpan16 <= w; col += kSpan16)
        {
            Decode16bppSpanAvx2(src + col, dst_row + col);
        }
    }
    if (isa >= TexDecodeIsa::Sse2)
    {
        for (; col + kSpan8 <= w; col += kSpan8)
        {
            Decode16bppSpanSse2(src + col, dst_row + col);
        }
    }
    return col;
}
#elif defined(__ARM_NEON)
void Decode4bppSpanNeon(const std::uint8_t* src_bytes, const SplitClut4& lut,
                        std::uint32_t* dst) noexcept
{
    const uint8x8_t raw = vld1_u8(src_bytes);
    const uint8x8_t lo = vand_u8(raw, vdup_n_u8(0x0FU));
    const uint8x8_t hi = vshr_n_u8(raw, 4);
    const uint8x8x2_t idx = vzip_u8(lo, hi);
    const auto lookup16 = [&](const std::array<std::uint8_t, kClut4Colors>& tbl) noexcept
    {
        const uint8x8x2_t t = {{vld1_u8(tbl.data()), vld1_u8(tbl.data() + 8U)}};
        return vcombine_u8(vtbl2_u8(t, idx.val[0]), vtbl2_u8(t, idx.val[1]));
    };
    const uint8x16_t r = lookup16(lut.r);
    const uint8x16_t g = lookup16(lut.g);
    const uint8x16_t b = lookup16(lut.b);
    const uint8x16_t a = lookup16(lut.a);
    uint8x8x4_t p0{{vget_low_u8(r), vget_low_u8(g), vget_low_u8(b), vget_low_u8(a)}};
    uint8x8x4_t p1{{vget_high_u8(r), vget_high_u8(g), vget_high_u8(b), vget_high_u8(a)}};
    auto* out = reinterpret_cast<std::uint8_t*>(dst);
    vst4_u8(out, p0);
    vst4_u8(out + 32U, p1);
}

void Decode16bppSpanNeon(const std::uint16_t* src, std::uint32_t* dst) noexcept
{
    const uint16x8_t v = vld1q_u16(src);
    const uint16x8_t mask5 = vdupq_n_u16(0x001FU);
    const uint16x8_t r5 = vandq_u16(v, mask5);
    const uint16x8_t g5 = vandq_u16(vshrq_n_u16(v, 5), mask5);
    const uint16x8_t b5 = vandq_u16(vshrq_n_u16(v, 10), mask5);
    uint8x8x4_t rgba;
    rgba.val[0] = vmovn_u16(vorrq_u16(vshlq_n_u16(r5, 3), vshrq_n_u16(r5, 2)));
    rgba.val[1] = vmovn_u16(vorrq_u16(vshlq_n_u16(g5, 3), vshrq_n_u16(g5, 2)));
    rgba.val[2] = vmovn_u16(vorrq_u16(vshlq_n_u16(b5, 3), vshrq_n_u16(b5, 2)));
    rgba.val[3] = vmovn_u16(vreinterpretq_u16_s16(vshrq_n_s16(vreinterpretq_s16_u16(v), 15)));
    vst4_u8(reinterpret_cast<std::uint8_t*>(dst), rgba);
}

TexDecodeIsa SelectTexDecodeIsa() noexcept
{
    return core::CPUFeatures().neon ? TexDecodeIsa::Neon : TexDecodeIsa::Scalar;
}

int Decode4bppRowSimd(const std::uint16_t* src_row, int w, const SplitClut4& lut,
                      std::uint32_t* dst_row, TexDecodeIsa isa) noexcept
{
    int col = 0;
    if (isa == TexDecodeIsa::Neon)
    {
        const auto* src_bytes = reinterpret_cast<const std::uint8_t*>(src_row);
        for (; col + kSpan16 <= w; col += kSpan16)
        {
            Decode4bppSpanNeon(src_bytes + (col >> 1), lut, dst_row + col);
        }
    }
    return col;
}

int Decode16bppRowSimd(const std::uint16_t* src, int w, std::uint32_t* dst_row,
                       TexDecodeIsa isa) noexcept
{
    int col = 0;
    if (isa == TexDecodeIsa::Neon)
    {
        for (; col + kSpan8 <= w; col += kSpan8)
        {
            Decode16bppSpanNeon(src + col, dst_row + col);
        }
    }
    return col;
}
#else
TexDecodeIsa SelectTexDecodeIsa() noexcept
{
    return TexDecodeIsa::Scalar;
}

int Decode4bppRowSimd(const std::uint16_t*, int, const SplitClut4&, std::uint32_t*,
                      TexDecodeIsa) noexcept
{
    return 0;
}

int Decode16bppRowSimd(const std::uint16_t*, int, std::uint32_t*, TexDecodeIsa) noexcept
{
    return 0;
}
#endif

void Decode8bppRowFast(const std::uint8_t* bytes, int w,
                       const std::array<std::uint32_t, kClut8Colors>& pal,
                       std::uint32_t* dst_row) noexcept
{
    int col = 0;
    for (; col + kSpan4 <= w; col += kSpan4)
    {
        dst_row[col] = pal[bytes[col]];
        dst_row[col + 1] = pal[bytes[col + 1]];
        dst_row[col + 2] = pal[bytes[col + 2]];
        dst_row[col + kLane3] = pal[bytes[col + kLane3]];
    }
    for (; col < w; ++col)
    {
        dst_row[col] = pal[bytes[col]];
    }
}

void DecodePsx8bppFast(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                       std::uint16_t clut, int u0, int v0, int w, int h,
                       std::span<std::uint32_t> out_rgba) noexcept
{
    std::array<std::uint32_t, kClut8Colors> pal{};
    DecodeClutTable(vram_shadow, clut, kClut8Colors, pal);
    const bool linear = std::endian::native == std::endian::little && page_x + (u0 >> 1) >= 0 &&
                        page_x + ((u0 + w - 1) >> 1) < kVRAMWidth;
    for (int row = 0; row < h; ++row)
    {
        const int wy = (page_y + v0 + row) & kVRAMMaskY;
        const auto* vram_row = vram_shadow.data() + (static_cast<std::size_t>(wy) * kVRAMWidth);
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        if (linear)
        {
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(vram_row + page_x) + u0;
            Decode8bppRowFast(bytes, w, pal, dst_row);
            continue;
        }
        Decode8bppRowWrap(vram_row, page_x, u0, w, pal, dst_row);
    }
}

TexDecodeIsa ActiveTexDecodeIsa() noexcept
{
    static std::atomic<std::uint32_t> s_gen{0U};
    static std::atomic<TexDecodeIsa> s_isa{TexDecodeIsa::Scalar};
    const std::uint32_t gen = core::CPUFeaturesGeneration();
    if (gen != s_gen.load(std::memory_order_acquire)) [[unlikely]]
    {
        s_isa.store(SelectTexDecodeIsa(), std::memory_order_release);
        s_gen.store(gen, std::memory_order_release);
    }
    return s_isa.load(std::memory_order_acquire);
}

void DecodePsx4bppSimd(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                       std::uint16_t clut, int u0, int v0, int w, int h,
                       std::span<std::uint32_t> out_rgba, TexDecodeIsa isa) noexcept
{
    std::array<std::uint32_t, kClut8Colors> pal{};
    DecodeClutTable(vram_shadow, clut, kClut4Colors, pal);
    const SplitClut4 lut = BuildSplitClut4(pal);
    const bool linear = std::endian::native == std::endian::little && (u0 & k4bppAlignMask) == 0 &&
                        page_x + (u0 >> 2) >= 0 && page_x + ((u0 + w - 1) >> 2) < kVRAMWidth;
    for (int row = 0; row < h; ++row)
    {
        const int wy = (page_y + v0 + row) & kVRAMMaskY;
        const auto* vram_row = vram_shadow.data() + (static_cast<std::size_t>(wy) * kVRAMWidth);
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        const int col =
            linear ? Decode4bppRowSimd(vram_row + page_x + (u0 >> 2), w, lut, dst_row, isa) : 0;
        Decode4bppRowTail(vram_row, page_x, u0, col, w, pal, dst_row);
    }
}

void DecodePsx16bppSimd(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y, int u0,
                        int v0, int w, int h, std::span<std::uint32_t> out_rgba,
                        TexDecodeIsa isa) noexcept
{
    const bool linear = std::endian::native == std::endian::little && page_x + u0 >= 0 &&
                        page_x + u0 + w - 1 < kVRAMWidth;
    for (int row = 0; row < h; ++row)
    {
        const int wy = (page_y + v0 + row) & kVRAMMaskY;
        const auto* vram_row = vram_shadow.data() + (static_cast<std::size_t>(wy) * kVRAMWidth);
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        const int col = linear ? Decode16bppRowSimd(vram_row + page_x + u0, w, dst_row, isa) : 0;
        Decode16bppRowTail(vram_row, page_x, u0, col, w, dst_row);
    }
}

}

const char* ActiveTexDecodeSimdName() noexcept
{
    switch (ActiveTexDecodeIsa())
    {
    case TexDecodeIsa::Avx2:
        return "avx2";
    case TexDecodeIsa::Sse41:
        return "sse4.1";
    case TexDecodeIsa::Sse2:
        return "sse2";
    case TexDecodeIsa::Neon:
        return "neon";
    default:
        return "scalar";
    }
}

void DecodePsxRegionToRgbaScalar(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                                 int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                                 std::span<std::uint32_t> out_rgba) noexcept
{
    if (vram_shadow.size() < static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight || w <= 0 ||
        h <= 0 || out_rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h))
    {
        return;
    }
    DecodePsxRegionScalarImpl(vram_shadow, page_x, page_y, bpp, clut, u0, v0, w, h, out_rgba);
}

void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept
{
    if (vram_shadow.size() < static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight || w <= 0 ||
        h <= 0 || out_rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h))
    {
        return;
    }
    const TexDecodeIsa isa = ActiveTexDecodeIsa();
    if (bpp == 0)
    {
        DecodePsx4bppSimd(vram_shadow, page_x, page_y, clut, u0, v0, w, h, out_rgba, isa);
        return;
    }
    if (bpp == 1)
    {
        DecodePsx8bppFast(vram_shadow, page_x, page_y, clut, u0, v0, w, h, out_rgba);
        return;
    }
    DecodePsx16bppSimd(vram_shadow, page_x, page_y, u0, v0, w, h, out_rgba, isa);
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

class MmpxTextureUpscaler final : public ITextureUpscaler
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
const MmpxTextureUpscaler kMmpxUpscaler{};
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

namespace
{
bool HasTransparentPixel(std::span<const std::uint32_t> rgba, std::size_t count) noexcept
{
    for (std::size_t i = 0U; i < count; ++i)
    {
        if ((rgba[i] & kOpaqueAlphaWord) == 0U)
        {
            return true;
        }
    }
    return false;
}

std::uint32_t AverageOpaqueNeighbors(std::span<const std::uint32_t> src, int w, int h, int x,
                                     int y) noexcept
{
    static constexpr std::array<std::array<int, 2>, 8> kNeighbors = {{
        {-1, -1},
        {0, -1},
        {1, -1},
        {-1, 0},
        {1, 0},
        {-1, 1},
        {0, 1},
        {1, 1},
    }};
    std::uint32_t sum_r = 0U;
    std::uint32_t sum_g = 0U;
    std::uint32_t sum_b = 0U;
    std::uint32_t count = 0U;
    for (const auto& [dx, dy] : kNeighbors)
    {
        const int nx = x + dx;
        const int ny = y + dy;
        if (nx < 0 || nx >= w || ny < 0 || ny >= h)
        {
            continue;
        }
        const std::uint32_t px = src[(static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                     static_cast<std::size_t>(nx)];
        if ((px & kOpaqueAlphaWord) == 0U)
        {
            continue;
        }
        sum_r += px & kMask8;
        sum_g += (px >> kByteShiftG) & kMask8;
        sum_b += (px >> kByteShiftB) & kMask8;
        ++count;
    }
    if (count == 0U)
    {
        return 0U;
    }
    return (sum_r / count) | ((sum_g / count) << kByteShiftG) | ((sum_b / count) << kByteShiftB);
}

void DilateTransparentPass(std::span<const std::uint32_t> src, std::span<std::uint32_t> dst, int w,
                           int h) noexcept
{
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                                    static_cast<std::size_t>(x);
            const std::uint32_t px = src[idx];
            if ((px & kOpaqueAlphaWord) != 0U)
            {
                dst[idx] = px;
                continue;
            }
            dst[idx] = AverageOpaqueNeighbors(src, w, h, x, y);
        }
    }
}
} // namespace

// Flood opaque neighbor RGB into transparent texels to eliminate bilinear alpha-bleed fringes.
void DilateTransparentEdges(std::span<std::uint32_t> rgba, int w, int h, int iterations) noexcept
{
    if (w <= 0 || h <= 0 || iterations <= 0)
    {
        return;
    }
    const auto count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (rgba.size() < count || !HasTransparentPixel(rgba, count))
    {
        return;
    }
    thread_local std::vector<std::uint32_t> s_dilate_scratch;
    if (s_dilate_scratch.size() < count)
    {
        s_dilate_scratch.resize(count);
    }
    const std::span<std::uint32_t> temp(s_dilate_scratch.data(), count);
    for (int pass = 0; pass < iterations; ++pass)
    {
        DilateTransparentPass(rgba, temp, w, h);
        std::ranges::copy(temp, rgba.begin());
    }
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

namespace detail
{
using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using ResolveUpscalerFn = const ITextureUpscaler* (*)(TextureScaleAlgo algo) noexcept;
void SetTextureUpscaler(DecodePsxFn decode_fn, ResolveUpscalerFn resolve_fn) noexcept;
} // namespace detail

void RegisterTextureUpscaler() noexcept
{
    detail::SetTextureUpscaler(&DecodePsxRegionToRgba, &FindTextureUpscaler);
}

} // namespace platform::gfx
