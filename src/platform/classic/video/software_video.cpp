// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.
#include "console/gpu/video.h"

#include "base/bits.h"
#include "base/endian.h"
#include "base/log.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
  #include <immintrin.h>
#elif defined(__ARM_NEON)
  #include <arm_neon.h>
#endif

namespace platform
{
namespace
{
constexpr int kWidth = 1024;
constexpr int kHeight = 512;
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
constexpr int kByteBits = 8;
constexpr int kMask = 0x8000;
constexpr int kFracBits = 12;
constexpr int kOne = 1 << kFracBits;
constexpr int kChannelBits = 5;
constexpr int kChannelMax = (1 << kChannelBits) - 1;
constexpr int kColorMax = 255;
constexpr int kColorDropBits = 3;
constexpr int kModulateShift = 4;
constexpr int kDitherMask = 3;
constexpr int kDither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
constexpr int kPageDepthShift = 7;
constexpr int kPageSemiShift = 5;
constexpr int kTwoBitMask = 3;
constexpr int kPageXMask = 15;
constexpr int kPageXStep = 64;
constexpr int kPageYBit = 16;
constexpr int kPageYStep = 256;
constexpr int kClutXMask = 63;
constexpr int kClutXStep = 16;
constexpr int kClutYShift = 6;
constexpr int kDepth4 = 0;
constexpr int kDepth8 = 1;
constexpr int kDepth16 = 2;
constexpr int kNibbleMask = 15;
[[maybe_unused]] constexpr int kByteMaskInt = 255;
constexpr int kNeutralTint = 128;
constexpr int kDefaultHorizontal = 256;
constexpr int kDefaultVertical = 240;
constexpr int kInterlacedVertical = 480;
constexpr int kWide384Width = 384;
constexpr int kMaxTextureWidth = 640;
constexpr int kMaxTextureHeight = 480;
constexpr unsigned kHorizontalClockDiv = 10U;
constexpr unsigned kXMaskU = static_cast<unsigned>(kXMask);
constexpr unsigned kYMaskU = static_cast<unsigned>(kYMask);
constexpr unsigned kTwoBitMaskU = static_cast<unsigned>(kTwoBitMask);
constexpr unsigned kPageYShift = 4U;
constexpr unsigned kPageSemiShiftU = static_cast<unsigned>(kPageSemiShift);
constexpr unsigned kPageDepthShiftU = static_cast<unsigned>(kPageDepthShift);
constexpr unsigned kPageMaskU = 511U;
constexpr unsigned kTexWindowMax = 255U;
constexpr unsigned kTexWindowUnitShift = 3U;
constexpr unsigned kTexWindowMask = 31U;
constexpr unsigned kByteMaskU = 255U;
constexpr unsigned kByteShiftU = static_cast<unsigned>(kByteBits);
constexpr unsigned kHalfWordShift = 16U;
constexpr unsigned kVertexCoordBits = 11U;
constexpr unsigned kRgb5To8Shift = 5U;
constexpr std::uint32_t kRgb5Low3Mask = 0x070707U;
constexpr unsigned kQuadFlag = 8U;
constexpr unsigned kTriVertices = 3U;
constexpr unsigned kMaxPrimVertices = 4U;
constexpr std::size_t kQuadLastVertex = 3U;
constexpr std::size_t kAttributeCount = 5U;
constexpr std::size_t kColorChannelCount = 3U;
constexpr std::size_t kVramPixelCount =
    static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight);
constexpr int kLineFracBits = 32;
constexpr unsigned kKeyShaded = 1U;
constexpr unsigned kKeyDither = 2U;
constexpr unsigned kKeySemi = 4U;
constexpr unsigned kKeyDitherShaded = kKeyDither | kKeyShaded;
constexpr unsigned kKeySemiShaded = kKeySemi | kKeyShaded;
constexpr unsigned kKeySemiDither = kKeySemi | kKeyDither;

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

struct PrimHeader
{
    Word code;
    bool line;
    bool rect;
    bool shaded;
    bool textured;
    unsigned line_count;
    unsigned vertices;
    unsigned words;
    Paint paint;
};

unsigned PrimVertexCount(bool rect, bool line, unsigned line_count, Word code) noexcept
{
    if (rect)
    {
        return 1U;
    }
    if (line)
    {
        return std::max(2U, line_count);
    }
    return (code & kQuadFlag) != 0U ? kMaxPrimVertices : kTriVertices;
}

PrimHeader DecodePrimHeader(Word command, bool dither_enabled) noexcept
{
    const Word code = command >> 24U;
    const bool line = (code & 0x60U) == 0x40U;
    const bool rect = (code & 0x60U) == 0x60U;
    const bool shaded = !rect && (code & 16U) != 0U;
    const bool textured = !line && (code & 4U) != 0U;
    const bool raw = textured && (code & 1U) != 0U;
    const auto line_count = ((code >> 2U) & 3U) + 1U;
    const auto vertices = PrimVertexCount(rect, line, line_count, code);
    const auto words = 1U + vertices + (textured ? vertices : 0U) + (shaded ? vertices - 1U : 0U);
    const bool dither = dither_enabled && !rect && !raw && (line || textured || shaded);
    const Paint paint{textured, raw, (code & 2U) != 0U, dither, shaded, 0};
    return {code, line, rect, shaded, textured, line_count, vertices, words, paint};
}

bool IsEffectiveRawTriangle(const Paint& paint, const Vertex& a) noexcept
{
    return paint.raw || (!paint.shaded && !paint.dither && a.attributes[0] == kNeutralTint &&
                         a.attributes[1] == kNeutralTint && a.attributes[2] == kNeutralTint);
}

struct Plane
{
    std::int64_t base;
    std::int64_t dx;
    std::int64_t dy;
};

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

int FloorDiv(int numerator, int denominator) noexcept
{
    return (numerator / denominator) - (numerator % denominator < 0 ? 1 : 0);
}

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

template <int Depth>
inline Pixel SampleTexelRow(const RasterState& st, const Pixel* tex_row, int u_raw) noexcept
{
    const int u = (u_raw & st.keep_u) | st.set_u;
    if constexpr (Depth == kDepth4)
    {
        const int packed = tex_row[(st.page_x + (u >> 2)) & kXMask];
        const int index = (packed >> ((u & 3) << 2)) & kNibbleMask;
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
    const Pixel* tex_row = st.vram + (static_cast<std::size_t>((st.page_y + v) & kYMask) * kWidth);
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
inline void StoreRawTexel(Pixel& dest, Pixel texel, int mask_bits, const RasterState& st) noexcept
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

template <bool Semi, bool Dither>
inline void StoreModulatedTexel(Pixel& dest, Pixel texel, int r, int g, int b, int dither,
                                int mask_bits, const RasterState& st) noexcept
{
    const int sr = texel & kChannelMax;
    const int sg = (texel >> kChannelBits) & kChannelMax;
    const int sb = (texel >> (2 * kChannelBits)) & kChannelMax;
    const int d = Dither ? dither : 0;
    const int r5 = ClampTo5(((sr * r) >> kModulateShift) + d);
    const int g5 = ClampTo5(((sg * g) >> kModulateShift) + d);
    const int b5 = ClampTo5(((sb * b) >> kModulateShift) + d);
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

template <bool Raw, bool Semi, bool Dither>
inline void ShadeAndStoreTexel(Pixel& dest, Pixel texel, int r, int g, int b, int dither,
                               const RasterState& st) noexcept
{
    const int mask_bits = st.set_mask | (texel & kMask);
    if constexpr (Raw)
    {
        StoreRawTexel<Semi>(dest, texel, mask_bits, st);
    }
    else
    {
        StoreModulatedTexel<Semi, Dither>(dest, texel, r, g, b, dither, mask_bits, st);
    }
}

inline std::size_t Address(int x, int y) noexcept
{
    return (static_cast<std::size_t>(y & kYMask) * static_cast<std::size_t>(kWidth)) +
           static_cast<std::size_t>(x & kXMask);
}

inline Word ExpandRgb5551(Pixel p) noexcept
{
    const Word w = p;
    const Word rgb = ((w & 31U) << 19U) | ((w & 992U) << 6U) | ((w & 31744U) >> 7U);
    return rgb | ((rgb >> kRgb5To8Shift) & kRgb5Low3Mask);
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
        const __m128i bg = _mm_or_si128(b8, _mm_slli_epi16(g8, kByteBits));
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
        const __m256i bg = _mm256_or_si256(b8, _mm256_slli_epi16(g8, kByteBits));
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
        const uint16x8_t bg = vorrq_u16(b8, vshlq_n_u16(g8, kByteBits));
        const uint16x8x2_t zipped = vzipq_u16(bg, r8);
        vst1q_u32(dst + i, vreinterpretq_u32_u16(zipped.val[0]));
        vst1q_u32(dst + i + (kSimdWidth / 2), vreinterpretq_u32_u16(zipped.val[1]));
    }
    if (i < w)
    {
        ExpandRow15Scalar(dst + i, src + i, w - i);
    }
}
#endif

SimdKernels SelectSimdKernels() noexcept
{
#if defined(__SSE2__)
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
#elif defined(__ARM_NEON)
    if (SDL_HasNEON())
    {
        return {"neon", &ShadeFlatSpanNeon, &ExpandRow15Neon};
    }
    return {"scalar", &ShadeFlatSpanScalar, &ExpandRow15Scalar};
#else
    return {"scalar", &ShadeFlatSpanScalar, &ExpandRow15Scalar};
#endif
}

const SimdKernels& ActiveSimdKernels() noexcept
{
    static const SimdKernels s_kernels = SelectSimdKernels();
    return s_kernels;
}

template <int Depth>
void DrawFlatOpaqueTexturedSpan(Pixel* dst_row, int start, int end, const RasterState& st, int r,
                                int g, int b, std::int64_t u_cur, std::int64_t u_dx,
                                std::int64_t v_cur, std::int64_t v_dx) noexcept
{
    const int count = end - start + 1;
    alignas(kSimdAlign) std::array<Pixel, kWidth> texels;
    for (int i = 0; i < count; ++i)
    {
        texels[static_cast<std::size_t>(i)] = SampleTexel<Depth>(
            st, static_cast<int>(u_cur >> kFracBits), static_cast<int>(v_cur >> kFracBits));
        u_cur += u_dx;
        v_cur += v_dx;
    }
    ActiveSimdKernels().shade_flat(dst_row + start, texels.data(), count, r, g, b, st.set_mask);
}

template <bool Raw, bool Semi, bool Dither, bool Shaded>
inline void PlotTexturedPixel(Pixel& dest, Pixel texel, int x, const int* dither_row,
                              const RasterState& st, std::int64_t r_cur, std::int64_t g_cur,
                              std::int64_t b_cur) noexcept
{
    if (texel == 0)
    {
        return;
    }
    const int cr = Shaded ? static_cast<int>(r_cur >> kFracBits) : static_cast<int>(r_cur);
    const int cg = Shaded ? static_cast<int>(g_cur >> kFracBits) : static_cast<int>(g_cur);
    const int cb = Shaded ? static_cast<int>(b_cur >> kFracBits) : static_cast<int>(b_cur);
    const int d = Dither ? dither_row[x & kDitherMask] : 0;
    ShadeAndStoreTexel<Raw, Semi, Dither>(dest, texel, cr, cg, cb, d, st);
}

template <int Depth, bool Raw, bool Semi, bool Dither, bool Shaded>
void DrawTexturedSpanConstantV(Pixel* dst_row, int start, int end, const int* dither_row,
                               const RasterState& st, std::int64_t r_cur, std::int64_t r_dx,
                               std::int64_t g_cur, std::int64_t g_dx, std::int64_t b_cur,
                               std::int64_t b_dx, std::int64_t u_cur, std::int64_t u_dx,
                               std::int64_t v_cur) noexcept
{
    const int check = st.check_mask;
    const int v = (static_cast<int>(v_cur >> kFracBits) & st.keep_v) | st.set_v;
    const Pixel* tex_row = st.vram + (static_cast<std::size_t>((st.page_y + v) & kYMask) * kWidth);
    for (int x = start; x <= end; ++x)
    {
        Pixel& dest = dst_row[x];
        if (check == 0 || (dest & check) == 0)
        {
            const Pixel texel =
                SampleTexelRow<Depth>(st, tex_row, static_cast<int>(u_cur >> kFracBits));
            PlotTexturedPixel<Raw, Semi, Dither, Shaded>(dest, texel, x, dither_row, st, r_cur,
                                                         g_cur, b_cur);
        }
        u_cur += u_dx;
        if constexpr (Shaded)
        {
            r_cur += r_dx;
            g_cur += g_dx;
            b_cur += b_dx;
        }
    }
}

template <int Depth, bool Raw, bool Semi, bool Dither, bool Shaded>
void DrawTexturedSpan(Pixel* dst_row, int start, int end, const int* dither_row,
                      const RasterState& st, std::int64_t r_cur, std::int64_t r_dx,
                      std::int64_t g_cur, std::int64_t g_dx, std::int64_t b_cur, std::int64_t b_dx,
                      std::int64_t u_cur, std::int64_t u_dx, std::int64_t v_cur,
                      std::int64_t v_dx) noexcept
{
    if (v_dx == 0)
    {
        DrawTexturedSpanConstantV<Depth, Raw, Semi, Dither, Shaded>(
            dst_row, start, end, dither_row, st, r_cur, r_dx, g_cur, g_dx, b_cur, b_dx, u_cur, u_dx,
            v_cur);
        return;
    }
    const int check = st.check_mask;
    if constexpr (!Raw && !Semi && !Dither && !Shaded)
    {
        if (check == 0)
        {
            DrawFlatOpaqueTexturedSpan<Depth>(dst_row, start, end, st, static_cast<int>(r_cur),
                                              static_cast<int>(g_cur), static_cast<int>(b_cur),
                                              u_cur, u_dx, v_cur, v_dx);
            return;
        }
    }
    for (int x = start; x <= end; ++x)
    {
        Pixel& dest = dst_row[x];
        if (check == 0 || (dest & check) == 0)
        {
            const Pixel texel = SampleTexel<Depth>(st, static_cast<int>(u_cur >> kFracBits),
                                                   static_cast<int>(v_cur >> kFracBits));
            PlotTexturedPixel<Raw, Semi, Dither, Shaded>(dest, texel, x, dither_row, st, r_cur,
                                                         g_cur, b_cur);
        }
        u_cur += u_dx;
        v_cur += v_dx;
        if constexpr (Shaded)
        {
            r_cur += r_dx;
            g_cur += g_dx;
            b_cur += b_dx;
        }
    }
}

template <bool Semi, bool Dither, bool Shaded>
inline void PlotUntexturedPixel(Pixel& dest, int x, const int* dither_row, const RasterState& st,
                                std::int64_t r_cur, std::int64_t g_cur, std::int64_t b_cur,
                                int flat_r, int flat_g, int flat_b) noexcept
{
    const int d = Dither ? dither_row[x & kDitherMask] : 0;
    const int cr = Shaded ? static_cast<int>(r_cur >> kFracBits) : flat_r;
    const int cg = Shaded ? static_cast<int>(g_cur >> kFracBits) : flat_g;
    const int cb = Shaded ? static_cast<int>(b_cur >> kFracBits) : flat_b;
    const int r5 = ClampTo5(cr + d);
    const int g5 = ClampTo5(cg + d);
    const int b5 = ClampTo5(cb + d);
    dest = Semi ? BlendRgb(st.blend_mode, dest, r5, g5, b5, st.set_mask)
                : PackRgb5(r5, g5, b5, st.set_mask);
}

template <bool Semi, bool Dither, bool Shaded>
void DrawUntexturedSpan(Pixel* dst_row, int start, int end, const int* dither_row,
                        const RasterState& st, std::int64_t r_cur, std::int64_t r_dx,
                        std::int64_t g_cur, std::int64_t g_dx, std::int64_t b_cur,
                        std::int64_t b_dx) noexcept
{
    if constexpr (!Semi && !Dither && !Shaded)
    {
        const Pixel solid =
            PackRgb5(ClampTo5(static_cast<int>(r_cur)), ClampTo5(static_cast<int>(g_cur)),
                     ClampTo5(static_cast<int>(b_cur)), st.set_mask);
        WriteSolidSpan(dst_row, start, end, solid, st.check_mask);
        return;
    }
    const int check = st.check_mask;
    const int flat_r = static_cast<int>(r_cur);
    const int flat_g = static_cast<int>(g_cur);
    const int flat_b = static_cast<int>(b_cur);
    for (int x = start; x <= end; ++x)
    {
        Pixel& dest = dst_row[x];
        if (check == 0 || (dest & check) == 0)
        {
            PlotUntexturedPixel<Semi, Dither, Shaded>(dest, x, dither_row, st, r_cur, g_cur, b_cur,
                                                      flat_r, flat_g, flat_b);
        }
        if constexpr (Shaded)
        {
            r_cur += r_dx;
            g_cur += g_dx;
            b_cur += b_dx;
        }
    }
}

template <bool Shaded>
inline std::int64_t EvalChannelAt(const Plane& plane, int x, int y, int flat) noexcept
{
    if constexpr (Shaded)
    {
        return plane.base + (plane.dx * x) + (plane.dy * y);
    }
    return flat;
}

constexpr std::int64_t LineStep(std::int64_t delta, int steps) noexcept
{
    if (steps == 0)
    {
        return 0;
    }
    const std::int64_t round = delta < 0 ? (1 - steps) : (steps - 1);
    return ((delta * (1LL << kLineFracBits)) + round) / steps;
}

inline Attributes InterpolateLineAttributes(const Attributes& start, const Attributes& end,
                                            int step_index, int steps) noexcept
{
    Attributes attr = start;
    const int denom = std::max(1, steps);
    for (std::size_t j = 0; j < kColorChannelCount; ++j)
    {
        attr[j] += (((end[j] - attr[j]) * kOne / denom) * step_index + kOne / 2) >> kFracBits;
    }
    return attr;
}

template <int Depth, bool Raw, bool Semi>
void DrawTexturedRectRow(Pixel* dst_row, int x0, int x1, const Pixel* tex_row, int u, int du,
                         int cr, int cg, int cb, const RasterState& st) noexcept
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
            ShadeAndStoreTexel<Raw, Semi, false>(dest, texel, cr, cg, cb, 0, st);
        }
    }
}

template <int Depth>
void DrawTexturedRectRowDispatch(Pixel* dst_row, int x0, int x1, const Pixel* tex_row, int u0,
                                 int du, int cr, int cg, int cb, bool effective_raw, bool semi,
                                 const RasterState& st) noexcept
{
    const unsigned key = (effective_raw ? 2U : 0U) | (semi ? 1U : 0U);
    switch (key)
    {
    case 0U:
        DrawTexturedRectRow<Depth, false, false>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb, st);
        break;
    case 1U:
        DrawTexturedRectRow<Depth, false, true>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb, st);
        break;
    case 2U:
        DrawTexturedRectRow<Depth, true, false>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb, st);
        break;
    default:
        DrawTexturedRectRow<Depth, true, true>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb, st);
        break;
    }
}

void DrawTexturedRectRowByDepth(Pixel* dst_row, int x0, int x1, const Pixel* tex_row, int u0,
                                int du, int cr, int cg, int cb, bool effective_raw, bool semi,
                                const RasterState& st) noexcept
{
    if (st.depth == kDepth4)
    {
        DrawTexturedRectRowDispatch<kDepth4>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb,
                                             effective_raw, semi, st);
    }
    else if (st.depth == kDepth8)
    {
        DrawTexturedRectRowDispatch<kDepth8>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb,
                                             effective_raw, semi, st);
    }
    else
    {
        DrawTexturedRectRowDispatch<kDepth16>(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb,
                                              effective_raw, semi, st);
    }
}

class SoftwareVideo final : public IHostVideo
{
public:
    bool Open(SDL_Window* window);
    void Present(bool /*flush_pending*/) override;
    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_frame.display_on = on; }

    void DisplayArea(unsigned x, unsigned y) override
    {
        m_frame.display_x = static_cast<int>(x & kXMaskU);
        m_frame.display_y = static_cast<int>(y & kYMaskU);
    }

    void DisplayHorizontalRange(unsigned start, unsigned end) override
    {
        m_horizontal = end > start ? static_cast<int>((end - start) / kHorizontalClockDiv)
                                   : kDefaultHorizontal;
    }

    void DisplayVerticalRange(unsigned start, unsigned end) override
    {
        m_vertical = end > start ? static_cast<int>(end - start) : kDefaultVertical;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy) override;

    void SetAreaStart(int x, int y) override
    {
        m_left = std::max(0, x);
        m_top = std::max(0, y);
    }

    void SetAreaEnd(int x, int y) override
    {
        m_right = std::min(kXMask, x);
        m_bottom = std::min(kYMask, y);
    }

    void SetOffset(int x, int y) override
    {
        m_x = x;
        m_y = y;
    }

    void SetMask(int set, int check) override
    {
        m_set = set ? kMask : 0;
        m_check = check ? kMask : 0;
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const Word* pixels) override;
    void StoreImage(const psx::VideoRect& rect, Word* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y) override;
    int PushPrim(const Word* packets, int count) override;

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_frame; }

    bool CaptureSnapshot(std::vector<std::uint8_t>& /*vram_out*/,
                         std::vector<std::uint8_t>& /*gpu_out*/) override
    {
        return false;
    }

    bool RestoreSnapshot(std::span<const std::uint8_t> /*vram_in*/,
                         std::span<const std::uint8_t> /*gpu_in*/) override
    {
        return false;
    }

private:
    [[nodiscard]] RasterState MakeRasterState(int clut) const noexcept;
    void PlotLinePixel(int x, int y, const Attributes& attr, const Paint& paint,
                       const RasterState& st) noexcept;
    void FillUntexturedRect(int x0, int x1, int y0, int y1, const Attributes& attr, bool semi,
                            const RasterState& st) noexcept;
    void DrawTexturedRect(const Vertex& a, int x0, int x1, int y0, int y1, const Paint& paint,
                          const RasterState& st) noexcept;
    void Rect(Vertex a, int w, int h, const Paint& paint);
    void Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint);
    void DispatchTexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c, int area,
                                  int y0, int y1, int left, int right, const Paint& paint,
                                  const RasterState& st);
    void DispatchUntexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c, int area,
                                    int y0, int y1, int left, int right, const Paint& paint,
                                    const RasterState& st);
    template <int Depth>
    void DispatchModulatedTexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c,
                                           int area, int y0, int y1, int left, int right,
                                           const Paint& paint, const RasterState& st);
    template <int Depth>
    void TriangleTexturedDepth(const Vertex& a, const Vertex& b, const Vertex& c, int area, int y0,
                               int y1, int left, int right, const Paint& paint,
                               const RasterState& st);
    template <bool Raw, bool Semi, bool Dither, bool Shaded, int Depth>
    void RasterTexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c, int area, int y0,
                                int y1, int left, int right, const RasterState& st);
    template <bool Semi, bool Dither, bool Shaded>
    void RasterUntexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c, int area,
                                  int y0, int y1, int left, int right, const RasterState& st);
    int ReadPrimVertices(const Word* packets, const PrimHeader& hdr, Paint& paint,
                         std::array<Vertex, kMaxPrimVertices>& v) noexcept;
    int EmitRectPrim(const Word* packets, int count, int at, Word code, const Vertex& v0,
                     const Paint& paint);
    void Line(Vertex a, Vertex b, const Paint& paint);
    void BlitScanout24(void* buffer, int pitch, int w, int h) const noexcept;
    void BlitScanout15(void* buffer, int pitch, int w, int h) const noexcept;
    bool Scanout();
    [[nodiscard]] Word DisplayPixel24(int x, int y) const noexcept;

    void Write(int x, int y, Pixel value) noexcept
    {
        Pixel& p = m_vram[Address(x, y)];
        if ((p & m_check) == 0)
        {
            p = static_cast<Pixel>(value | m_set);
        }
    }

    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    std::array<Pixel, kVramPixelCount> m_vram{};
    psx::FrameInfo m_frame{};
    int m_horizontal = 256, m_vertical = 240;
    bool m_pal = false;
    int m_left = 0, m_top = 0, m_right = 1023, m_bottom = 511;
    int m_x = 0, m_y = 0;
    int m_set = 0, m_check = 0;
    int m_page = 0;
    int m_keep_u = 255, m_keep_v = 255, m_set_u = 0, m_set_v = 0;
    bool m_flip_x = false, m_flip_y = false, m_dither = false;
};

RasterState SoftwareVideo::MakeRasterState(int clut) const noexcept
{
    const int clut_x = (clut & kClutXMask) * kClutXStep;
    const int clut_y = (clut >> kClutYShift) & kYMask;
    const Pixel* clut_row = m_vram.data() + (static_cast<std::size_t>(clut_y) * kWidth);
    return {
        .vram = m_vram.data(),
        .clut_row = clut_row,
        .clut_base = clut_row + clut_x,
        .clut_x = clut_x,
        .page_x = (m_page & kPageXMask) * kPageXStep,
        .page_y = (m_page & kPageYBit) != 0 ? kPageYStep : 0,
        .keep_u = m_keep_u,
        .keep_v = m_keep_v,
        .set_u = m_set_u,
        .set_v = m_set_v,
        .set_mask = m_set,
        .check_mask = m_check,
        .blend_mode = (m_page >> kPageSemiShift) & kTwoBitMask,
        .depth = std::min((m_page >> kPageDepthShift) & kTwoBitMask, kDepth16),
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
    Reset();
    m_frame = {};
    m_vram.fill(0);
    SetOffset(0, 0);
    SetAreaStart(0, 0);
    SetAreaEnd(kXMask, kYMask);
    m_horizontal = kDefaultHorizontal;
    m_vertical = kDefaultVertical;
    m_pal = false;
}

void SoftwareVideo::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    constexpr std::array kWidths{256, 320, 512, 640};
    m_frame.display_w = mode.horizontal_resolution_384
                            ? kWide384Width
                            : kWidths[mode.horizontal_resolution & kTwoBitMaskU];
    m_frame.display_h = mode.vertical_resolution ? kInterlacedVertical : kDefaultVertical;
    m_frame.color_24bit = mode.rgb24 != 0;
    m_pal = mode.pal != 0;
}

void SoftwareVideo::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    m_page =
        static_cast<int>(mode.tex_x | mode.tex_y << kPageYShift |
                         mode.semi_transparency << kPageSemiShiftU | mode.bpp << kPageDepthShiftU);
    m_flip_x = mode.tex_flip_x != 0;
    m_flip_y = mode.tex_flip_y != 0;
    m_dither = mode.dither != 0;
}

void SoftwareVideo::SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy)
{
    m_keep_u = static_cast<int>(kTexWindowMax & ~(mx << kTexWindowUnitShift));
    m_keep_v = static_cast<int>(kTexWindowMax & ~(my << kTexWindowUnitShift));
    m_set_u = static_cast<int>((ox & mx & kTexWindowMask) << kTexWindowUnitShift);
    m_set_v = static_cast<int>((oy & my & kTexWindowMask) << kTexWindowUnitShift);
}

void SoftwareVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    const auto color =
        static_cast<Pixel>((r >> kColorDropBits) | ((g >> kColorDropBits) << kChannelBits) |
                           ((b >> kColorDropBits) << (2 * kChannelBits)));
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const int rx = rect.x & kXMask;
    if (rx + rect.w <= kWidth)
    {
        for (int y = 0; y < rect.h; ++y)
        {
            Pixel* row = m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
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
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(pixels);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (m_check == 0 && m_set == 0 && rect.w > 0 && rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                Pixel* row =
                    m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
                std::memcpy(row + rx, bytes, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            Write(rect.x + x, rect.y + y, core::ReadLe16(bytes));
        }
    }
}

void SoftwareVideo::StoreImage(const psx::VideoRect& rect, Word* pixels)
{
    auto* bytes = reinterpret_cast<std::uint8_t*>(pixels);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (rect.w > 0 && rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                const Pixel* row =
                    m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
                std::memcpy(bytes, row + rx, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            core::WriteLe16(bytes, m_vram[Address(rect.x + x, rect.y + y)]);
        }
    }
}

void SoftwareVideo::MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y)
{
    const int width = std::min<int>(rect.w, kWidth);
    const int height = std::min<int>(rect.h, kHeight);
    const int sx = rect.x & kXMask;
    const int dx = static_cast<int>(x & 1023U);
    const int dy = static_cast<int>(y & 511U);
    if (width <= 0 || height <= 0)
    {
        return;
    }
    if (m_check == 0 && m_set == 0 && sx + width <= kWidth && dx + width <= kWidth)
    {
        const std::size_t row_bytes = static_cast<std::size_t>(width) * sizeof(Pixel);
        for (int j = 0; j < height; ++j)
        {
            const Pixel* src_row =
                m_vram.data() + (static_cast<std::size_t>((rect.y + j) & kYMask) * kWidth) + sx;
            Pixel* dst_row =
                m_vram.data() + (static_cast<std::size_t>((dy + j) & kYMask) * kWidth) + dx;
            std::memmove(dst_row, src_row, row_bytes);
        }
        return;
    }
    std::array<Pixel, kWidth> row{};
    for (int j = 0; j < height; ++j)
    {
        for (int i = 0; i < width; ++i)
        {
            row[static_cast<std::size_t>(i)] = m_vram[Address(rect.x + i, rect.y + j)];
        }
        for (int i = 0; i < width; ++i)
        {
            Write(dx + i, dy + j, row[static_cast<std::size_t>(i)]);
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

void SoftwareVideo::FillUntexturedRect(int x0, int x1, int y0, int y1, const Attributes& attr,
                                       bool semi, const RasterState& st) noexcept
{
    const int r5 = ClampTo5(attr[0]);
    const int g5 = ClampTo5(attr[1]);
    const int b5 = ClampTo5(attr[2]);
    if (!semi)
    {
        const Pixel solid = PackRgb5(r5, g5, b5, st.set_mask);
        for (int y = y0; y <= y1; ++y)
        {
            Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
            WriteSolidSpan(dst_row, x0, x1, solid, st.check_mask);
        }
        return;
    }
    for (int y = y0; y <= y1; ++y)
    {
        Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
        for (int x = x0; x <= x1; ++x)
        {
            if (st.check_mask == 0 || (dst_row[x] & st.check_mask) == 0)
            {
                dst_row[x] = BlendRgb(st.blend_mode, dst_row[x], r5, g5, b5, st.set_mask);
            }
        }
    }
}

void SoftwareVideo::DrawTexturedRect(const Vertex& a, int x0, int x1, int y0, int y1,
                                     const Paint& paint, const RasterState& st) noexcept
{
    const int cr = a.attributes[0];
    const int cg = a.attributes[1];
    const int cb = a.attributes[2];
    const bool effective_raw =
        paint.raw || (cr == kNeutralTint && cg == kNeutralTint && cb == kNeutralTint);
    const int du = m_flip_x ? -1 : 1;
    const int u0 = a.attributes[3] + (m_flip_x ? (1 + a.x - x0) : (x0 - a.x));
    for (int y = y0; y <= y1; ++y)
    {
        const int v_raw = a.attributes[4] + (m_flip_y ? (a.y - y) : (y - a.y));
        const int v = (v_raw & st.keep_v) | st.set_v;
        const Pixel* tex_row =
            m_vram.data() + (static_cast<std::size_t>((st.page_y + v) & kYMask) * kWidth);
        Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
        DrawTexturedRectRowByDepth(dst_row, x0, x1, tex_row, u0, du, cr, cg, cb, effective_raw,
                                   paint.semi, st);
    }
}

void SoftwareVideo::Rect(Vertex a, int w, int h, const Paint& paint)
{
    const int y0 = std::max(a.y, m_top);
    const int y1 = std::min(m_bottom, a.y + h - 1);
    const int x0 = std::max(a.x, m_left);
    const int x1 = std::min(m_right, a.x + w - 1);
    if (y0 > y1 || x0 > x1)
    {
        return;
    }
    const RasterState st = MakeRasterState(paint.clut);
    if (!paint.textured)
    {
        FillUntexturedRect(x0, x1, y0, y1, a.attributes, paint.semi, st);
        return;
    }
    DrawTexturedRect(a, x0, x1, y0, y1, paint, st);
}

template <bool Raw, bool Semi, bool Dither, bool Shaded, int Depth>
void SoftwareVideo::RasterTexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c,
                                           int area, int y0, int y1, int left, int right,
                                           const RasterState& st)
{
    const Plane u_plane = AttributePlane(a, b, c, area, 3);
    const Plane v_plane = AttributePlane(a, b, c, area, 4);
    Plane r_plane{};
    Plane green_plane{};
    Plane b_plane{};
    if constexpr (Shaded)
    {
        r_plane = AttributePlane(a, b, c, area, 0);
        green_plane = AttributePlane(a, b, c, area, 1);
        b_plane = AttributePlane(a, b, c, area, 2);
    }
    EdgeStepper e0 = MakeEdgeStepper(a, b, y0);
    EdgeStepper e1 = MakeEdgeStepper(b, c, y0);
    EdgeStepper e2 = MakeEdgeStepper(c, a, y0);
    const int min_x = std::max(left, m_left);
    const int max_x = std::min(right, m_right);
    for (int y = y0; y <= y1; ++y)
    {
        int start = min_x;
        int end = max_x;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start <= end)
        {
            Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
            const std::int64_t u_cur = u_plane.base + (u_plane.dx * start) + (u_plane.dy * y);
            const std::int64_t v_cur = v_plane.base + (v_plane.dx * start) + (v_plane.dy * y);
            const std::int64_t r_cur = EvalChannelAt<Shaded>(r_plane, start, y, a.attributes[0]);
            const std::int64_t green_cur =
                EvalChannelAt<Shaded>(green_plane, start, y, a.attributes[1]);
            const std::int64_t b_cur = EvalChannelAt<Shaded>(b_plane, start, y, a.attributes[2]);
            DrawTexturedSpan<Depth, Raw, Semi, Dither, Shaded>(
                dst_row, start, end, kDither[y & kDitherMask], st, r_cur, r_plane.dx, green_cur,
                green_plane.dx, b_cur, b_plane.dx, u_cur, u_plane.dx, v_cur, v_plane.dx);
        }
        e0.Step();
        e1.Step();
        e2.Step();
    }
}

template <int Depth>
void SoftwareVideo::DispatchModulatedTexturedTriangle(const Vertex& a, const Vertex& b,
                                                      const Vertex& c, int area, int y0, int y1,
                                                      int left, int right, const Paint& paint,
                                                      const RasterState& st)
{
    const unsigned key = (paint.semi ? kKeySemi : 0U) | (paint.dither ? kKeyDither : 0U) |
                         (paint.shaded ? kKeyShaded : 0U);
    switch (key)
    {
    case 0U:
        RasterTexturedTriangle<false, false, false, false, Depth>(a, b, c, area, y0, y1, left,
                                                                  right, st);
        break;
    case kKeyShaded:
        RasterTexturedTriangle<false, false, false, true, Depth>(a, b, c, area, y0, y1, left, right,
                                                                 st);
        break;
    case kKeyDither:
        RasterTexturedTriangle<false, false, true, false, Depth>(a, b, c, area, y0, y1, left, right,
                                                                 st);
        break;
    case kKeyDitherShaded:
        RasterTexturedTriangle<false, false, true, true, Depth>(a, b, c, area, y0, y1, left, right,
                                                                st);
        break;
    case kKeySemi:
        RasterTexturedTriangle<false, true, false, false, Depth>(a, b, c, area, y0, y1, left, right,
                                                                 st);
        break;
    case kKeySemiShaded:
        RasterTexturedTriangle<false, true, false, true, Depth>(a, b, c, area, y0, y1, left, right,
                                                                st);
        break;
    case kKeySemiDither:
        RasterTexturedTriangle<false, true, true, false, Depth>(a, b, c, area, y0, y1, left, right,
                                                                st);
        break;
    default:
        RasterTexturedTriangle<false, true, true, true, Depth>(a, b, c, area, y0, y1, left, right,
                                                               st);
        break;
    }
}

template <int Depth>
void SoftwareVideo::TriangleTexturedDepth(const Vertex& a, const Vertex& b, const Vertex& c,
                                          int area, int y0, int y1, int left, int right,
                                          const Paint& paint, const RasterState& st)
{
    if (IsEffectiveRawTriangle(paint, a))
    {
        if (paint.semi)
        {
            RasterTexturedTriangle<true, true, false, false, Depth>(a, b, c, area, y0, y1, left,
                                                                    right, st);
        }
        else
        {
            RasterTexturedTriangle<true, false, false, false, Depth>(a, b, c, area, y0, y1, left,
                                                                     right, st);
        }
        return;
    }
    DispatchModulatedTexturedTriangle<Depth>(a, b, c, area, y0, y1, left, right, paint, st);
}

template <bool Semi, bool Dither, bool Shaded>
void SoftwareVideo::RasterUntexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c,
                                             int area, int y0, int y1, int left, int right,
                                             const RasterState& st)
{
    Plane r_plane{};
    Plane green_plane{};
    Plane b_plane{};
    if constexpr (Shaded)
    {
        r_plane = AttributePlane(a, b, c, area, 0);
        green_plane = AttributePlane(a, b, c, area, 1);
        b_plane = AttributePlane(a, b, c, area, 2);
    }
    EdgeStepper e0 = MakeEdgeStepper(a, b, y0);
    EdgeStepper e1 = MakeEdgeStepper(b, c, y0);
    EdgeStepper e2 = MakeEdgeStepper(c, a, y0);
    const int min_x = std::max(left, m_left);
    const int max_x = std::min(right, m_right);
    for (int y = y0; y <= y1; ++y)
    {
        int start = min_x;
        int end = max_x;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start <= end)
        {
            Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
            const std::int64_t r_cur = EvalChannelAt<Shaded>(r_plane, start, y, a.attributes[0]);
            const std::int64_t green_cur =
                EvalChannelAt<Shaded>(green_plane, start, y, a.attributes[1]);
            const std::int64_t b_cur = EvalChannelAt<Shaded>(b_plane, start, y, a.attributes[2]);
            DrawUntexturedSpan<Semi, Dither, Shaded>(dst_row, start, end, kDither[y & kDitherMask],
                                                     st, r_cur, r_plane.dx, green_cur,
                                                     green_plane.dx, b_cur, b_plane.dx);
        }
        e0.Step();
        e1.Step();
        e2.Step();
    }
}

void SoftwareVideo::DispatchTexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c,
                                             int area, int y0, int y1, int left, int right,
                                             const Paint& paint, const RasterState& st)
{
    if (st.depth == kDepth4)
    {
        TriangleTexturedDepth<kDepth4>(a, b, c, area, y0, y1, left, right, paint, st);
    }
    else if (st.depth == kDepth8)
    {
        TriangleTexturedDepth<kDepth8>(a, b, c, area, y0, y1, left, right, paint, st);
    }
    else
    {
        TriangleTexturedDepth<kDepth16>(a, b, c, area, y0, y1, left, right, paint, st);
    }
}

void SoftwareVideo::DispatchUntexturedTriangle(const Vertex& a, const Vertex& b, const Vertex& c,
                                               int area, int y0, int y1, int left, int right,
                                               const Paint& paint, const RasterState& st)
{
    const unsigned key = (paint.semi ? kKeySemi : 0U) | (paint.dither ? kKeyDither : 0U) |
                         (paint.shaded ? kKeyShaded : 0U);
    switch (key)
    {
    case 0U:
        RasterUntexturedTriangle<false, false, false>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeyShaded:
        RasterUntexturedTriangle<false, false, true>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeyDither:
        RasterUntexturedTriangle<false, true, false>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeyDitherShaded:
        RasterUntexturedTriangle<false, true, true>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeySemi:
        RasterUntexturedTriangle<true, false, false>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeySemiShaded:
        RasterUntexturedTriangle<true, false, true>(a, b, c, area, y0, y1, left, right, st);
        break;
    case kKeySemiDither:
        RasterUntexturedTriangle<true, true, false>(a, b, c, area, y0, y1, left, right, st);
        break;
    default:
        RasterUntexturedTriangle<true, true, true>(a, b, c, area, y0, y1, left, right, st);
        break;
    }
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
    const int y0 = std::max(top, m_top);
    const int y1 = std::min(bottom, m_bottom);
    if (y0 > y1 || std::max(left, m_left) > std::min(right, m_right))
    {
        return;
    }
    if (std::pair{b.x, b.y} < std::pair{a.x, a.y})
    {
        std::swap(a, b);
    }
    if (std::pair{c.x, c.y} < std::pair{a.x, a.y})
    {
        std::swap(a, c);
    }
    int area = ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
    if (area == 0)
    {
        return;
    }
    if (area < 0)
    {
        std::swap(b, c);
        area = -area;
    }
    const RasterState st = MakeRasterState(paint.clut);
    if (paint.textured)
    {
        DispatchTexturedTriangle(a, b, c, area, y0, y1, left, right, paint, st);
        return;
    }
    DispatchUntexturedTriangle(a, b, c, area, y0, y1, left, right, paint, st);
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
    const std::int64_t bias_y = dy < 0 ? 1024 : 0;
    const RasterState st = MakeRasterState(paint.clut);
    for (int i = 0; i <= steps; ++i)
    {
        const int x = a.x + static_cast<int>(((step_x * i) + (1LL << 31) - 1024) >> kLineFracBits);
        const int y =
            a.y + static_cast<int>(((step_y * i) + (1LL << 31) - bias_y) >> kLineFracBits);
        if (x < m_left || x > m_right || y < m_top || y > m_bottom)
        {
            continue;
        }
        const Attributes attr = InterpolateLineAttributes(a.attributes, b.attributes, i, steps);
        PlotLinePixel(x, y, attr, paint, st);
    }
}

int SoftwareVideo::ReadPrimVertices(const Word* packets, const PrimHeader& hdr, Paint& paint,
                                    std::array<Vertex, kMaxPrimVertices>& v) noexcept
{
    Word rgb = packets[0];
    int at = 1;
    for (unsigned i = 0; i < hdr.vertices; ++i)
    {
        if (i && hdr.shaded)
        {
            rgb = packets[at++];
        }
        const Word xy = packets[at++];
        const Word uv = hdr.textured ? packets[at++] : 0U;
        if (hdr.textured && i == 0)
        {
            paint.clut = static_cast<int>(uv >> kHalfWordShift);
        }
        if (hdr.textured && i == 1)
        {
            m_page = static_cast<int>((uv >> kHalfWordShift) & kPageMaskU);
        }
        v[i] = {core::SignExtend<kVertexCoordBits>(xy) + m_x,
                core::SignExtend<kVertexCoordBits>(xy >> kHalfWordShift) + m_y,
                {static_cast<int>(rgb & kByteMaskU),
                 static_cast<int>((rgb >> kByteShiftU) & kByteMaskU),
                 static_cast<int>((rgb >> kHalfWordShift) & kByteMaskU),
                 static_cast<int>(uv & kByteMaskU),
                 static_cast<int>((uv >> kByteShiftU) & kByteMaskU)}};
    }
    return at;
}

int SoftwareVideo::EmitRectPrim(const Word* packets, int count, int at, Word code, const Vertex& v0,
                                const Paint& paint)
{
    constexpr std::array kSizes{0, 1, 8, 16};
    const int size = kSizes[(code >> 3U) & 3U];
    if (!size && at == count)
    {
        return count;
    }
    const Word wh = size ? 0U : packets[at++];
    Rect(v0, size ? size : static_cast<int>(wh & kXMaskU),
         size ? size : static_cast<int>((wh >> kHalfWordShift) & kYMaskU), paint);
    return at;
}

int SoftwareVideo::PushPrim(const Word* packets, int count)
{
    if (!packets || count <= 0)
    {
        return 0;
    }
    const PrimHeader hdr = DecodePrimHeader(packets[0], m_dither);
    if (std::cmp_greater(hdr.words, count))
    {
        return count;
    }
    Paint paint = hdr.paint;
    std::array<Vertex, kMaxPrimVertices> v{};
    int at = ReadPrimVertices(packets, hdr, paint, v);
    if (hdr.rect)
    {
        return EmitRectPrim(packets, count, at, hdr.code, v[0], paint);
    }
    if (hdr.line)
    {
        for (unsigned i = 1; i < hdr.vertices; ++i)
        {
            Line(v[i - 1], v[i], paint);
        }
        if (hdr.line_count > 1U && at < count)
        {
            ++at;
        }
        return at;
    }
    Triangle(v[0], v[1], v[2], paint);
    if (hdr.vertices == kMaxPrimVertices)
    {
        Triangle(v[1], v[2], v[kQuadLastVertex], paint);
    }
    return at;
}

bool SoftwareVideo::Open(SDL_Window* window)
{
    if (!window)
    {
        return true;
    }
    m_renderer.reset(SDL_CreateRenderer(window, "software"));
    if (!m_renderer)
    {
        return false;
    }
    m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, kMaxTextureWidth,
                                      kMaxTextureHeight));
    return m_texture && SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST);
}

Word SoftwareVideo::DisplayPixel24(int x, int y) const noexcept
{
    const int row = m_frame.display_y + y;
    const auto byte = [&](int i) -> Word
    {
        const int pos = (x * 3) + i;
        return (m_vram[Address(m_frame.display_x + (pos / 2), row)] >> ((pos & 1) * kByteBits)) &
               kByteMaskU;
    };
    return (byte(0) << kHalfWordShift) | (byte(1) << kByteShiftU) | byte(2);
}

void SoftwareVideo::BlitScanout24(void* buffer, int pitch, int w, int h) const noexcept
{
    for (int y = 0; y < h; ++y)
    {
        const auto offset = static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(pitch);
        auto* row = reinterpret_cast<Word*>(static_cast<std::uint8_t*>(buffer) + offset);
        for (int x = 0; x < w; ++x)
        {
            row[x] = DisplayPixel24(x, y);
        }
    }
}

void SoftwareVideo::BlitScanout15(void* buffer, int pitch, int w, int h) const noexcept
{
    const int dx = m_frame.display_x & kXMask;
    const bool wraps = dx + w > kWidth;
    for (int y = 0; y < h; ++y)
    {
        const auto offset = static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(pitch);
        auto* dst = reinterpret_cast<Word*>(static_cast<std::uint8_t*>(buffer) + offset);
        const Pixel* src_row =
            m_vram.data() + (static_cast<std::size_t>((m_frame.display_y + y) & kYMask) * kWidth);
        if (!wraps)
        {
            ActiveSimdKernels().expand_row15(dst, src_row + dx, w);
            continue;
        }
        for (int x = 0; x < w; ++x)
        {
            dst[x] = ExpandRgb5551(src_row[(dx + x) & kXMask]);
        }
    }
}

bool SoftwareVideo::Scanout()
{
    const int w = m_frame.display_w;
    const int h = m_frame.display_h;
    SDL_Rect pixels{0, 0, w, h};
    void* buffer = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
    {
        return false;
    }
    if (m_frame.color_24bit)
    {
        BlitScanout24(buffer, pitch, w, h);
    }
    else
    {
        BlitScanout15(buffer, pitch, w, h);
    }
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
    const auto layout = ComputePresentLayout(width, height, {0, 0, w, h},
                                             ConsoleDisplayAspect(m_horizontal, m_vertical, m_pal));
    const SDL_FRect src{0, 0, static_cast<float>(w), static_cast<float>(h)};
    const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                        static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
    return SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst);
}

void SoftwareVideo::Present(bool /*flush_pending*/)
{
    if (!m_renderer || IsHostInBackground() || !IsHostWindowVisible())
    {
        return;
    }
    if (!SDL_RenderClear(m_renderer.get()) || (m_frame.display_on && !Scanout()) ||
        !SDL_RenderPresent(m_renderer.get()))
    {
        core::Log::Error("video", "Software presentation failed: {}", SDL_GetError());
        RequestQuit();
    }
}

}

std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window)
{
    auto video = std::make_unique<SoftwareVideo>();
    if (!video->Open(window))
    {
        return nullptr;
    }
    return video;
}
}
