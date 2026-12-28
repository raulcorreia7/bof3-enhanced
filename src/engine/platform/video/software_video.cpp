// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.
#include "compat/psx/gpu/video.h"
#include "engine/core/log/log.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/geometry.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/platform/video/sdl/gpu_policy.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
constexpr int kWidth = static_cast<int>(psx::kCanonicalVRAMWidth);
constexpr int kHeight = static_cast<int>(psx::kCanonicalVRAMHeight);
constexpr int kXMask = kWidth - 1;
constexpr int kYMask = kHeight - 1;
constexpr int kByteXMask = (kWidth * 2) - 1;
[[maybe_unused]] constexpr int kSimdWidth = 8;
[[maybe_unused]] constexpr int kSimdWidth16 = 16;
[[maybe_unused]] constexpr int kSimdWidth32 = 32;
[[maybe_unused]] constexpr std::size_t kSimdAlign = 64U;
[[maybe_unused]] constexpr int kSimdModulateShift = 7;
[[maybe_unused]] constexpr int kSimdAllZeroMask = 0xFFFF;
[[maybe_unused]] constexpr int kAvx2PermLo = 0x20;
[[maybe_unused]] constexpr int kAvx2PermHi = 0x31;
constexpr int kBlueChannelShift = 10;
constexpr int kDefaultLines = psx::GPURegisters::kDefaultHeight;
constexpr int kMaxDisplayWidth = 640;
constexpr int kMaxDisplayHeight = 480;
constexpr unsigned kCoordBits = 11U;
constexpr int kMask = 0x8000;
constexpr int kFracBits = 12;
constexpr int kOne = 1 << kFracBits;

constexpr int kChannelBits = 5;
constexpr int kChannelMax = (1 << kChannelBits) - 1;
constexpr int kColorMax = 0xFF;
constexpr int kNeutralTint = 128;
constexpr int kColorDropBits = 3;
constexpr int kModulateShift = 4;
constexpr std::size_t kColorChannels = 3;
constexpr std::size_t kU = 3;
constexpr std::size_t kV = 4;
constexpr std::size_t kAttributeCount = 5;

constexpr unsigned kByteBits = 8U;
constexpr unsigned kHalfShift = 16U;
constexpr unsigned kTopByteShift = 24U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr std::uint32_t kGreenByteMask = 0x0000FF00U;
constexpr int kDitherMask = 3;
constexpr int kDither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};

constexpr int kPageDepthShift = 7;
constexpr int kPageSemiShift = 5;
constexpr int kTwoBitMask = 3;
constexpr int kPageXMask = 0xF;
constexpr int kPageXStep = 64;
constexpr int kPageYBit = 0x10;
constexpr int kPageYStep = 256;
constexpr int kDepth4 = 0;
constexpr int kDepth8 = 1;
constexpr int kDepth16 = 2;
constexpr int kNibbleMask = 0xF;
[[maybe_unused]] constexpr int kByteShiftInt = 3;
constexpr int kClutXMask = 0x3F;
constexpr int kClutXStep = 16;
constexpr int kClutYShift = 6;

constexpr unsigned kOpcodeShift = 24U;
constexpr std::uint32_t kShapeMask = 0x60U;
constexpr std::uint32_t kShapeLine = 0x40U;
constexpr std::uint32_t kShapeRectangle = 0x60U;
constexpr std::uint32_t kShadedBit = 0x10U;
constexpr std::uint32_t kQuadBit = 0x08U;
constexpr std::uint32_t kTexturedBit = 0x04U;
constexpr std::uint32_t kSemiBit = 0x02U;
constexpr std::uint32_t kRawBit = 0x01U;
constexpr unsigned kPolylineShift = 2U;
constexpr unsigned kRectSizeShift = 3U;
constexpr std::uint32_t kTwoBitField = 3U;
constexpr unsigned kTriangleVertices = 3U;
constexpr unsigned kQuadVertices = 4U;
constexpr std::array kRectSizes{0, 1, 8, 16};
constexpr std::uint32_t kTexpageBits = 0x1FFU;
constexpr std::uint32_t kRectWidthMask = 0x3FFU;
constexpr std::uint32_t kRectHeightMask = 0x1FFU;

constexpr int kLineFracBits = 32;
constexpr std::int64_t kLineOne = std::int64_t{1} << kLineFracBits;
constexpr std::int64_t kLineHalf = kLineOne / 2;
constexpr std::int64_t kLineBias = 1024;

constexpr int kRgb24Bytes = 3;
constexpr unsigned kSwRedShift = 16U;
constexpr int kTripleBufferFrames = 3;

using Word = std::uint32_t;
using Pixel = std::uint16_t;
using Attributes = std::array<int, kAttributeCount>;

struct Vertex
{
    int x;
    int y;
    Attributes attributes;
};

struct Paint
{
    bool textured;
    bool raw;
    bool semi;
    bool dither;
    bool shaded;
    int clut;
};

enum class Shape : std::uint8_t
{
    Polygon,
    Line,
    Rectangle,
};

struct Command
{
    Word code;
    Shape shape;
    bool shaded;
    bool textured;
    unsigned line_count;
    unsigned vertices;
};

struct Plane
{
    std::int64_t base;
    std::int64_t dx;
    std::int64_t dy;
};

struct SpanBounds
{
    int y0;
    int y1;
    int left;
    int right;
};

struct SpanColor
{
    std::int64_t r;
    std::int64_t r_dx;
    std::int64_t g;
    std::int64_t g_dx;
    std::int64_t b;
    std::int64_t b_dx;
};

struct SpanUv
{
    std::int64_t u;
    std::int64_t u_dx;
    std::int64_t v;
    std::int64_t v_dx;
};

struct RasterState
{
    const Pixel* vram = nullptr;
    const Pixel* clut_row = nullptr;
    const Pixel* clut_base = nullptr;
    int clut_x = 0;
    int page_x = 0;
    int page_y = 0;
    int keep_u = kColorMax;
    int keep_v = kColorMax;
    int set_u = 0;
    int set_v = 0;
    int set_mask = 0;
    int check_mask = 0;
    int blend_mode = 0;
    int depth = 0;
};

int FloorDiv(int numerator, int denominator) noexcept
{
    return (numerator / denominator) - (numerator % denominator < 0 ? 1 : 0);
}

struct EdgeStepper
{
    int dx = 0;
    int dy = 0;
    int abs_dy = 0;
    int q = 0;
    int r = 0;
    int step_q = 0;
    int step_r = 0;
    int rest = 0;

    void Clip(int& left, int& right) const noexcept
    {
        if (dy < 0)
        {
            left = std::max(left, -q);
        }
        else if (dy > 0)
        {
            right = std::min(right, q);
        }
        else if (rest < 0)
        {
            right = left - 1;
        }
    }

    void Step() noexcept
    {
        if (dy != 0)
        {
            q += step_q;
            r += step_r;
            if (r >= abs_dy)
            {
                r -= abs_dy;
                ++q;
            }
        }
        else
        {
            rest += dx;
        }
    }
};

EdgeStepper MakeEdgeStepper(const Vertex& a, const Vertex& b, int y0) noexcept
{
    EdgeStepper e{};
    e.dx = b.x - a.x;
    e.dy = b.y - a.y;
    const int threshold = (e.dy < 0 || (e.dy == 0 && e.dx > 0)) ? 0 : 1;
    e.rest = (e.dx * (y0 - a.y)) + (e.dy * a.x) - threshold;
    if (e.dy != 0)
    {
        e.abs_dy = std::abs(e.dy);
        e.q = FloorDiv(e.rest, e.abs_dy);
        e.r = e.rest - (e.q * e.abs_dy);
        e.step_q = FloorDiv(e.dx, e.abs_dy);
        e.step_r = e.dx - (e.step_q * e.abs_dy);
    }
    return e;
}

Plane AttributePlane(const Vertex& a, const Vertex& b, const Vertex& c, int area,
                     std::size_t index) noexcept
{
    const auto u = static_cast<std::int64_t>(b.attributes[index] - a.attributes[index]) * kOne;
    const auto v = static_cast<std::int64_t>(c.attributes[index] - a.attributes[index]) * kOne;
    const auto dx = ((u * (c.y - a.y)) - (v * (b.y - a.y))) / area;
    const auto dy = ((v * (b.x - a.x)) - (u * (c.x - a.x))) / area;
    const auto base = (static_cast<std::int64_t>(a.attributes[index]) * kOne) + (kOne / 2) -
                      (a.x * dx) - (a.y * dy);
    return {base, dx, dy};
}

int OrderTriangle(Vertex& a, Vertex& b, Vertex& c) noexcept
{
    if (std::pair{b.x, b.y} < std::pair{a.x, a.y})
    {
        std::swap(a, b);
    }
    if (std::pair{c.x, c.y} < std::pair{a.x, a.y})
    {
        std::swap(a, c);
    }
    const int area = ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
    if (area < 0)
    {
        std::swap(b, c);
    }
    return std::abs(area);
}

inline int BlendChannel(int mode, int back, int front) noexcept
{
    switch (mode)
    {
    case 0:
        return (back + front) >> 1;
    case 1:
        return std::min(kChannelMax, back + front);
    case 2:
        return std::max(0, back - front);
    default:
        return std::min(kChannelMax, back + (front >> 2));
    }
}

inline Pixel BlendRgb(int mode, Pixel dest, int r5, int g5, int b5, int mask_bits) noexcept
{
    const int br = dest & kChannelMax;
    const int bg = (dest >> kChannelBits) & kChannelMax;
    const int bb = (dest >> (2 * kChannelBits)) & kChannelMax;
    const int nr = BlendChannel(mode, br, r5);
    const int ng = BlendChannel(mode, bg, g5);
    const int nb = BlendChannel(mode, bb, b5);
    return static_cast<Pixel>(mask_bits | nr | (ng << kChannelBits) | (nb << (2 * kChannelBits)));
}

inline Pixel PackRgb5(int r5, int g5, int b5, int mask_bits) noexcept
{
    return static_cast<Pixel>(mask_bits | r5 | (g5 << kChannelBits) | (b5 << (2 * kChannelBits)));
}

inline int ClampTo5(int value) noexcept
{
    return std::clamp(value, 0, kColorMax) >> kColorDropBits;
}

inline bool IsNeutralTint(const Attributes& attr) noexcept
{
    return attr[0] == kNeutralTint && attr[1] == kNeutralTint && attr[2] == kNeutralTint;
}

Word ExpandChannel(Word channel) noexcept
{
    return (channel << kColorDropBits) | (channel >> 2U);
}

Word ExpandRgb5551(Pixel p) noexcept
{
    const Word w = p;
    const Word r = w & static_cast<Word>(kChannelMax);
    const Word g = (w >> kChannelBits) & static_cast<Word>(kChannelMax);
    const Word b = (w >> (2 * kChannelBits)) & static_cast<Word>(kChannelMax);
    return (ExpandChannel(r) << kSwRedShift) | (ExpandChannel(g) << kByteBits) | ExpandChannel(b);
}

Pixel PackColor(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept
{
    return static_cast<Pixel>((r >> kColorDropBits) | ((g >> kColorDropBits) << kChannelBits) |
                              ((b >> kColorDropBits) << (2 * kChannelBits)));
}

std::size_t Address(int x, int y) noexcept
{
    return (static_cast<std::size_t>(y & kYMask) * psx::kCanonicalVRAMWidth) +
           static_cast<std::size_t>(x & kXMask);
}

std::int64_t LineStep(std::int64_t delta, int steps) noexcept
{
    if (steps == 0)
    {
        return 0;
    }
    return ((delta * kLineOne) + (delta < 0 ? 1 - steps : steps - 1)) / steps;
}

template <typename Fn> void DispatchBool(bool flag, Fn&& fn)
{
    if (flag)
    {
        fn.template operator()<true>();
    }
    else
    {
        fn.template operator()<false>();
    }
}

template <typename Fn> void DispatchDepth(int depth, Fn&& fn)
{
    if (depth == kDepth4)
    {
        fn.template operator()<kDepth4>();
    }
    else if (depth == kDepth8)
    {
        fn.template operator()<kDepth8>();
    }
    else
    {
        fn.template operator()<kDepth16>();
    }
}

template <int Depth>
inline Pixel SampleTexelRow(const RasterState& st, const Pixel* tex_row, int u_raw) noexcept
{
    const int u = (u_raw & st.keep_u) | st.set_u;
    if constexpr (Depth == kDepth4)
    {
        const int packed = tex_row[(st.page_x + (u >> 2)) & kXMask];
        const int index = (packed >> ((u & kTwoBitMask) << 2)) & kNibbleMask;
        return st.clut_base[index];
    }
    else if constexpr (Depth == kDepth8)
    {
        const auto* row_bytes = reinterpret_cast<const std::uint8_t*>(tex_row);
        const int index = row_bytes[((st.page_x << 1) + u) & kByteXMask];
        return st.clut_row[(st.clut_x + index) & kXMask];
    }
    else
    {
        return tex_row[(st.page_x + u) & kXMask];
    }
}

template <int Depth> inline Pixel SampleTexel(const RasterState& st, int u_raw, int v_raw) noexcept
{
    const int v = (v_raw & st.keep_v) | st.set_v;
    const Pixel* tex_row =
        st.vram + (static_cast<std::size_t>((st.page_y + v) & kYMask) * psx::kCanonicalVRAMWidth);
    return SampleTexelRow<Depth>(st, tex_row, u_raw);
}

inline void WriteSolidSpan(Pixel* row, int start, int end, Pixel solid, int check_mask) noexcept
{
    if (check_mask == 0)
    {
        std::fill_n(row + start, end - start + 1, solid);
        return;
    }
    for (int x = start; x <= end; ++x)
    {
        if ((row[x] & check_mask) == 0)
        {
            row[x] = solid;
        }
    }
}

template <bool Semi>
inline void StoreRawTexel(Pixel& dest, Pixel texel, const RasterState& st, int mask_bits) noexcept
{
    if constexpr (Semi)
    {
        if ((texel & kMask) != 0)
        {
            dest = BlendRgb(st.blend_mode, dest, texel & kChannelMax,
                            (texel >> kChannelBits) & kChannelMax,
                            (texel >> (2 * kChannelBits)) & kChannelMax, mask_bits);
            return;
        }
    }
    dest = static_cast<Pixel>(texel | st.set_mask);
}

template <bool Raw, bool Semi, bool Dither>
inline void ShadeAndStoreTexel(Pixel& dest, Pixel texel, int r, int g, int b, int dither,
                               const RasterState& st) noexcept
{
    const int mask_bits = st.set_mask | (texel & kMask);
    if constexpr (Raw)
    {
        StoreRawTexel<Semi>(dest, texel, st, mask_bits);
    }
    else
    {
        const int d = Dither ? dither : 0;
        const int r5 = ClampTo5((((texel & kChannelMax) * r) >> kModulateShift) + d);
        const int g5 =
            ClampTo5(((((texel >> kChannelBits) & kChannelMax) * g) >> kModulateShift) + d);
        const int b5 =
            ClampTo5(((((texel >> (2 * kChannelBits)) & kChannelMax) * b) >> kModulateShift) + d);
        if constexpr (Semi)
        {
            if ((texel & kMask) != 0)
            {
                dest = BlendRgb(st.blend_mode, dest, r5, g5, b5, mask_bits);
                return;
            }
        }
        dest = PackRgb5(r5, g5, b5, mask_bits);
    }
}

struct ColorPlanes
{
    Plane r{};
    Plane g{};
    Plane b{};
};

template <bool Shaded>
ColorPlanes MakeColorPlanes(const Vertex& a, const Vertex& b, const Vertex& c, int area) noexcept
{
    if constexpr (!Shaded)
    {
        return {};
    }
    else
    {
        return {
            .r = AttributePlane(a, b, c, area, 0),
            .g = AttributePlane(a, b, c, area, 1),
            .b = AttributePlane(a, b, c, area, 2),
        };
    }
}

template <bool Shaded>
SpanColor EvalSpanColor(const ColorPlanes& planes, const Vertex& a, int start, int y) noexcept
{
    if constexpr (!Shaded)
    {
        return {
            .r = a.attributes[0],
            .r_dx = 0,
            .g = a.attributes[1],
            .g_dx = 0,
            .b = a.attributes[2],
            .b_dx = 0,
        };
    }
    else
    {
        return {
            .r = planes.r.base + (planes.r.dx * start) + (planes.r.dy * y),
            .r_dx = planes.r.dx,
            .g = planes.g.base + (planes.g.dx * start) + (planes.g.dy * y),
            .g_dx = planes.g.dx,
            .b = planes.b.base + (planes.b.dx * start) + (planes.b.dy * y),
            .b_dx = planes.b.dx,
        };
    }
}

template <bool Shaded> int ColorChannelAt(std::int64_t value) noexcept
{
    if constexpr (Shaded)
    {
        return static_cast<int>(value >> kFracBits);
    }
    else
    {
        return static_cast<int>(value);
    }
}

template <bool Shaded> void StepSpanColor(SpanColor& color) noexcept
{
    if constexpr (Shaded)
    {
        color.r += color.r_dx;
        color.g += color.g_dx;
        color.b += color.b_dx;
    }
}

template <bool Dither> int DitherAt(const int* dither_row, int x) noexcept
{
    if constexpr (Dither)
    {
        return dither_row[x & kDitherMask];
    }
    else
    {
        return 0;
    }
}

struct SimdKernels
{
    using ShadeFlatSpanFn = void (*)(Pixel* dst, const Pixel* texels, int count, int r, int g,
                                     int b, int set_mask) noexcept;
    using ExpandRow15Fn = void (*)(Word* dst, const Pixel* src, int w) noexcept;
    const char* name = "scalar";
    ShadeFlatSpanFn shade_flat = nullptr;
    ExpandRow15Fn expand_row15 = nullptr;
};

void ShadeFlatSpanScalar(Pixel* dst, const Pixel* texels, int count, int r, int g, int b,
                         int set_mask) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        const Pixel texel = texels[i];
        if (texel != 0)
        {
            const int mask_bits = set_mask | (texel & kMask);
            const int r5 = std::min(((texel & kChannelMax) * r) >> kSimdModulateShift, kChannelMax);
            const int g5 = std::min(
                (((texel >> kChannelBits) & kChannelMax) * g) >> kSimdModulateShift, kChannelMax);
            const int b5 =
                std::min((((texel >> kBlueChannelShift) & kChannelMax) * b) >> kSimdModulateShift,
                         kChannelMax);
            dst[i] = PackRgb5(r5, g5, b5, mask_bits);
        }
    }
}

void ExpandRow15Scalar(Word* dst, const Pixel* src, int w) noexcept
{
    for (int i = 0; i < w; ++i)
    {
        dst[i] = ExpandRgb5551(src[i]);
    }
}

#if defined(__SSE2__)
void ShadeFlatSpanSse2(Pixel* dst, const Pixel* texels, int count, int r, int g, int b,
                       int set_mask) noexcept
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i c31 = _mm_set1_epi16(static_cast<short>(kChannelMax));
    const __m128i vr = _mm_set1_epi16(static_cast<short>(r));
    const __m128i vg = _mm_set1_epi16(static_cast<short>(g));
    const __m128i vb = _mm_set1_epi16(static_cast<short>(b));
    const __m128i vmask = _mm_set1_epi16(static_cast<short>(kMask));
    const __m128i vset = _mm_set1_epi16(static_cast<short>(set_mask));
    int i = 0;
    for (; i + kSimdWidth <= count; i += kSimdWidth)
    {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(texels + i));
        const __m128i zmask = _mm_cmpeq_epi16(v, zero);
        const int zbits = _mm_movemask_epi8(zmask);
        if (zbits == kSimdAllZeroMask)
        {
            continue;
        }
        const __m128i r5 = _mm_min_epi16(
            _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(v, c31), vr), kSimdModulateShift), c31);
        const __m128i g5 = _mm_min_epi16(
            _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(v, kChannelBits), c31), vg),
                           kSimdModulateShift),
            c31);
        const __m128i b5 = _mm_min_epi16(
            _mm_srli_epi16(
                _mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(v, kBlueChannelShift), c31), vb),
                kSimdModulateShift),
            c31);
        const __m128i packed =
            _mm_or_si128(_mm_or_si128(r5, _mm_slli_epi16(g5, kChannelBits)),
                         _mm_or_si128(_mm_slli_epi16(b5, kBlueChannelShift),
                                      _mm_or_si128(_mm_and_si128(v, vmask), vset)));
        if (zbits == 0)
        {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), packed);
            continue;
        }
        const __m128i cur = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i),
                         _mm_or_si128(_mm_and_si128(zmask, cur), _mm_andnot_si128(zmask, packed)));
    }
    if (i < count)
    {
        ShadeFlatSpanScalar(dst + i, texels + i, count - i, r, g, b, set_mask);
    }
}

void ExpandRow15Sse2(Word* dst, const Pixel* src, int w) noexcept
{
    const __m128i c31 = _mm_set1_epi16(static_cast<short>(kChannelMax));
    int i = 0;
    for (; i + kSimdWidth <= w; i += kSimdWidth)
    {
        const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i r5 = _mm_and_si128(p, c31);
        const __m128i g5 = _mm_and_si128(_mm_srli_epi16(p, kChannelBits), c31);
        const __m128i b5 = _mm_and_si128(_mm_srli_epi16(p, kBlueChannelShift), c31);
        const __m128i r8 = _mm_or_si128(_mm_slli_epi16(r5, kColorDropBits), _mm_srli_epi16(r5, 2));
        const __m128i g8 = _mm_or_si128(_mm_slli_epi16(g5, kColorDropBits), _mm_srli_epi16(g5, 2));
        const __m128i b8 = _mm_or_si128(_mm_slli_epi16(b5, kColorDropBits), _mm_srli_epi16(b5, 2));
        const __m128i bg = _mm_or_si128(b8, _mm_slli_epi16(g8, static_cast<int>(kByteBits)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_unpacklo_epi16(bg, r8));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + (kSimdWidth / 2)),
                         _mm_unpackhi_epi16(bg, r8));
    }
    if (i < w)
    {
        ExpandRow15Scalar(dst + i, src + i, w - i);
    }
}

  #if defined(__GNUC__) || defined(__clang__)
__attribute__((target("sse4.1"))) void ShadeFlatSpanSse41(Pixel* dst, const Pixel* texels,
                                                          int count, int r, int g, int b,
                                                          int set_mask) noexcept
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i c31 = _mm_set1_epi16(static_cast<short>(kChannelMax));
    const __m128i vr = _mm_set1_epi16(static_cast<short>(r));
    const __m128i vg = _mm_set1_epi16(static_cast<short>(g));
    const __m128i vb = _mm_set1_epi16(static_cast<short>(b));
    const __m128i vmask = _mm_set1_epi16(static_cast<short>(kMask));
    const __m128i vset = _mm_set1_epi16(static_cast<short>(set_mask));
    int i = 0;
    for (; i + kSimdWidth <= count; i += kSimdWidth)
    {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(texels + i));
        const __m128i zmask = _mm_cmpeq_epi16(v, zero);
        const int zbits = _mm_movemask_epi8(zmask);
        if (zbits == kSimdAllZeroMask)
        {
            continue;
        }
        const __m128i r5 = _mm_min_epi16(
            _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(v, c31), vr), kSimdModulateShift), c31);
        const __m128i g5 = _mm_min_epi16(
            _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(v, kChannelBits), c31), vg),
                           kSimdModulateShift),
            c31);
        const __m128i b5 = _mm_min_epi16(
            _mm_srli_epi16(
                _mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(v, kBlueChannelShift), c31), vb),
                kSimdModulateShift),
            c31);
        const __m128i packed =
            _mm_or_si128(_mm_or_si128(r5, _mm_slli_epi16(g5, kChannelBits)),
                         _mm_or_si128(_mm_slli_epi16(b5, kBlueChannelShift),
                                      _mm_or_si128(_mm_and_si128(v, vmask), vset)));
        if (zbits == 0)
        {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), packed);
            continue;
        }
        const __m128i cur = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_blendv_epi8(packed, cur, zmask));
    }
    if (i < count)
    {
        ShadeFlatSpanScalar(dst + i, texels + i, count - i, r, g, b, set_mask);
    }
}

__attribute__((target("avx2"))) void ShadeFlatSpanAvx2(Pixel* dst, const Pixel* texels, int count,
                                                       int r, int g, int b, int set_mask) noexcept
{
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c31 = _mm256_set1_epi16(static_cast<short>(kChannelMax));
    const __m256i vr = _mm256_set1_epi16(static_cast<short>(r));
    const __m256i vg = _mm256_set1_epi16(static_cast<short>(g));
    const __m256i vb = _mm256_set1_epi16(static_cast<short>(b));
    const __m256i vmask = _mm256_set1_epi16(static_cast<short>(kMask));
    const __m256i vset = _mm256_set1_epi16(static_cast<short>(set_mask));
    int i = 0;
    for (; i + kSimdWidth16 <= count; i += kSimdWidth16)
    {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(texels + i));
        const __m256i zmask = _mm256_cmpeq_epi16(v, zero);
        const int zbits = _mm256_movemask_epi8(zmask);
        if (zbits == -1)
        {
            continue;
        }
        const __m256i r5 = _mm256_min_epi16(
            _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_and_si256(v, c31), vr), kSimdModulateShift),
            c31);
        const __m256i g5 = _mm256_min_epi16(
            _mm256_srli_epi16(
                _mm256_mullo_epi16(_mm256_and_si256(_mm256_srli_epi16(v, kChannelBits), c31), vg),
                kSimdModulateShift),
            c31);
        const __m256i b5 = _mm256_min_epi16(
            _mm256_srli_epi16(
                _mm256_mullo_epi16(_mm256_and_si256(_mm256_srli_epi16(v, kBlueChannelShift), c31),
                                   vb),
                kSimdModulateShift),
            c31);
        const __m256i packed =
            _mm256_or_si256(_mm256_or_si256(r5, _mm256_slli_epi16(g5, kChannelBits)),
                            _mm256_or_si256(_mm256_slli_epi16(b5, kBlueChannelShift),
                                            _mm256_or_si256(_mm256_and_si256(v, vmask), vset)));
        if (zbits == 0)
        {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), packed);
            continue;
        }
        const __m256i cur = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i),
                            _mm256_blendv_epi8(packed, cur, zmask));
    }
    if (i < count)
    {
        ShadeFlatSpanSse41(dst + i, texels + i, count - i, r, g, b, set_mask);
    }
}

__attribute__((target("avx2"))) void ExpandRow15Avx2(Word* dst, const Pixel* src, int w) noexcept
{
    const __m256i c31 = _mm256_set1_epi16(static_cast<short>(kChannelMax));
    int i = 0;
    for (; i + kSimdWidth16 <= w; i += kSimdWidth16)
    {
        const __m256i p = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i));
        const __m256i r5 = _mm256_and_si256(p, c31);
        const __m256i g5 = _mm256_and_si256(_mm256_srli_epi16(p, kChannelBits), c31);
        const __m256i b5 = _mm256_and_si256(_mm256_srli_epi16(p, kBlueChannelShift), c31);
        const __m256i r8 =
            _mm256_or_si256(_mm256_slli_epi16(r5, kColorDropBits), _mm256_srli_epi16(r5, 2));
        const __m256i g8 =
            _mm256_or_si256(_mm256_slli_epi16(g5, kColorDropBits), _mm256_srli_epi16(g5, 2));
        const __m256i b8 =
            _mm256_or_si256(_mm256_slli_epi16(b5, kColorDropBits), _mm256_srli_epi16(b5, 2));
        const __m256i bg = _mm256_or_si256(b8, _mm256_slli_epi16(g8, static_cast<int>(kByteBits)));
        const __m256i ulo = _mm256_unpacklo_epi16(bg, r8);
        const __m256i uhi = _mm256_unpackhi_epi16(bg, r8);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i),
                            _mm256_permute2x128_si256(ulo, uhi, kAvx2PermLo));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + kSimdWidth),
                            _mm256_permute2x128_si256(ulo, uhi, kAvx2PermHi));
    }
    if (i < w)
    {
        ExpandRow15Sse2(dst + i, src + i, w - i);
    }
}

__attribute__((target("avx512f,avx512bw"))) void ShadeFlatSpanAvx512(Pixel* dst,
                                                                     const Pixel* texels, int count,
                                                                     int r, int g, int b,
                                                                     int set_mask) noexcept
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i c31 = _mm512_set1_epi16(static_cast<short>(kChannelMax));
    const __m512i vr = _mm512_set1_epi16(static_cast<short>(r));
    const __m512i vg = _mm512_set1_epi16(static_cast<short>(g));
    const __m512i vb = _mm512_set1_epi16(static_cast<short>(b));
    const __m512i vmask = _mm512_set1_epi16(static_cast<short>(kMask));
    const __m512i vset = _mm512_set1_epi16(static_cast<short>(set_mask));
    int i = 0;
    for (; i + kSimdWidth32 <= count; i += kSimdWidth32)
    {
        const __m512i v = _mm512_loadu_si512(texels + i);
        const __mmask32 nz = _mm512_cmpneq_epu16_mask(v, zero);
        if (nz == 0U)
        {
            continue;
        }
        const __m512i r5 = _mm512_min_epi16(
            _mm512_srli_epi16(_mm512_mullo_epi16(_mm512_and_si512(v, c31), vr), kSimdModulateShift),
            c31);
        const __m512i g5 = _mm512_min_epi16(
            _mm512_srli_epi16(
                _mm512_mullo_epi16(_mm512_and_si512(_mm512_srli_epi16(v, kChannelBits), c31), vg),
                kSimdModulateShift),
            c31);
        const __m512i b5 = _mm512_min_epi16(
            _mm512_srli_epi16(
                _mm512_mullo_epi16(_mm512_and_si512(_mm512_srli_epi16(v, kBlueChannelShift), c31),
                                   vb),
                kSimdModulateShift),
            c31);
        const __m512i packed =
            _mm512_or_si512(_mm512_or_si512(r5, _mm512_slli_epi16(g5, kChannelBits)),
                            _mm512_or_si512(_mm512_slli_epi16(b5, kBlueChannelShift),
                                            _mm512_or_si512(_mm512_and_si512(v, vmask), vset)));
        _mm512_mask_storeu_epi16(dst + i, nz, packed);
    }
    if (i < count)
    {
        ShadeFlatSpanAvx2(dst + i, texels + i, count - i, r, g, b, set_mask);
    }
}
  #endif

SimdKernels SelectSimdKernels() noexcept
{
  #if defined(__GNUC__) || defined(__clang__)
    if (SDL_HasAVX512F() && __builtin_cpu_supports("avx512bw"))
    {
        return {"avx512bw", &ShadeFlatSpanAvx512, &ExpandRow15Avx2};
    }
    if (SDL_HasAVX2())
    {
        return {"avx2", &ShadeFlatSpanAvx2, &ExpandRow15Avx2};
    }
    if (SDL_HasSSE41())
    {
        return {"sse4.1", &ShadeFlatSpanSse41, &ExpandRow15Sse2};
    }
  #endif
    return {"sse2", &ShadeFlatSpanSse2, &ExpandRow15Sse2};
}
#elif defined(__ARM_NEON)
void ShadeFlatSpanNeon(Pixel* dst, const Pixel* texels, int count, int r, int g, int b,
                       int set_mask) noexcept
{
    const uint16x8_t zero = vdupq_n_u16(0);
    const uint16x8_t c31 = vdupq_n_u16(static_cast<Pixel>(kChannelMax));
    const uint16x8_t vr = vdupq_n_u16(static_cast<Pixel>(r));
    const uint16x8_t vg = vdupq_n_u16(static_cast<Pixel>(g));
    const uint16x8_t vb = vdupq_n_u16(static_cast<Pixel>(b));
    const uint16x8_t vmask = vdupq_n_u16(static_cast<Pixel>(kMask));
    const uint16x8_t vset = vdupq_n_u16(static_cast<Pixel>(set_mask));
    int i = 0;
    for (; i + kSimdWidth <= count; i += kSimdWidth)
    {
        const uint16x8_t v = vld1q_u16(texels + i);
        const uint16x8_t zmask = vceqq_u16(v, zero);
        const uint16x8_t r5 =
            vminq_u16(vshrq_n_u16(vmulq_u16(vandq_u16(v, c31), vr), kSimdModulateShift), c31);
        const uint16x8_t g5 =
            vminq_u16(vshrq_n_u16(vmulq_u16(vandq_u16(vshrq_n_u16(v, kChannelBits), c31), vg),
                                  kSimdModulateShift),
                      c31);
        const uint16x8_t b5 =
            vminq_u16(vshrq_n_u16(vmulq_u16(vandq_u16(vshrq_n_u16(v, kBlueChannelShift), c31), vb),
                                  kSimdModulateShift),
                      c31);
        const uint16x8_t packed = vorrq_u16(
            vorrq_u16(r5, vshlq_n_u16(g5, kChannelBits)),
            vorrq_u16(vshlq_n_u16(b5, kBlueChannelShift), vorrq_u16(vandq_u16(v, vmask), vset)));
        vst1q_u16(dst + i, vbslq_u16(zmask, vld1q_u16(dst + i), packed));
    }
    if (i < count)
    {
        ShadeFlatSpanScalar(dst + i, texels + i, count - i, r, g, b, set_mask);
    }
}

void ExpandRow15Neon(Word* dst, const Pixel* src, int w) noexcept
{
    const uint16x8_t c31 = vdupq_n_u16(static_cast<Pixel>(kChannelMax));
    int i = 0;
    for (; i + kSimdWidth <= w; i += kSimdWidth)
    {
        const uint16x8_t p = vld1q_u16(src + i);
        const uint16x8_t r5 = vandq_u16(p, c31);
        const uint16x8_t g5 = vandq_u16(vshrq_n_u16(p, kChannelBits), c31);
        const uint16x8_t b5 = vandq_u16(vshrq_n_u16(p, kBlueChannelShift), c31);
        const uint16x8_t r8 = vorrq_u16(vshlq_n_u16(r5, kColorDropBits), vshrq_n_u16(r5, 2));
        const uint16x8_t g8 = vorrq_u16(vshlq_n_u16(g5, kColorDropBits), vshrq_n_u16(g5, 2));
        const uint16x8_t b8 = vorrq_u16(vshlq_n_u16(b5, kColorDropBits), vshrq_n_u16(b5, 2));
        const uint16x8_t bg = vorrq_u16(b8, vshlq_n_u16(g8, static_cast<int>(kByteBits)));
        const uint16x8x2_t zipped = vzipq_u16(bg, r8);
        vst1q_u32(dst + i, vreinterpretq_u32_u16(zipped.val[0]));
        vst1q_u32(dst + i + (kSimdWidth / 2), vreinterpretq_u32_u16(zipped.val[1]));
    }
    if (i < w)
    {
        ExpandRow15Scalar(dst + i, src + i, w - i);
    }
}

SimdKernels SelectSimdKernels() noexcept
{
    if (SDL_HasNEON())
    {
        return {"neon", &ShadeFlatSpanNeon, &ExpandRow15Neon};
    }
    return {"scalar", &ShadeFlatSpanScalar, &ExpandRow15Scalar};
}
#else
SimdKernels SelectSimdKernels() noexcept
{
    return {"scalar", &ShadeFlatSpanScalar, &ExpandRow15Scalar};
}
#endif

const SimdKernels& ActiveSimdKernels() noexcept
{
    static const SimdKernels s_kernels = SelectSimdKernels();
    return s_kernels;
}

template <int Depth>
void DrawFlatOpaqueTexturedSpan(Pixel* dst_row, int start, int end, const RasterState& st, int r,
                                int g, int b, SpanUv uv) noexcept
{
    const int count = end - start + 1;
    alignas(kSimdAlign) std::array<Pixel, psx::kCanonicalVRAMWidth> texels;
    for (int i = 0; i < count; ++i)
    {
        texels[static_cast<std::size_t>(i)] = SampleTexel<Depth>(
            st, static_cast<int>(uv.u >> kFracBits), static_cast<int>(uv.v >> kFracBits));
        uv.u += uv.u_dx;
        uv.v += uv.v_dx;
    }
    ActiveSimdKernels().shade_flat(dst_row + start, texels.data(), count, r, g, b, st.set_mask);
}

template <int Depth, bool Raw, bool Semi, bool Dither, bool Shaded>
void DrawTexturedSpanConstV(Pixel* dst_row, int start, int end, const int* dither_row,
                            const RasterState& st, SpanColor color, SpanUv uv) noexcept
{
    const int check = st.check_mask;
    const int v = (static_cast<int>(uv.v >> kFracBits) & st.keep_v) | st.set_v;
    const Pixel* tex_row =
        st.vram + (static_cast<std::size_t>((st.page_y + v) & kYMask) * psx::kCanonicalVRAMWidth);
    for (int x = start; x <= end; ++x)
    {
        Pixel& dest = dst_row[x];
        if (check == 0 || (dest & check) == 0)
        {
            const Pixel texel =
                SampleTexelRow<Depth>(st, tex_row, static_cast<int>(uv.u >> kFracBits));
            if (texel != 0)
            {
                ShadeAndStoreTexel<Raw, Semi, Dither>(
                    dest, texel, ColorChannelAt<Shaded>(color.r), ColorChannelAt<Shaded>(color.g),
                    ColorChannelAt<Shaded>(color.b), DitherAt<Dither>(dither_row, x), st);
            }
        }
        uv.u += uv.u_dx;
        StepSpanColor<Shaded>(color);
    }
}

template <int Depth, bool Raw, bool Semi, bool Dither, bool Shaded>
void DrawTexturedSpan(Pixel* dst_row, int start, int end, const int* dither_row,
                      const RasterState& st, SpanColor color, SpanUv uv) noexcept
{
    if (uv.v_dx == 0)
    {
        DrawTexturedSpanConstV<Depth, Raw, Semi, Dither, Shaded>(dst_row, start, end, dither_row,
                                                                 st, color, uv);
        return;
    }
    if constexpr (!Raw && !Semi && !Dither && !Shaded)
    {
        if (st.check_mask == 0)
        {
            DrawFlatOpaqueTexturedSpan<Depth>(dst_row, start, end, st, static_cast<int>(color.r),
                                              static_cast<int>(color.g), static_cast<int>(color.b),
                                              uv);
            return;
        }
    }
    const int check = st.check_mask;
    for (int x = start; x <= end; ++x)
    {
        Pixel& dest = dst_row[x];
        if (check == 0 || (dest & check) == 0)
        {
            const Pixel texel = SampleTexel<Depth>(st, static_cast<int>(uv.u >> kFracBits),
                                                   static_cast<int>(uv.v >> kFracBits));
            if (texel != 0)
            {
                ShadeAndStoreTexel<Raw, Semi, Dither>(
                    dest, texel, ColorChannelAt<Shaded>(color.r), ColorChannelAt<Shaded>(color.g),
                    ColorChannelAt<Shaded>(color.b), DitherAt<Dither>(dither_row, x), st);
            }
        }
        uv.u += uv.u_dx;
        uv.v += uv.v_dx;
        StepSpanColor<Shaded>(color);
    }
}

template <bool Semi>
inline void StoreUntexturedPixel(Pixel& dest, int r5, int g5, int b5,
                                 const RasterState& st) noexcept
{
    if constexpr (Semi)
    {
        dest = BlendRgb(st.blend_mode, dest, r5, g5, b5, st.set_mask);
    }
    else
    {
        dest = PackRgb5(r5, g5, b5, st.set_mask);
    }
}

template <bool Semi, bool Dither, bool Shaded>
void DrawUntexturedSpan(Pixel* dst_row, int start, int end, const int* dither_row,
                        const RasterState& st, SpanColor color) noexcept
{
    if constexpr (!Semi && !Dither && !Shaded)
    {
        const Pixel solid =
            PackRgb5(ClampTo5(static_cast<int>(color.r)), ClampTo5(static_cast<int>(color.g)),
                     ClampTo5(static_cast<int>(color.b)), st.set_mask);
        WriteSolidSpan(dst_row, start, end, solid, st.check_mask);
    }
    else
    {
        const int check = st.check_mask;
        for (int x = start; x <= end; ++x)
        {
            Pixel& dest = dst_row[x];
            if (check == 0 || (dest & check) == 0)
            {
                const int d = DitherAt<Dither>(dither_row, x);
                const int r5 = ClampTo5(ColorChannelAt<Shaded>(color.r) + d);
                const int g5 = ClampTo5(ColorChannelAt<Shaded>(color.g) + d);
                const int b5 = ClampTo5(ColorChannelAt<Shaded>(color.b) + d);
                StoreUntexturedPixel<Semi>(dest, r5, g5, b5, st);
            }
            StepSpanColor<Shaded>(color);
        }
    }
}

template <int Depth, bool Raw, bool Semi>
void DrawTexturedRectRow(Pixel* dst_row, int x0, int x1, const Pixel* tex_row, int u, int du,
                         const Attributes& attr, const RasterState& st) noexcept
{
    const int check = st.check_mask;
    for (int x = x0; x <= x1; ++x, u += du)
    {
        Pixel& dest = dst_row[x];
        if (check != 0 && (dest & check) != 0)
        {
            continue;
        }
        const Pixel texel = SampleTexelRow<Depth>(st, tex_row, u);
        if (texel != 0)
        {
            ShadeAndStoreTexel<Raw, Semi, false>(dest, texel, attr[0], attr[1], attr[2], 0, st);
        }
    }
}

template <int Depth, bool Raw, bool Semi, bool Dither, bool Shaded>
void RasterTexturedTriangle(Pixel* vram, const Vertex& a, const Vertex& b, const Vertex& c,
                            int area, const SpanBounds& bounds, const RasterState& st) noexcept
{
    const Plane u_plane = AttributePlane(a, b, c, area, kU);
    const Plane v_plane = AttributePlane(a, b, c, area, kV);
    const ColorPlanes colors = MakeColorPlanes<Shaded>(a, b, c, area);
    EdgeStepper e0 = MakeEdgeStepper(a, b, bounds.y0);
    EdgeStepper e1 = MakeEdgeStepper(b, c, bounds.y0);
    EdgeStepper e2 = MakeEdgeStepper(c, a, bounds.y0);
    for (int y = bounds.y0; y <= bounds.y1; ++y)
    {
        int start = bounds.left;
        int end = bounds.right;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start <= end)
        {
            Pixel* dst_row = vram + (static_cast<std::size_t>(y) * psx::kCanonicalVRAMWidth);
            const SpanUv uv{.u = u_plane.base + (u_plane.dx * start) + (u_plane.dy * y),
                            .u_dx = u_plane.dx,
                            .v = v_plane.base + (v_plane.dx * start) + (v_plane.dy * y),
                            .v_dx = v_plane.dx};
            DrawTexturedSpan<Depth, Raw, Semi, Dither, Shaded>(
                dst_row, start, end, kDither[y & kDitherMask], st,
                EvalSpanColor<Shaded>(colors, a, start, y), uv);
        }
        e0.Step();
        e1.Step();
        e2.Step();
    }
}

template <bool Semi, bool Dither, bool Shaded>
void RasterUntexturedTriangle(Pixel* vram, const Vertex& a, const Vertex& b, const Vertex& c,
                              int area, const SpanBounds& bounds, const RasterState& st) noexcept
{
    const ColorPlanes colors = MakeColorPlanes<Shaded>(a, b, c, area);
    EdgeStepper e0 = MakeEdgeStepper(a, b, bounds.y0);
    EdgeStepper e1 = MakeEdgeStepper(b, c, bounds.y0);
    EdgeStepper e2 = MakeEdgeStepper(c, a, bounds.y0);
    for (int y = bounds.y0; y <= bounds.y1; ++y)
    {
        int start = bounds.left;
        int end = bounds.right;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start <= end)
        {
            Pixel* dst_row = vram + (static_cast<std::size_t>(y) * psx::kCanonicalVRAMWidth);
            DrawUntexturedSpan<Semi, Dither, Shaded>(dst_row, start, end, kDither[y & kDitherMask],
                                                     st,
                                                     EvalSpanColor<Shaded>(colors, a, start, y));
        }
        e0.Step();
        e1.Step();
        e2.Step();
    }
}

void DispatchTexturedTriangle(Pixel* vram, const Vertex& a, const Vertex& b, const Vertex& c,
                              int area, const SpanBounds& bounds, const Paint& paint,
                              const RasterState& st) noexcept
{
    DispatchDepth(
        st.depth,
        [&]<int Depth>()
        {
            const bool effective_raw =
                paint.raw || (!paint.shaded && !paint.dither && IsNeutralTint(a.attributes));
            if (effective_raw)
            {
                DispatchBool(paint.semi,
                             [&]<bool Semi>()
                             {
                                 RasterTexturedTriangle<Depth, true, Semi, false, false>(
                                     vram, a, b, c, area, bounds, st);
                             });
                return;
            }
            DispatchBool(
                paint.semi,
                [&]<bool Semi>()
                {
                    DispatchBool(
                        paint.dither,
                        [&]<bool Dither>()
                        {
                            DispatchBool(
                                paint.shaded,
                                [&]<bool Shaded>()
                                {
                                    RasterTexturedTriangle<Depth, false, Semi, Dither, Shaded>(
                                        vram, a, b, c, area, bounds, st);
                                });
                        });
                });
        });
}

void DispatchUntexturedTriangle(Pixel* vram, const Vertex& a, const Vertex& b, const Vertex& c,
                                int area, const SpanBounds& bounds, const Paint& paint,
                                const RasterState& st) noexcept
{
    DispatchBool(paint.semi,
                 [&]<bool Semi>()
                 {
                     DispatchBool(paint.dither,
                                  [&]<bool Dither>()
                                  {
                                      DispatchBool(
                                          paint.shaded,
                                          [&]<bool Shaded>()
                                          {
                                              RasterUntexturedTriangle<Semi, Dither, Shaded>(
                                                  vram, a, b, c, area, bounds, st);
                                          });
                                  });
                 });
}

Command DecodeCommand(Word code)
{
    Command cmd{.code = code,
                .shape = Shape::Polygon,
                .shaded = false,
                .textured = false,
                .line_count = 0U,
                .vertices = 0U};
    if ((code & kShapeMask) == kShapeLine)
    {
        cmd.shape = Shape::Line;
    }
    else if ((code & kShapeMask) == kShapeRectangle)
    {
        cmd.shape = Shape::Rectangle;
    }
    cmd.shaded = cmd.shape != Shape::Rectangle && (code & kShadedBit) != 0U;
    cmd.textured = cmd.shape != Shape::Line && (code & kTexturedBit) != 0U;
    cmd.line_count = ((code >> kPolylineShift) & kTwoBitField) + 1U;
    if (cmd.shape == Shape::Rectangle)
    {
        cmd.vertices = 1U;
    }
    else if (cmd.shape == Shape::Line)
    {
        cmd.vertices = std::max(2U, cmd.line_count);
    }
    else
    {
        cmd.vertices = (code & kQuadBit) != 0U ? kQuadVertices : kTriangleVertices;
    }
    return cmd;
}

unsigned CommandWords(const Command& cmd)
{
    return 1U + cmd.vertices + (cmd.textured ? cmd.vertices : 0U) +
           (cmd.shaded ? cmd.vertices - 1U : 0U);
}

class SoftwareVideo final : public IHostVideo
{
public:
    SoftwareVideo() { HardReset(); }

    bool Open(SDL_Window* window, const char* renderer_driver, std::string* active_driver_out);
    void Present(bool /*flush_pending*/) override;
    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_gpu.disp_on = on; }

    void DisplayArea(unsigned x, unsigned y) override
    {
        m_gpu.disp_x = static_cast<int>(x) & kXMask;
        m_gpu.disp_y = static_cast<int>(y) & kYMask;
    }

    void DisplayHorizontalRange(unsigned start, unsigned end) override
    {
        m_gpu.SetHorizontalRange(start, end);
    }

    void DisplayVerticalRange(unsigned start, unsigned end) override
    {
        m_vertical = end > start ? static_cast<int>(end - start) : kDefaultLines;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        m_gpu.SetDisplayMode(mode);
        m_pal = mode.pal != 0;
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        m_gpu.SetTexpageMode(mode);
        Sync();
    }

    void SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy) override
    {
        m_gpu.SetTextureWindow(mx, my, ox, oy);
        Sync();
    }

    void SetAreaStart(int x, int y) override
    {
        m_gpu.area_start_x = x;
        m_gpu.area_start_y = y;
        Sync();
    }

    void SetAreaEnd(int x, int y) override
    {
        m_gpu.area_end_x = x;
        m_gpu.area_end_y = y;
        Sync();
    }

    void SetOffset(int x, int y) override
    {
        m_gpu.draw_offset_x = core::math::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        m_gpu.draw_offset_y = core::math::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
    }

    void SetMask(int set, int check) override
    {
        m_gpu.set_mask = set != 0;
        m_gpu.check_mask = check != 0;
        Sync();
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const Word* pixels) override;
    void StoreImage(const psx::VideoRect& rect, Word* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y) override;
    int PushPrim(const Word* packets, int count) override;

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_gpu.Frame(); }

    bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                         std::vector<std::uint8_t>& gpu_out) override
    {
        if (!m_gpu.Encode(gpu_out))
        {
            return false;
        }
        vram_out.resize(psx::kCanonicalVRAMBytes);
        if constexpr (std::endian::native == std::endian::little)
        {
            std::memcpy(vram_out.data(), m_vram.data(), psx::kCanonicalVRAMBytes);
        }
        else
        {
            for (std::size_t i = 0; i < m_vram.size(); ++i)
            {
                core::endian::WriteLe16(vram_out.data() + (i * sizeof(Pixel)), m_vram[i]);
            }
        }
        return true;
    }

    [[nodiscard]] bool
    ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                     std::span<const std::uint8_t> gpu_in) const noexcept override
    {
        return psx::GPURegisters::Decode(vram_in, gpu_in).has_value();
    }

    bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                         std::span<const std::uint8_t> gpu_in) override
    {
        const auto registers = psx::GPURegisters::Decode(vram_in, gpu_in);
        if (!registers)
        {
            return false;
        }
        core::endian::CopyLe16ToNative(vram_in, m_vram);
        m_gpu = *registers;
        Sync();
        return true;
    }

private:
    void Sync() noexcept;
    [[nodiscard]] RasterState MakeRasterState(int clut) const noexcept;
    void PlotLinePixel(int x, int y, const Attributes& attr, const Paint& paint,
                       const RasterState& st) noexcept;
    void DrawUntexturedRect(const SpanBounds& b, const Attributes& attr, bool semi,
                            const RasterState& st);
    void DrawTexturedRect(const Vertex& origin, const SpanBounds& b, const Paint& paint,
                          const RasterState& st);
    void Rect(Vertex a, int w, int h, const Paint& paint);
    void Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint);
    void Line(Vertex a, Vertex b, const Paint& paint);
    int ReadVertices(const Word* packets, const Command& cmd, std::span<Vertex> out, Paint& paint);
    void DrawPolyline(std::span<const Vertex> points, const Paint& paint);
    void DrawPolygon(std::span<const Vertex> corners, const Paint& paint);
    int DrawRectangle(const Word* packets, int count, int at, const Vertex& origin,
                      const Paint& paint);
    bool Scanout();
    bool PresentToWindowSurface();
    bool FallbackPresentOnSurface(SDL_Surface* surface, int src_w, int src_h,
                                  const PresentRect& dst);
    void DrawTouchFallbackOverlay(SDL_Renderer* renderer) const noexcept;
    [[nodiscard]] bool ShouldDrawTouchFallbackOverlay() const noexcept;
    bool RecoverAndroidPresentFailure(const char* err);
    void ScanoutRows(std::uint8_t* dst_bytes, int pitch, int w, int h) const noexcept;
    void ScanoutToSurface(SDL_Surface* surface, const PresentRect& clipped, const PresentRect& dst,
                          int src_w, int src_h, std::uint8_t pack_kind);
    void UpdateScaleLuts(int src_w, int src_h, int dst_w, int dst_h, int offset_x, int offset_y,
                         int clipped_w, int clipped_h);
    [[nodiscard]] Word DisplayPixel24(int x, int y) const noexcept;

    void Write(int x, int y, Pixel value) noexcept
    {
        Pixel& p = m_vram[Address(x, y)];
        if ((p & m_check) == 0)
        {
            p = static_cast<Pixel>(value | m_set);
        }
    }

    SDL_Window* m_window = nullptr;
    std::string m_driver_name;
    bool m_use_window_surface = false;
    SDL_Surface* m_bound_surface = nullptr;
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    bool m_surface_error_warned = false;
    bool m_texture_recreate_attempted = false;
    bool m_renderer_recreate_attempted = false;
    int m_consecutive_present_failures = 0;

    int m_border_dirty_frames = kTripleBufferFrames;
    int m_last_surface_w = 0;
    int m_last_surface_h = 0;
    bool m_last_disp_on = false;
    bool m_overlay_drawn_last_frame = false;
    PresentRect m_last_clipped_dst{};

    int m_lut_src_w = 0;
    int m_lut_dst_w = 0;
    int m_lut_offset_x = 0;
    int m_lut_clipped_w = 0;
    int m_lut_src_h = 0;
    int m_lut_dst_h = 0;
    int m_lut_offset_y = 0;
    int m_lut_clipped_h = 0;
    std::vector<int> m_x_lut;
    std::vector<int> m_y_lut;
    std::vector<Word> m_expanded_row;

    void InvalidateSurfaceState() noexcept
    {
        m_texture.reset();
        m_renderer.reset();
        m_bound_surface = nullptr;
        m_border_dirty_frames = kTripleBufferFrames;
    }

    bool RecreateTexture()
    {
        if (!m_renderer)
        {
            return false;
        }
        m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                          SDL_TEXTUREACCESS_STREAMING, kMaxDisplayWidth,
                                          kMaxDisplayHeight));
        return m_texture && SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST);
    }

    bool RecreateRendererAndTexture()
    {
        if (m_window == nullptr || m_driver_name.empty())
        {
            return false;
        }
        if (m_use_window_surface)
        {
            InvalidateSurfaceState();
            return SDL_GetWindowSurface(m_window) != nullptr;
        }
        m_texture.reset();
        m_renderer.reset(SDL_CreateRenderer(m_window, m_driver_name.c_str()));
        if (!m_renderer)
        {
            return false;
        }
        return RecreateTexture();
    }

    std::array<Pixel, psx::kCanonicalVRAMWidth * psx::kCanonicalVRAMHeight> m_vram{};
    psx::GPURegisters m_gpu{};
    int m_vertical = kDefaultLines;
    bool m_pal = false;
    int m_left = 0;
    int m_top = 0;
    int m_right = kXMask;
    int m_bottom = kYMask;
    int m_set = 0;
    int m_check = 0;
    int m_keep_u = kColorMax;
    int m_keep_v = kColorMax;
    int m_set_u = 0;
    int m_set_v = 0;
};

void SoftwareVideo::Sync() noexcept
{
    m_left = std::max(0, m_gpu.area_start_x);
    m_top = std::max(0, m_gpu.area_start_y);
    m_right = std::min(kXMask, m_gpu.area_end_x);
    m_bottom = std::min(kYMask, m_gpu.area_end_y);
    m_set = m_gpu.set_mask ? kMask : 0;
    m_check = m_gpu.check_mask ? kMask : 0;
    m_keep_u = static_cast<int>(m_gpu.cur_twin & kByteMask);
    m_keep_v = static_cast<int>((m_gpu.cur_twin >> kByteBits) & kByteMask);
    m_set_u = static_cast<int>((m_gpu.cur_twin >> kHalfShift) & kByteMask);
    m_set_v = static_cast<int>(m_gpu.cur_twin >> kTopByteShift);
}

RasterState SoftwareVideo::MakeRasterState(int clut) const noexcept
{
    const int page = m_gpu.cur_tpage;
    const int clut_x = (clut & kClutXMask) * kClutXStep;
    const int clut_y = (clut >> kClutYShift) & kYMask;
    const Pixel* clut_row =
        m_vram.data() + (static_cast<std::size_t>(clut_y) * psx::kCanonicalVRAMWidth);
    return {
        .vram = m_vram.data(),
        .clut_row = clut_row,
        .clut_base = clut_row + clut_x,
        .clut_x = clut_x,
        .page_x = (page & kPageXMask) * kPageXStep,
        .page_y = (page & kPageYBit) != 0 ? kPageYStep : 0,
        .keep_u = m_keep_u,
        .keep_v = m_keep_v,
        .set_u = m_set_u,
        .set_v = m_set_v,
        .set_mask = m_set,
        .check_mask = m_check,
        .blend_mode = (page >> kPageSemiShift) & kTwoBitMask,
        .depth = std::min((page >> kPageDepthShift) & kTwoBitMask, kDepth16),
    };
}

void SoftwareVideo::Reset()
{
    SetTexpageMode({});
    SetTextureWindow(0, 0, 0, 0);
    SetMask(0, 0);
}

void SoftwareVideo::HardReset()
{
    m_gpu = psx::GPURegisters{.disp_w = psx::kRetailViewportWidth};
    m_vram.fill(0);
    m_vertical = kDefaultLines;
    m_pal = false;
    Reset();
}

void SoftwareVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    const Pixel color = PackColor(r, g, b);
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const int rx = rect.x & kXMask;
    if (rx + rect.w <= kWidth)
    {
        for (int y = 0; y < rect.h; ++y)
        {
            Pixel* row = m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) *
                                          psx::kCanonicalVRAMWidth);
            std::fill_n(row + rx, rect.w, color);
        }
        return;
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x)
        {
            m_vram[Address(rect.x + x, rect.y + y)] = color;
        }
    }
}

void SoftwareVideo::LoadImage(const psx::VideoRect& rect, const Word* pixels)
{
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const std::uint16_t* src = psx::ResolveLoadImagePointer(pixels);
    if (src == nullptr)
    {
        return;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(src);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (m_check == 0 && m_set == 0 && rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                Pixel* row = m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) *
                                              psx::kCanonicalVRAMWidth);
                std::memcpy(row + rx, bytes, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            Write(rect.x + x, rect.y + y, core::endian::ReadLe16(bytes));
        }
    }
}

void SoftwareVideo::StoreImage(const psx::VideoRect& rect, Word* pixels)
{
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    auto* bytes = reinterpret_cast<std::uint8_t*>(pixels);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                const Pixel* row =
                    m_vram.data() +
                    (static_cast<std::size_t>((rect.y + y) & kYMask) * psx::kCanonicalVRAMWidth);
                std::memcpy(bytes, row + rx, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            core::endian::WriteLe16(bytes, m_vram[Address(rect.x + x, rect.y + y)]);
        }
    }
}

void SoftwareVideo::MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y)
{
    const int width = std::min<int>(rect.w, kWidth);
    const int height = std::min<int>(rect.h, kHeight);
    const int sx = rect.x & kXMask;
    const int dst_x = static_cast<int>(x) & kXMask;
    const int dst_y = static_cast<int>(y) & kYMask;
    if (width <= 0 || height <= 0)
    {
        return;
    }
    if (m_check == 0 && m_set == 0 && sx + width <= kWidth && dst_x + width <= kWidth)
    {
        const std::size_t row_bytes = static_cast<std::size_t>(width) * sizeof(Pixel);
        for (int j = 0; j < height; ++j)
        {
            const Pixel* src_row =
                m_vram.data() +
                (static_cast<std::size_t>((rect.y + j) & kYMask) * psx::kCanonicalVRAMWidth) + sx;
            Pixel* dst_row =
                m_vram.data() +
                (static_cast<std::size_t>((dst_y + j) & kYMask) * psx::kCanonicalVRAMWidth) + dst_x;
            std::memmove(dst_row, src_row, row_bytes);
        }
        return;
    }
    std::array<Pixel, psx::kCanonicalVRAMWidth> row{};
    for (int j = 0; j < height; ++j)
    {
        for (int i = 0; i < width; ++i)
        {
            row[static_cast<std::size_t>(i)] = m_vram[Address(rect.x + i, rect.y + j)];
        }
        for (int i = 0; i < width; ++i)
        {
            Write(dst_x + i, dst_y + j, row[static_cast<std::size_t>(i)]);
        }
    }
}

void SoftwareVideo::PlotLinePixel(int x, int y, const Attributes& attr, const Paint& paint,
                                  const RasterState& st) noexcept
{
    Pixel& dest = m_vram[Address(x, y)];
    if ((dest & st.check_mask) != 0)
    {
        return;
    }
    const int dither = paint.dither ? kDither[y & kDitherMask][x & kDitherMask] : 0;
    const int r5 = ClampTo5(attr[0] + dither);
    const int g5 = ClampTo5(attr[1] + dither);
    const int b5 = ClampTo5(attr[2] + dither);
    dest = paint.semi ? BlendRgb(st.blend_mode, dest, r5, g5, b5, st.set_mask)
                      : PackRgb5(r5, g5, b5, st.set_mask);
}

void SoftwareVideo::DrawUntexturedRect(const SpanBounds& b, const Attributes& attr, bool semi,
                                       const RasterState& st)
{
    const int r5 = ClampTo5(attr[0]);
    const int g5 = ClampTo5(attr[1]);
    const int b5 = ClampTo5(attr[2]);
    if (!semi)
    {
        const Pixel solid = PackRgb5(r5, g5, b5, st.set_mask);
        for (int y = b.y0; y <= b.y1; ++y)
        {
            Pixel* dst_row =
                m_vram.data() + (static_cast<std::size_t>(y) * psx::kCanonicalVRAMWidth);
            WriteSolidSpan(dst_row, b.left, b.right, solid, st.check_mask);
        }
        return;
    }
    for (int y = b.y0; y <= b.y1; ++y)
    {
        Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * psx::kCanonicalVRAMWidth);
        for (int x = b.left; x <= b.right; ++x)
        {
            if (st.check_mask == 0 || (dst_row[x] & st.check_mask) == 0)
            {
                dst_row[x] = BlendRgb(st.blend_mode, dst_row[x], r5, g5, b5, st.set_mask);
            }
        }
    }
}

void SoftwareVideo::DrawTexturedRect(const Vertex& origin, const SpanBounds& b, const Paint& paint,
                                     const RasterState& st)
{
    const int du = m_gpu.tex_flip_x ? -1 : 1;
    const int u0 =
        origin.attributes[kU] + (m_gpu.tex_flip_x ? (1 + origin.x - b.left) : (b.left - origin.x));
    const bool flip_y = m_gpu.tex_flip_y;
    const bool effective_raw = paint.raw || IsNeutralTint(origin.attributes);
    DispatchDepth(
        st.depth,
        [&]<int Depth>()
        {
            DispatchBool(
                effective_raw,
                [&]<bool Raw>()
                {
                    DispatchBool(
                        paint.semi,
                        [&]<bool Semi>()
                        {
                            for (int y = b.y0; y <= b.y1; ++y)
                            {
                                const int v_raw = origin.attributes[kV] +
                                                  (flip_y ? (origin.y - y) : (y - origin.y));
                                const int v = (v_raw & st.keep_v) | st.set_v;
                                const Pixel* tex_row =
                                    m_vram.data() +
                                    (static_cast<std::size_t>((st.page_y + v) & kYMask) *
                                     psx::kCanonicalVRAMWidth);
                                Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) *
                                                                  psx::kCanonicalVRAMWidth);
                                DrawTexturedRectRow<Depth, Raw, Semi>(dst_row, b.left, b.right,
                                                                      tex_row, u0, du,
                                                                      origin.attributes, st);
                            }
                        });
                });
        });
}

void SoftwareVideo::Rect(Vertex a, int w, int h, const Paint& paint)
{
    const SpanBounds b{.y0 = std::max(a.y, m_top),
                       .y1 = std::min(m_bottom, a.y + h - 1),
                       .left = std::max(a.x, m_left),
                       .right = std::min(m_right, a.x + w - 1)};
    if (b.y0 > b.y1 || b.left > b.right)
    {
        return;
    }
    const RasterState st = MakeRasterState(paint.clut);
    if (!paint.textured)
    {
        DrawUntexturedRect(b, a.attributes, paint.semi, st);
        return;
    }
    DrawTexturedRect(a, b, paint, st);
}

void SoftwareVideo::Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint)
{
    const int left = std::min({a.x, b.x, c.x});
    const int right = std::max({a.x, b.x, c.x});
    const int top = std::min({a.y, b.y, c.y});
    const int bottom = std::max({a.y, b.y, c.y});
    if (right - left >= kWidth || bottom - top >= kHeight)
    {
        return;
    }
    const SpanBounds bounds{.y0 = std::max(top, m_top),
                            .y1 = std::min(bottom, m_bottom),
                            .left = std::max(left, m_left),
                            .right = std::min(right, m_right)};
    if (bounds.y0 > bounds.y1 || bounds.left > bounds.right)
    {
        return;
    }
    const int area = OrderTriangle(a, b, c);
    if (area == 0)
    {
        return;
    }
    const RasterState st = MakeRasterState(paint.clut);
    if (paint.textured)
    {
        DispatchTexturedTriangle(m_vram.data(), a, b, c, area, bounds, paint, st);
        return;
    }
    DispatchUntexturedTriangle(m_vram.data(), a, b, c, area, bounds, paint, st);
}

void SoftwareVideo::Line(Vertex a, Vertex b, const Paint& paint)
{
    const int dx = b.x - a.x;
    const int dy = b.y - a.y;
    if (std::abs(dx) >= kWidth || std::abs(dy) >= kHeight)
    {
        return;
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    const std::int64_t step_x = LineStep(dx, steps);
    const std::int64_t step_y = LineStep(dy, steps);
    const std::int64_t bias_y = dy < 0 ? kLineBias : 0;
    const RasterState st = MakeRasterState(paint.clut);
    for (int i = 0; i <= steps; ++i)
    {
        const int x =
            a.x + static_cast<int>(((step_x * i) + kLineHalf - kLineBias) >> kLineFracBits);
        const int y = a.y + static_cast<int>(((step_y * i) + kLineHalf - bias_y) >> kLineFracBits);
        if (x < m_left || x > m_right || y < m_top || y > m_bottom)
        {
            continue;
        }
        auto attr = a.attributes;
        for (std::size_t j = 0; j < kColorChannels; ++j)
        {
            const int gradient = (b.attributes[j] - attr[j]) * kOne / std::max(1, steps);
            attr[j] += ((gradient * i) + (kOne / 2)) >> kFracBits;
        }
        PlotLinePixel(x, y, attr, paint, st);
    }
}

int SoftwareVideo::ReadVertices(const Word* packets, const Command& cmd, std::span<Vertex> out,
                                Paint& paint)
{
    Word rgb = packets[0];
    int at = 1;
    for (unsigned i = 0; i < cmd.vertices; ++i)
    {
        if (i != 0U && cmd.shaded)
        {
            rgb = packets[at++];
        }
        const Word xy = packets[at++];
        const Word uv = cmd.textured ? packets[at++] : 0U;
        if (cmd.textured && i == 0U)
        {
            paint.clut = static_cast<int>(uv >> kHalfShift);
        }
        if (cmd.textured && i == 1U)
        {
            m_gpu.cur_tpage = static_cast<std::uint16_t>((uv >> kHalfShift) & kTexpageBits);
        }
        out[i] = {
            core::math::SignExtend<kCoordBits>(xy) + m_gpu.draw_offset_x,
            core::math::SignExtend<kCoordBits>(xy >> kHalfShift) + m_gpu.draw_offset_y,
            {static_cast<int>(rgb & kByteMask), static_cast<int>((rgb >> kByteBits) & kByteMask),
             static_cast<int>((rgb >> kHalfShift) & kByteMask), static_cast<int>(uv & kByteMask),
             static_cast<int>((uv >> kByteBits) & kByteMask)}};
    }
    return at;
}

int SoftwareVideo::DrawRectangle(const Word* packets, int count, int at, const Vertex& origin,
                                 const Paint& paint)
{
    const int size = kRectSizes[(packets[0] >> (kOpcodeShift + kRectSizeShift)) & kTwoBitField];
    if (size != 0)
    {
        Rect(origin, size, size, paint);
        return at;
    }
    if (at == count)
    {
        return count;
    }
    const Word wh = packets[at++];
    Rect(origin, static_cast<int>(wh & kRectWidthMask),
         static_cast<int>((wh >> kHalfShift) & kRectHeightMask), paint);
    return at;
}

int SoftwareVideo::PushPrim(const Word* packets, int count)
{
    if (packets == nullptr || count <= 0)
    {
        return 0;
    }
    const Command cmd = DecodeCommand(packets[0] >> kOpcodeShift);
    if (std::cmp_greater(CommandWords(cmd), count))
    {
        return count;
    }
    const bool raw = cmd.textured && (cmd.code & kRawBit) != 0U;
    Paint paint{.textured = cmd.textured,
                .raw = raw,
                .semi = (cmd.code & kSemiBit) != 0U,
                .dither = m_gpu.dither_flag && cmd.shape != Shape::Rectangle && !raw &&
                          (cmd.shape == Shape::Line || cmd.textured || cmd.shaded),
                .shaded = cmd.shaded,
                .clut = 0};
    std::array<Vertex, kQuadVertices> v{};
    const int at = ReadVertices(packets, cmd, v, paint);
    switch (cmd.shape)
    {
    case Shape::Rectangle:
        return DrawRectangle(packets, count, at, v[0], paint);
    case Shape::Line:
        DrawPolyline(std::span(v).first(cmd.vertices), paint);
        return cmd.line_count > 1U && at < count ? at + 1 : at;
    case Shape::Polygon:
        DrawPolygon(std::span(v).first(cmd.vertices), paint);
        return at;
    }
    return at;
}

void SoftwareVideo::DrawPolyline(std::span<const Vertex> points, const Paint& paint)
{
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        Line(points[i - 1], points[i], paint);
    }
}

void SoftwareVideo::DrawPolygon(std::span<const Vertex> corners, const Paint& paint)
{
    Triangle(corners[0], corners[1], corners[2], paint);
    if (corners.size() == kQuadVertices)
    {
        Triangle(corners[1], corners[2], corners.back(), paint);
    }
}

bool SoftwareVideo::Open(SDL_Window* window, const char* renderer_driver,
                         std::string* active_driver_out)
{
    const std::string_view driver =
        (renderer_driver != nullptr && renderer_driver[0] != '\0') ? renderer_driver : "software";
    if (window == nullptr)
    {
        if (driver != "software")
        {
            return false;
        }
        if (active_driver_out != nullptr)
        {
            *active_driver_out = "software";
        }
        return true;
    }
    m_window = window;
    m_driver_name = std::string(driver);
    if (m_driver_name == "software")
    {
        // Keep the software path purely CPU-backed instead of wrapping SDL_GetWindowSurface
        // in an implicit GL/EGL streaming texture.
        (void)SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
        if (SDL_Surface* surface = SDL_GetWindowSurface(window); surface != nullptr)
        {
            m_use_window_surface = true;
            m_bound_surface = surface;
            m_border_dirty_frames = kTripleBufferFrames;
            if (active_driver_out != nullptr)
            {
                *active_driver_out = "software";
            }
            return true;
        }
    }
    m_use_window_surface = false;
    m_renderer.reset(SDL_CreateRenderer(window, m_driver_name.c_str()));
    if (!m_renderer)
    {
        return false;
    }
    if (active_driver_out != nullptr)
    {
        const char* active = SDL_GetRendererName(m_renderer.get());
        *active_driver_out = active != nullptr ? active : m_driver_name;
    }
    return RecreateTexture();
}

Word SoftwareVideo::DisplayPixel24(int x, int y) const noexcept
{
    const int row = m_gpu.disp_y + y;
    const auto byte = [&](int i) -> Word
    {
        const int pos = (x * kRgb24Bytes) + i;
        const auto shift = static_cast<unsigned>(pos & 1) * kByteBits;
        return (m_vram[Address(m_gpu.disp_x + (pos / 2), row)] >> shift) & kByteMask;
    };
    return (byte(0) << kSwRedShift) | (byte(1) << kByteBits) | byte(2);
}

void ExpandScanoutRow15(Word* row, const Pixel* src_row, int dx, int w, bool wraps) noexcept
{
    if (!wraps)
    {
        ActiveSimdKernels().expand_row15(row, src_row + dx, w);
        return;
    }
    for (int x = 0; x < w; ++x)
    {
        row[x] = ExpandRgb5551(src_row[(dx + x) & kXMask]);
    }
}

void SoftwareVideo::ScanoutRows(std::uint8_t* dst_bytes, int pitch, int w, int h) const noexcept
{
    if (m_gpu.display_rgb24)
    {
        for (int y = 0; y < h; ++y)
        {
            auto* row =
                reinterpret_cast<Word*>(dst_bytes + (static_cast<std::ptrdiff_t>(y) * pitch));
            for (int x = 0; x < w; ++x)
            {
                row[x] = DisplayPixel24(x, y);
            }
        }
        return;
    }
    const int dx = m_gpu.disp_x & kXMask;
    const bool wraps = dx + w > kWidth;
    for (int y = 0; y < h; ++y)
    {
        auto* row = reinterpret_cast<Word*>(dst_bytes + (static_cast<std::ptrdiff_t>(y) * pitch));
        const Pixel* src_row =
            m_vram.data() +
            (static_cast<std::size_t>((m_gpu.disp_y + y) & kYMask) * psx::kCanonicalVRAMWidth);
        ExpandScanoutRow15(row, src_row, dx, w, wraps);
    }
}

bool SoftwareVideo::Scanout()
{
    if (!m_texture)
    {
        return false;
    }
    const int w = m_gpu.disp_w;
    const int h = m_gpu.disp_h;
    SDL_Rect pixels{0, 0, w, h};
    void* buffer = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
    {
        return false;
    }
    ScanoutRows(static_cast<std::uint8_t*>(buffer), pitch, w, h);
    SDL_UnlockTexture(m_texture.get());
    int width = 0;
    int height = 0;
    if (!SDL_GetCurrentRenderOutputSize(m_renderer.get(), &width, &height))
    {
        return false;
    }
    if (width <= 0 || height <= 0)
    {
        return true;
    }
    PresentRect safe{0, 0, width, height};
    if (m_window != nullptr)
    {
        SDL_Rect win_safe{};
        int win_w = 0;
        int win_h = 0;
        if (SDL_GetWindowSize(m_window, &win_w, &win_h) &&
            SDL_GetWindowSafeArea(m_window, &win_safe))
        {
            safe = MapSafeAreaToDrawable({win_safe.x, win_safe.y, win_safe.w, win_safe.h}, win_w,
                                         win_h, width, height);
        }
    }
    const AspectMode aspect_mode = GetVideoConfigSnapshot().aspect_mode;
    const float display_aspect =
        ResolveBaseDisplayAspect(aspect_mode, m_gpu.disp_horiz, m_vertical, m_pal);
    PresentLayout layout =
        ComputePresentLayout(aspect_mode, safe.w, safe.h, {0, 0, w, h}, w, h, display_aspect);
    layout.dst.x += safe.x;
    layout.dst.y += safe.y;
    const auto [shake_dx, shake_dy] = GetScreenShakeOffset();
    const float disp_w_f = static_cast<float>(std::max(1, w));
    const float disp_h_f = static_cast<float>(std::max(1, h));
    const auto shake_px_x =
        static_cast<float>(std::lround(shake_dx * (static_cast<float>(layout.dst.w) / disp_w_f)));
    const auto shake_px_y =
        static_cast<float>(std::lround(shake_dy * (static_cast<float>(layout.dst.h) / disp_h_f)));
    const SDL_FRect src{static_cast<float>(layout.src.x), static_cast<float>(layout.src.y),
                        static_cast<float>(layout.src.w), static_cast<float>(layout.src.h)};
    const SDL_FRect dst{static_cast<float>(layout.dst.x) + shake_px_x,
                        static_cast<float>(layout.dst.y) + shake_px_y,
                        static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
    return SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst);
}

namespace
{
constexpr Word kOpaqueAlphaMask = 0xFF000000U;
constexpr std::uint8_t kPackUnsupported = 0U;
constexpr std::uint8_t kPackXrgb8888 = 1U;
constexpr std::uint8_t kPackXbgr8888 = 2U;
constexpr std::uint8_t kPackBgrx8888 = 3U;
constexpr std::uint8_t kPackRgbx8888 = 4U;
constexpr int kSurfaceBytesPerPixel32 = 4;
constexpr int kScaleFracShift = 16;

std::uint8_t ClassifySurfaceFormat(SDL_PixelFormat format) noexcept
{
    switch (format)
    {
    case SDL_PIXELFORMAT_ARGB8888:
    case SDL_PIXELFORMAT_XRGB8888:
        return kPackXrgb8888;
    case SDL_PIXELFORMAT_ABGR8888:
    case SDL_PIXELFORMAT_XBGR8888:
        return kPackXbgr8888;
    case SDL_PIXELFORMAT_BGRA8888:
    case SDL_PIXELFORMAT_BGRX8888:
        return kPackBgrx8888;
    case SDL_PIXELFORMAT_RGBA8888:
    case SDL_PIXELFORMAT_RGBX8888:
        return kPackRgbx8888;
    default:
        return kPackUnsupported;
    }
}

void PackExpandedRow(Word* row, int src_w, std::uint8_t pack_kind) noexcept
{
    switch (pack_kind)
    {
    case kPackXrgb8888:
        for (int x = 0; x < src_w; ++x)
        {
            row[x] |= kOpaqueAlphaMask;
        }
        return;
    case kPackXbgr8888:
        for (int x = 0; x < src_w; ++x)
        {
            const Word p = row[x];
            row[x] = kOpaqueAlphaMask | ((p & kByteMask) << kSwRedShift) | (p & kGreenByteMask) |
                     ((p >> kSwRedShift) & kByteMask);
        }
        return;
    case kPackBgrx8888:
        for (int x = 0; x < src_w; ++x)
        {
            const Word p = row[x];
            row[x] = ((p & kByteMask) << kTopByteShift) | ((p & kGreenByteMask) << kByteBits) |
                     ((p >> kByteBits) & kGreenByteMask) | kByteMask;
        }
        return;
    case kPackRgbx8888:
        for (int x = 0; x < src_w; ++x)
        {
            row[x] = (row[x] << kByteBits) | kByteMask;
        }
        return;
    default:
        return;
    }
}

void ExpandScanoutRow24(Word* row, const Pixel* src_row, int dx, int src_w) noexcept
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(src_row) + (dx * 2);
    for (int x = 0; x < src_w; ++x, bytes += kRgb24Bytes)
    {
        row[x] = (static_cast<Word>(bytes[0]) << kSwRedShift) |
                 (static_cast<Word>(bytes[1]) << kByteBits) | static_cast<Word>(bytes[2]);
    }
}

void FillU32(Word* dst, std::size_t count, Word value) noexcept
{
    if (value == 0U)
    {
        std::memset(dst, 0, count * sizeof(Word));
        return;
    }
    constexpr std::size_t kWordsPerU64 = 2U;
    const std::uint64_t wide = (static_cast<std::uint64_t>(value) << 32U) | value;
    std::size_t i = 0U;
    for (; i + kWordsPerU64 <= count; i += kWordsPerU64)
    {
        std::memcpy(dst + i, &wide, sizeof(wide));
    }
    if (i < count)
    {
        dst[i] = value;
    }
}

void ClearSurfaceRectFast(SDL_Surface* surface, const SDL_Rect& rect, Word pixel) noexcept
{
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    if (SDL_BYTESPERPIXEL(surface->format) != kSurfaceBytesPerPixel32)
    {
        (void)SDL_FillSurfaceRect(surface, &rect, pixel);
        return;
    }
    auto* base = static_cast<std::uint8_t*>(surface->pixels);
    const auto width = static_cast<std::size_t>(rect.w);
    if (rect.x == 0 && rect.w == surface->w && surface->pitch == rect.w * kSurfaceBytesPerPixel32)
    {
        auto* row =
            reinterpret_cast<Word*>(base + (static_cast<std::ptrdiff_t>(rect.y) * surface->pitch));
        FillU32(row, width * static_cast<std::size_t>(rect.h), pixel);
        return;
    }
    for (int y = rect.y; y < rect.y + rect.h; ++y)
    {
        auto* row =
            reinterpret_cast<Word*>(base + (static_cast<std::ptrdiff_t>(y) * surface->pitch)) +
            rect.x;
        FillU32(row, width, pixel);
    }
}

void ReplicateRowInteger(Word* dst, const Word* expanded, int src_w, int kx) noexcept
{
    if (kx == 1)
    {
        for (int x = 0; x < src_w; ++x)
        {
            dst[x] = expanded[x] | kOpaqueAlphaMask;
        }
        return;
    }
    if (kx == 2)
    {
        for (int x = 0; x < src_w; ++x)
        {
            const Word p = expanded[x] | kOpaqueAlphaMask;
            dst[x * 2] = p;
            dst[(x * 2) + 1] = p;
        }
        return;
    }
    if (kx == 3)
    {
        for (int x = 0; x < src_w; ++x)
        {
            const Word p = expanded[x] | kOpaqueAlphaMask;
            const int o = x * 3;
            dst[o] = p;
            dst[o + 1] = p;
            dst[o + 2] = p;
        }
        return;
    }
    if (kx == 4)
    {
        for (int x = 0; x < src_w; ++x)
        {
            const Word p = expanded[x] | kOpaqueAlphaMask;
            const int o = x * 4;
            dst[o] = p;
            dst[o + 1] = p;
            dst[o + 2] = p;
            dst[o + 3] = p;
        }
        return;
    }
    Word* out = dst;
    for (int x = 0; x < src_w; ++x)
    {
        FillU32(out, static_cast<std::size_t>(kx), expanded[x] | kOpaqueAlphaMask);
        out += kx;
    }
}

void FillScaleLut(std::vector<int>& lut, int src_dim, int dst_dim, int offset, int count)
{
    lut.resize(static_cast<std::size_t>(count));
    // Matches SDL3 SDL_StretchSurface 16.16 nearest-neighbor stepping exactly.
    const std::int64_t inc = (static_cast<std::int64_t>(src_dim) << kScaleFracShift) / dst_dim;
    const std::int64_t half_inc = inc >> 1;
    const int max_src = src_dim - 1;
    for (int i = 0; i < count; ++i)
    {
        const std::int64_t d = static_cast<std::int64_t>(offset + i);
        const int s = static_cast<int>(((d * inc) + half_inc) >> kScaleFracShift);
        lut[static_cast<std::size_t>(i)] = std::clamp(s, 0, max_src);
    }
}

void DrawTouchFallbackControl(SDL_Renderer* renderer,
                              const platform::input::TouchPadController& pad,
                              platform::input::TouchControl control, float sx, float sy,
                              float opacity) noexcept
{
    constexpr float kMaxByteF = 255.0F;
    constexpr float kPressedFillScale = 0.55F;
    constexpr float kIdleFillScale = 0.24F;
    constexpr float kPressedRimScale = 0.90F;
    constexpr float kIdleRimScale = 0.55F;
    constexpr Uint8 kPressedR = 180U;
    constexpr Uint8 kPressedG = 210U;
    constexpr Uint8 kPressedB = 255U;
    constexpr Uint8 kIdleR = 28U;
    constexpr Uint8 kIdleG = 34U;
    constexpr Uint8 kIdleB = 48U;
    constexpr Uint8 kRimR = 220U;
    constexpr Uint8 kRimG = 232U;
    constexpr Uint8 kRimB = 248U;
    if (!pad.Visible(control))
    {
        return;
    }
    const core::math::Rect& r = pad.Layout().Rect(control);
    const SDL_FRect dst{r.x0 * sx, r.y0 * sy, r.W() * sx, r.H() * sy};
    const bool pressed = pad.Pressed(control);
    const float fill_scale = pressed ? kPressedFillScale : kIdleFillScale;
    const float rim_scale = pressed ? kPressedRimScale : kIdleRimScale;
    const auto fill_a =
        static_cast<std::uint8_t>(std::clamp(fill_scale * opacity * kMaxByteF, 0.0F, kMaxByteF));
    const auto rim_a =
        static_cast<std::uint8_t>(std::clamp(rim_scale * opacity * kMaxByteF, 0.0F, kMaxByteF));
    const Uint8 fr = pressed ? kPressedR : kIdleR;
    const Uint8 fg = pressed ? kPressedG : kIdleG;
    const Uint8 fb = pressed ? kPressedB : kIdleB;
    (void)SDL_SetRenderDrawColor(renderer, fr, fg, fb, fill_a);
    (void)SDL_RenderFillRect(renderer, &dst);
    (void)SDL_SetRenderDrawColor(renderer, kRimR, kRimG, kRimB, rim_a);
    (void)SDL_RenderRect(renderer, &dst);
}
} // namespace

void SoftwareVideo::UpdateScaleLuts(int src_w, int src_h, int dst_w, int dst_h, int offset_x,
                                    int offset_y, int clipped_w, int clipped_h)
{
    if (m_lut_src_w != src_w || m_lut_dst_w != dst_w || m_lut_offset_x != offset_x ||
        m_lut_clipped_w != clipped_w)
    {
        FillScaleLut(m_x_lut, src_w, dst_w, offset_x, clipped_w);
        m_lut_src_w = src_w;
        m_lut_dst_w = dst_w;
        m_lut_offset_x = offset_x;
        m_lut_clipped_w = clipped_w;
    }
    if (m_lut_src_h != src_h || m_lut_dst_h != dst_h || m_lut_offset_y != offset_y ||
        m_lut_clipped_h != clipped_h)
    {
        FillScaleLut(m_y_lut, src_h, dst_h, offset_y, clipped_h);
        m_lut_src_h = src_h;
        m_lut_dst_h = dst_h;
        m_lut_offset_y = offset_y;
        m_lut_clipped_h = clipped_h;
    }
}

void SoftwareVideo::ScanoutToSurface(SDL_Surface* surface, const PresentRect& clipped,
                                     const PresentRect& dst, int src_w, int src_h,
                                     std::uint8_t pack_kind)
{
    const int offset_x = clipped.x - dst.x;
    const int offset_y = clipped.y - dst.y;
    const bool integer_x =
        (dst.w >= src_w) && (dst.w % src_w == 0) && (offset_x == 0) && (clipped.w == dst.w);
    const int kx = integer_x ? (dst.w / src_w) : 0;
    const bool fast_xrgb = (pack_kind == kPackXrgb8888);

    UpdateScaleLuts(src_w, src_h, dst.w, dst.h, offset_x, offset_y, clipped.w, clipped.h);
    if (m_expanded_row.size() < static_cast<std::size_t>(src_w))
    {
        m_expanded_row.resize(static_cast<std::size_t>(src_w));
    }

    auto* dst_bytes = static_cast<std::uint8_t*>(surface->pixels);
    const auto copy_bytes = static_cast<std::size_t>(clipped.w) * sizeof(Word);
    const int dx = m_gpu.disp_x & kXMask;
    const bool wraps = dx + src_w > kWidth;
    const bool rgb24 = m_gpu.display_rgb24;
    const bool rgb24_fast = std::endian::native == std::endian::little &&
                            (dx + (((src_w * kRgb24Bytes) + 1) / 2)) <= kWidth;
    int prev_sy = -1;
    const Word* prev_dst_row = nullptr;

    for (int row = 0; row < clipped.h; ++row)
    {
        const int sy = m_y_lut[static_cast<std::size_t>(row)];
        auto* dst_row =
            reinterpret_cast<Word*>(
                dst_bytes + (static_cast<std::ptrdiff_t>(clipped.y + row) * surface->pitch)) +
            clipped.x;
        if (sy == prev_sy)
        {
            std::memcpy(dst_row, prev_dst_row, copy_bytes);
            continue;
        }
        if (rgb24)
        {
            if (rgb24_fast)
            {
                const Pixel* src_row =
                    m_vram.data() + (static_cast<std::size_t>((m_gpu.disp_y + sy) & kYMask) *
                                     psx::kCanonicalVRAMWidth);
                ExpandScanoutRow24(m_expanded_row.data(), src_row, dx, src_w);
            }
            else
            {
                for (int x = 0; x < src_w; ++x)
                {
                    m_expanded_row[static_cast<std::size_t>(x)] = DisplayPixel24(x, sy);
                }
            }
            if (!fast_xrgb || !integer_x)
            {
                PackExpandedRow(m_expanded_row.data(), src_w, pack_kind);
            }
        }
        else
        {
            const Pixel* src_row =
                m_vram.data() +
                (static_cast<std::size_t>((m_gpu.disp_y + sy) & kYMask) * psx::kCanonicalVRAMWidth);
            ExpandScanoutRow15(m_expanded_row.data(), src_row, dx, src_w, wraps);
            if (!fast_xrgb || !integer_x)
            {
                PackExpandedRow(m_expanded_row.data(), src_w, pack_kind);
            }
        }
        if (integer_x && fast_xrgb)
        {
            ReplicateRowInteger(dst_row, m_expanded_row.data(), src_w, kx);
        }
        else
        {
            for (int i = 0; i < clipped.w; ++i)
            {
                dst_row[i] =
                    m_expanded_row[static_cast<std::size_t>(m_x_lut[static_cast<std::size_t>(i)])];
            }
        }
        prev_sy = sy;
        prev_dst_row = dst_row;
    }
}

bool SoftwareVideo::ShouldDrawTouchFallbackOverlay() const noexcept
{
    constexpr float kMinAlpha = 0.01F;
    const platform::input::TouchPadController* pad =
        platform::input::IsTouchFirstPlatform() ? platform::input::ActiveTouchPadForFallback()
                                                : nullptr;
    return pad != nullptr && pad->EffectiveOpacity() > kMinAlpha;
}

void SoftwareVideo::DrawTouchFallbackOverlay(SDL_Renderer* renderer) const noexcept
{
    constexpr float kMinAlpha = 0.01F;
    constexpr Uint8 kOpaqueAlpha = 255U;
    const platform::input::TouchPadController* pad =
        (platform::input::IsTouchFirstPlatform() && renderer != nullptr)
            ? platform::input::ActiveTouchPadForFallback()
            : nullptr;
    const float opacity = pad != nullptr ? pad->EffectiveOpacity() : 0.0F;
    if (pad == nullptr || opacity <= kMinAlpha)
    {
        return;
    }
    int out_w = 0;
    int out_h = 0;
    if (!SDL_GetCurrentRenderOutputSize(renderer, &out_w, &out_h) || out_w <= 0 || out_h <= 0)
    {
        return;
    }
    int win_w = out_w;
    int win_h = out_h;
    if (m_window != nullptr)
    {
        (void)SDL_GetWindowSize(m_window, &win_w, &win_h);
    }
    const float sx = win_w > 0 ? static_cast<float>(out_w) / static_cast<float>(win_w) : 1.0F;
    const float sy = win_h > 0 ? static_cast<float>(out_h) / static_cast<float>(win_h) : 1.0F;
    (void)SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        DrawTouchFallbackControl(renderer, *pad, static_cast<platform::input::TouchControl>(i), sx,
                                 sy, opacity);
    }
    (void)SDL_SetRenderDrawColor(renderer, 0U, 0U, 0U, kOpaqueAlpha);
}

bool SoftwareVideo::FallbackPresentOnSurface(SDL_Surface* surface, int src_w, int src_h,
                                             const PresentRect& dst)
{
    if (!m_renderer || m_bound_surface != surface)
    {
        m_texture.reset();
        m_renderer.reset(SDL_CreateSoftwareRenderer(surface));
        m_bound_surface = surface;
        if (!m_renderer || !RecreateTexture())
        {
            return false;
        }
    }
    if (!SDL_RenderClear(m_renderer.get()))
    {
        return false;
    }
    if (m_gpu.disp_on && src_w > 0 && src_h > 0)
    {
        SDL_Rect pixels{0, 0, src_w, src_h};
        void* buffer = nullptr;
        int pitch = 0;
        if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
        {
            return false;
        }
        ScanoutRows(static_cast<std::uint8_t*>(buffer), pitch, src_w, src_h);
        SDL_UnlockTexture(m_texture.get());
        const SDL_FRect src{0, 0, static_cast<float>(src_w), static_cast<float>(src_h)};
        const SDL_FRect target{static_cast<float>(dst.x), static_cast<float>(dst.y),
                               static_cast<float>(dst.w), static_cast<float>(dst.h)};
        if (!SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &target))
        {
            return false;
        }
    }
    DrawTouchFallbackOverlay(m_renderer.get());
    m_border_dirty_frames = kTripleBufferFrames;
    return SDL_RenderPresent(m_renderer.get()) && SDL_UpdateWindowSurface(m_window);
}

bool ClearSurfaceBorders(SDL_Surface* surface, int width, int height, const PresentRect& clipped,
                         Word black_px)
{
    if (clipped.w <= 0 || clipped.h <= 0)
    {
        ClearSurfaceRectFast(surface, {0, 0, width, height}, black_px);
        return true;
    }
    bool cleared = false;
    const int bottom = clipped.y + clipped.h;
    const int right = clipped.x + clipped.w;
    const std::array<PresentRect, 4> borders{{
        {0, 0, width, clipped.y},
        {0, bottom, width, height - bottom},
        {0, clipped.y, clipped.x, clipped.h},
        {right, clipped.y, width - right, clipped.h},
    }};
    for (const PresentRect& r : borders)
    {
        if (r.w > 0 && r.h > 0)
        {
            ClearSurfaceRectFast(surface, SDL_Rect{r.x, r.y, r.w, r.h}, black_px);
            cleared = true;
        }
    }
    return cleared;
}

std::pair<PresentRect, PresentRect> ComputeWindowPresentRects(SDL_Window* window, int width,
                                                              int height, int src_w, int src_h,
                                                              int disp_horiz, bool vertical,
                                                              bool pal)
{
    PresentRect safe{0, 0, width, height};
    if (window != nullptr)
    {
        SDL_Rect win_safe{};
        int win_w = 0;
        int win_h = 0;
        if (SDL_GetWindowSize(window, &win_w, &win_h) && SDL_GetWindowSafeArea(window, &win_safe))
        {
            safe = MapSafeAreaToDrawable({win_safe.x, win_safe.y, win_safe.w, win_safe.h}, win_w,
                                         win_h, width, height);
        }
    }
    const AspectMode aspect_mode = GetVideoConfigSnapshot().aspect_mode;
    const float display_aspect = ResolveBaseDisplayAspect(aspect_mode, disp_horiz, vertical, pal);
    PresentLayout layout = ComputePresentLayout(aspect_mode, safe.w, safe.h, {0, 0, src_w, src_h},
                                                src_w, src_h, display_aspect);
    layout.dst.x += safe.x;
    layout.dst.y += safe.y;
    const auto [shake_dx, shake_dy] = GetScreenShakeOffset();
    const float disp_w_f = static_cast<float>(std::max(1, src_w));
    const float disp_h_f = static_cast<float>(std::max(1, src_h));
    const int shake_px_x =
        static_cast<int>(std::lround(shake_dx * (static_cast<float>(layout.dst.w) / disp_w_f)));
    const int shake_px_y =
        static_cast<int>(std::lround(shake_dy * (static_cast<float>(layout.dst.h) / disp_h_f)));
    const PresentRect dst{layout.dst.x + shake_px_x, layout.dst.y + shake_px_y, layout.dst.w,
                          layout.dst.h};
    const int x0 = std::max(0, dst.x);
    const int y0 = std::max(0, dst.y);
    const int x1 = std::min(width, dst.x + dst.w);
    const int y1 = std::min(height, dst.y + dst.h);
    const PresentRect clipped =
        (x1 > x0 && y1 > y0) ? PresentRect{x0, y0, x1 - x0, y1 - y0} : PresentRect{};
    return {dst, clipped};
}

bool SoftwareVideo::PresentToWindowSurface()
{
    SDL_Surface* surface = SDL_GetWindowSurface(m_window);
    if (surface == nullptr)
    {
        return false;
    }
    const int width = surface->w;
    const int height = surface->h;
    if (width <= 0 || height <= 0)
    {
        return true;
    }
    if (surface != m_bound_surface || width != m_last_surface_w || height != m_last_surface_h)
    {
        if (m_renderer)
        {
            m_texture.reset();
            m_renderer.reset();
        }
        m_bound_surface = surface;
        m_last_surface_w = width;
        m_last_surface_h = height;
        m_border_dirty_frames = kTripleBufferFrames;
    }

    const int src_w = m_gpu.disp_w;
    const int src_h = m_gpu.disp_h;
    const bool has_image = m_gpu.disp_on && src_w > 0 && src_h > 0;
    const auto [dst, clipped] =
        has_image ? ComputeWindowPresentRects(m_window, width, height, src_w, src_h,
                                              m_gpu.disp_horiz, m_vertical, m_pal)
                  : std::pair<PresentRect, PresentRect>{{}, {}};

    const std::uint8_t pack_kind = ClassifySurfaceFormat(surface->format);
    if (pack_kind == kPackUnsupported)
    {
        return FallbackPresentOnSurface(surface, src_w, src_h, dst);
    }

    const bool overlay_needed = ShouldDrawTouchFallbackOverlay();
    if (m_last_disp_on != has_image || m_last_clipped_dst != clipped || m_overlay_drawn_last_frame)
    {
        m_border_dirty_frames = kTripleBufferFrames;
        m_last_disp_on = has_image;
        m_last_clipped_dst = clipped;
    }

    const bool must_lock = SDL_MUSTLOCK(surface);
    if (must_lock && !SDL_LockSurface(surface))
    {
        return false;
    }

    const Word black_px = SDL_MapSurfaceRGB(surface, 0U, 0U, 0U);
    bool borders_cleared = false;
    if (m_border_dirty_frames > 0)
    {
        borders_cleared = ClearSurfaceBorders(surface, width, height, clipped, black_px);
        --m_border_dirty_frames;
    }

    if (clipped.w > 0 && clipped.h > 0)
    {
        ScanoutToSurface(surface, clipped, dst, src_w, src_h, pack_kind);
    }

    if (must_lock)
    {
        SDL_UnlockSurface(surface);
    }

    if (overlay_needed)
    {
        if (!m_renderer || m_bound_surface != surface)
        {
            m_texture.reset();
            m_renderer.reset(SDL_CreateSoftwareRenderer(surface));
            m_bound_surface = surface;
        }
        if (m_renderer)
        {
            DrawTouchFallbackOverlay(m_renderer.get());
            (void)SDL_RenderPresent(m_renderer.get());
        }
        m_overlay_drawn_last_frame = true;
        return SDL_UpdateWindowSurface(m_window);
    }
    m_overlay_drawn_last_frame = false;

    if (!borders_cleared && clipped.w > 0 && clipped.h > 0)
    {
        const SDL_Rect dirty{clipped.x, clipped.y, clipped.w, clipped.h};
        return SDL_UpdateWindowSurfaceRects(m_window, &dirty, 1);
    }
    return SDL_UpdateWindowSurface(m_window);
}

bool SoftwareVideo::RecoverAndroidPresentFailure(const char* err)
{
    if constexpr (!kCurrentGpuPlatformPolicy.recover_software_present_failure)
    {
        (void)err;
        return false;
    }
    constexpr int kMaxAndroidPresentFailures = 30;
    if (!m_surface_error_warned)
    {
        m_surface_error_warned = true;
        core::Log::Warn("video", "Software presentation reset on Android: {}", err);
    }
    if (!m_texture_recreate_attempted)
    {
        m_texture_recreate_attempted = true;
        if (RecreateTexture())
        {
            return true;
        }
    }
    if (!m_renderer_recreate_attempted)
    {
        m_renderer_recreate_attempted = true;
        if (RecreateRendererAndTexture())
        {
            return true;
        }
    }
    return ++m_consecutive_present_failures < kMaxAndroidPresentFailures;
}

void SoftwareVideo::Present(bool /*flush_pending*/)
{
    if ((!m_use_window_surface && !m_renderer) || IsHostInBackground() || !IsHostWindowVisible())
    {
        return;
    }
    bool frame_ok = m_use_window_surface
                        ? PresentToWindowSurface()
                        : (SDL_RenderClear(m_renderer.get()) && (!m_gpu.disp_on || Scanout()));
    if (!m_use_window_surface && frame_ok)
    {
        DrawTouchFallbackOverlay(m_renderer.get());
        frame_ok = SDL_RenderPresent(m_renderer.get());
    }
    if (!frame_ok)
    {
        const char* err = SDL_GetError();
        if (RecoverAndroidPresentFailure(err))
        {
            return;
        }
        core::Log::Error("video", "Software presentation failed: {}", err);
        RequestQuit();
        return;
    }
    m_surface_error_warned = false;
    m_texture_recreate_attempted = false;
    m_renderer_recreate_attempted = false;
    m_consecutive_present_failures = 0;
}

}

std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window, const char* renderer_driver,
                                                std::string* active_driver_out)
{
    auto video = std::make_unique<SoftwareVideo>();
    return video->Open(window, renderer_driver, active_driver_out) ? std::move(video) : nullptr;
}

} // namespace platform::gfx
