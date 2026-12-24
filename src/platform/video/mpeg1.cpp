#include "platform/video/mpeg1.h"

#include "base/cpu.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <pl_mpeg.h>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
  #include <immintrin.h>
#elif defined(__ARM_NEON)
  #include <arm_neon.h>
#endif

namespace platform::media
{
namespace
{
constexpr int kYuvClipLo = 0;
constexpr int kYuvClipHi = 255;
constexpr int kYuvYOffset = 16;
constexpr int kYuvCOffset = 128;
constexpr int kYuvYScale = 76309;
constexpr int kYuvCrR = 104597;
constexpr int kYuvCbG = 25674;
constexpr int kYuvCrG = 53278;
constexpr int kYuvCbB = 132201;
constexpr int kYuvRowPair = 2;
constexpr int kRgbaBytes = 4;
constexpr std::size_t kRgbaAlphaIndex = 3U;
constexpr std::uint8_t kRgbaAlphaOpaque = 0xFFU;

inline std::uint8_t ClampByte(int v) noexcept
{
    return static_cast<std::uint8_t>(std::clamp(v, kYuvClipLo, kYuvClipHi));
}

void ConvertYuv420RowPairTailScalar(const std::uint8_t* y0, const std::uint8_t* y1,
                                    const std::uint8_t* cb, const std::uint8_t* cr,
                                    std::uint8_t* d0, std::uint8_t* d1, int col_start,
                                    int cols) noexcept
{
    for (int col = col_start; col < cols; ++col)
    {
        const int crv = static_cast<int>(cr[col]) - kYuvCOffset;
        const int cbv = static_cast<int>(cb[col]) - kYuvCOffset;
        const int r = (crv * kYuvCrR) >> 16;
        const int g = ((cbv * kYuvCbG) + (crv * kYuvCrG)) >> 16;
        const int b = (cbv * kYuvCbB) >> 16;
        const auto put = [&](std::uint8_t y_sample, std::uint8_t* dst) noexcept
        {
            const int yv = ((static_cast<int>(y_sample) - kYuvYOffset) * kYuvYScale) >> 16;
            dst[0] = ClampByte(yv + r);
            dst[1] = ClampByte(yv - g);
            dst[2] = ClampByte(yv + b);
            dst[kRgbaAlphaIndex] = kRgbaAlphaOpaque;
        };
        const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(col) * kYuvRowPair;
        const std::ptrdiff_t px0 = x * kRgbaBytes;
        const std::ptrdiff_t px1 = (x + 1) * kRgbaBytes;
        put(y0[x], d0 + px0);
        put(y0[x + 1], d0 + px1);
        put(y1[x], d1 + px0);
        put(y1[x + 1], d1 + px1);
    }
}

void ConvertYuv420ToRgbaScalarImpl(const std::uint8_t* y_plane, int y_stride,
                                   const std::uint8_t* cb_plane, const std::uint8_t* cr_plane,
                                   int c_stride, int width, int height, std::uint8_t* dst_rgba,
                                   int dst_stride_bytes) noexcept
{
    const int cols = width >> 1;
    const int rows = height >> 1;
    const auto y_step = static_cast<std::ptrdiff_t>(y_stride);
    const auto c_step = static_cast<std::ptrdiff_t>(c_stride);
    const auto d_step = static_cast<std::ptrdiff_t>(dst_stride_bytes);
    for (int row = 0; row < rows; ++row)
    {
        const auto r = static_cast<std::ptrdiff_t>(row);
        const auto* y0 = y_plane + (r * kYuvRowPair * y_step);
        const auto* y1 = y0 + y_step;
        const auto* cb = cb_plane + (r * c_step);
        const auto* cr = cr_plane + (r * c_step);
        auto* d0 = dst_rgba + (r * kYuvRowPair * d_step);
        auto* d1 = d0 + d_step;
        ConvertYuv420RowPairTailScalar(y0, y1, cb, cr, d0, d1, 0, cols);
    }
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
constexpr std::ptrdiff_t kRgbaStride4Px = 16;
constexpr std::ptrdiff_t kRgbaStride8Px = 32;
constexpr int kSse41ChromaCols = 4;
constexpr int kAvx2ChromaCols = 8;

__attribute__((target("sse4.1"))) void StoreRgba4Sse41(std::uint8_t* dst, __m128i r, __m128i g,
                                                       __m128i b) noexcept
{
    const __m128i alpha = _mm_set1_epi32(static_cast<int>(kRgbaAlphaOpaque));
    const __m128i rg32 = _mm_or_si128(r, _mm_slli_epi32(g, 8));
    const __m128i ba32 = _mm_or_si128(_mm_slli_epi32(b, 16), _mm_slli_epi32(alpha, 24));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), _mm_or_si128(rg32, ba32));
}

__attribute__((target("sse4.1"))) void
ConvertYuv420RowSse41(const std::uint8_t* y_row, std::uint8_t* dst, __m128i r_lo, __m128i r_hi,
                      __m128i g_lo, __m128i g_hi, __m128i b_lo, __m128i b_hi) noexcept
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i max_b = _mm_set1_epi32(kYuvClipHi);
    const __m128i y_off = _mm_set1_epi32(kYuvYOffset);
    const __m128i y_mul = _mm_set1_epi32(kYuvYScale);
    const __m128i y_bytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(y_row));
    const __m128i y0 = _mm_srai_epi32(
        _mm_mullo_epi32(_mm_sub_epi32(_mm_cvtepu8_epi32(y_bytes), y_off), y_mul), 16);
    const __m128i y1 = _mm_srai_epi32(
        _mm_mullo_epi32(_mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(y_bytes, 4)), y_off), y_mul),
        16);
    StoreRgba4Sse41(dst, _mm_min_epi32(_mm_max_epi32(_mm_add_epi32(y0, r_lo), zero), max_b),
                    _mm_min_epi32(_mm_max_epi32(_mm_sub_epi32(y0, g_lo), zero), max_b),
                    _mm_min_epi32(_mm_max_epi32(_mm_add_epi32(y0, b_lo), zero), max_b));
    StoreRgba4Sse41(dst + kRgbaStride4Px,
                    _mm_min_epi32(_mm_max_epi32(_mm_add_epi32(y1, r_hi), zero), max_b),
                    _mm_min_epi32(_mm_max_epi32(_mm_sub_epi32(y1, g_hi), zero), max_b),
                    _mm_min_epi32(_mm_max_epi32(_mm_add_epi32(y1, b_hi), zero), max_b));
}

__attribute__((target("sse4.1"))) void
ConvertYuv420ToRgbaSse41(const std::uint8_t* y_plane, int y_stride, const std::uint8_t* cb_plane,
                         const std::uint8_t* cr_plane, int c_stride, int width, int height,
                         std::uint8_t* dst_rgba, int dst_stride_bytes) noexcept
{
    const int cols = width >> 1;
    const int rows = height >> 1;
    const auto y_step = static_cast<std::ptrdiff_t>(y_stride);
    const auto c_step = static_cast<std::ptrdiff_t>(c_stride);
    const auto d_step = static_cast<std::ptrdiff_t>(dst_stride_bytes);
    const __m128i c_off = _mm_set1_epi32(kYuvCOffset);
    const __m128i cr_r = _mm_set1_epi32(kYuvCrR);
    const __m128i cb_g = _mm_set1_epi32(kYuvCbG);
    const __m128i cr_g = _mm_set1_epi32(kYuvCrG);
    const __m128i cb_b = _mm_set1_epi32(kYuvCbB);
    for (int row = 0; row < rows; ++row)
    {
        const auto r_idx = static_cast<std::ptrdiff_t>(row);
        const auto* y0 = y_plane + (r_idx * kYuvRowPair * y_step);
        const auto* y1 = y0 + y_step;
        const auto* cb = cb_plane + (r_idx * c_step);
        const auto* cr = cr_plane + (r_idx * c_step);
        auto* d0 = dst_rgba + (r_idx * kYuvRowPair * d_step);
        auto* d1 = d0 + d_step;
        int col = 0;
        for (; col + kSse41ChromaCols <= cols; col += kSse41ChromaCols)
        {
            std::int32_t cb_word = 0;
            std::int32_t cr_word = 0;
            std::memcpy(&cb_word, cb + col, sizeof(cb_word));
            std::memcpy(&cr_word, cr + col, sizeof(cr_word));
            const __m128i cbv = _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(cb_word)), c_off);
            const __m128i crv = _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(cr_word)), c_off);
            const __m128i r = _mm_srai_epi32(_mm_mullo_epi32(crv, cr_r), 16);
            const __m128i g = _mm_srai_epi32(
                _mm_add_epi32(_mm_mullo_epi32(cbv, cb_g), _mm_mullo_epi32(crv, cr_g)), 16);
            const __m128i b = _mm_srai_epi32(_mm_mullo_epi32(cbv, cb_b), 16);
            const __m128i r_lo = _mm_unpacklo_epi32(r, r);
            const __m128i r_hi = _mm_unpackhi_epi32(r, r);
            const __m128i green_lo = _mm_unpacklo_epi32(g, g);
            const __m128i green_hi = _mm_unpackhi_epi32(g, g);
            const __m128i b_lo = _mm_unpacklo_epi32(b, b);
            const __m128i b_hi = _mm_unpackhi_epi32(b, b);
            const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(col) * kYuvRowPair;
            const std::ptrdiff_t dst_off = x * kRgbaBytes;
            ConvertYuv420RowSse41(y0 + x, d0 + dst_off, r_lo, r_hi, green_lo, green_hi, b_lo, b_hi);
            ConvertYuv420RowSse41(y1 + x, d1 + dst_off, r_lo, r_hi, green_lo, green_hi, b_lo, b_hi);
        }
        if (col < cols)
        {
            ConvertYuv420RowPairTailScalar(y0, y1, cb, cr, d0, d1, col, cols);
        }
    }
}

__attribute__((target("avx2"))) void StoreRgba8Avx2(std::uint8_t* dst, __m256i r, __m256i g,
                                                    __m256i b) noexcept
{
    const __m256i alpha = _mm256_set1_epi32(static_cast<int>(0xFF000000U));
    const __m256i rgba = _mm256_or_si256(_mm256_or_si256(r, _mm256_slli_epi32(g, 8)),
                                         _mm256_or_si256(_mm256_slli_epi32(b, 16), alpha));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst), rgba);
}

__attribute__((target("avx2"))) void ConvertYuv420RowAvx2(const std::uint8_t* y_row,
                                                          std::uint8_t* dst, __m256i r_lo,
                                                          __m256i r_hi, __m256i g_lo, __m256i g_hi,
                                                          __m256i b_lo, __m256i b_hi) noexcept
{
    const __m256i zero = _mm256_setzero_si256();
    const __m256i max_b = _mm256_set1_epi32(kYuvClipHi);
    const __m256i y_off = _mm256_set1_epi32(kYuvYOffset);
    const __m256i y_mul = _mm256_set1_epi32(kYuvYScale);
    const __m256i y0 = _mm256_srai_epi32(
        _mm256_mullo_epi32(_mm256_sub_epi32(_mm256_cvtepu8_epi32(_mm_loadl_epi64(
                                                reinterpret_cast<const __m128i*>(y_row))),
                                            y_off),
                           y_mul),
        16);
    const __m256i y1 = _mm256_srai_epi32(
        _mm256_mullo_epi32(_mm256_sub_epi32(_mm256_cvtepu8_epi32(_mm_loadl_epi64(
                                                reinterpret_cast<const __m128i*>(y_row + 8))),
                                            y_off),
                           y_mul),
        16);
    StoreRgba8Avx2(dst, _mm256_min_epi32(_mm256_max_epi32(_mm256_add_epi32(y0, r_lo), zero), max_b),
                   _mm256_min_epi32(_mm256_max_epi32(_mm256_sub_epi32(y0, g_lo), zero), max_b),
                   _mm256_min_epi32(_mm256_max_epi32(_mm256_add_epi32(y0, b_lo), zero), max_b));
    StoreRgba8Avx2(dst + kRgbaStride8Px,
                   _mm256_min_epi32(_mm256_max_epi32(_mm256_add_epi32(y1, r_hi), zero), max_b),
                   _mm256_min_epi32(_mm256_max_epi32(_mm256_sub_epi32(y1, g_hi), zero), max_b),
                   _mm256_min_epi32(_mm256_max_epi32(_mm256_add_epi32(y1, b_hi), zero), max_b));
}

__attribute__((target("avx2"))) void
ConvertYuv420RowPairAvx2(const std::uint8_t* y0, const std::uint8_t* y1, const std::uint8_t* cb,
                         const std::uint8_t* cr, std::uint8_t* d0, std::uint8_t* d1,
                         int col) noexcept
{
    const __m256i c_off = _mm256_set1_epi32(kYuvCOffset);
    const __m256i dup_lo = _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3);
    const __m256i dup_hi = _mm256_setr_epi32(4, 4, 5, 5, 6, 6, 7, 7);
    const __m256i cbv = _mm256_sub_epi32(
        _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(cb + col))), c_off);
    const __m256i crv = _mm256_sub_epi32(
        _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(cr + col))), c_off);
    const __m256i r = _mm256_srai_epi32(_mm256_mullo_epi32(crv, _mm256_set1_epi32(kYuvCrR)), 16);
    const __m256i g =
        _mm256_srai_epi32(_mm256_add_epi32(_mm256_mullo_epi32(cbv, _mm256_set1_epi32(kYuvCbG)),
                                           _mm256_mullo_epi32(crv, _mm256_set1_epi32(kYuvCrG))),
                          16);
    const __m256i b = _mm256_srai_epi32(_mm256_mullo_epi32(cbv, _mm256_set1_epi32(kYuvCbB)), 16);
    const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(col) * kYuvRowPair;
    const std::ptrdiff_t off = x * kRgbaBytes;
    const __m256i rl = _mm256_permutevar8x32_epi32(r, dup_lo);
    const __m256i rh = _mm256_permutevar8x32_epi32(r, dup_hi);
    const __m256i gl = _mm256_permutevar8x32_epi32(g, dup_lo);
    const __m256i gh = _mm256_permutevar8x32_epi32(g, dup_hi);
    const __m256i bl = _mm256_permutevar8x32_epi32(b, dup_lo);
    const __m256i bh = _mm256_permutevar8x32_epi32(b, dup_hi);
    ConvertYuv420RowAvx2(y0 + x, d0 + off, rl, rh, gl, gh, bl, bh);
    ConvertYuv420RowAvx2(y1 + x, d1 + off, rl, rh, gl, gh, bl, bh);
}

__attribute__((target("avx2"))) void
ConvertYuv420ToRgbaAvx2(const std::uint8_t* y_plane, int y_stride, const std::uint8_t* cb_plane,
                        const std::uint8_t* cr_plane, int c_stride, int width, int height,
                        std::uint8_t* dst_rgba, int dst_stride_bytes) noexcept
{
    const int cols = width >> 1;
    const int rows = height >> 1;
    const auto y_step = static_cast<std::ptrdiff_t>(y_stride);
    const auto c_step = static_cast<std::ptrdiff_t>(c_stride);
    const auto d_step = static_cast<std::ptrdiff_t>(dst_stride_bytes);
    for (int row = 0; row < rows; ++row)
    {
        const auto r_idx = static_cast<std::ptrdiff_t>(row);
        const auto* y0 = y_plane + (r_idx * kYuvRowPair * y_step);
        const auto* y1 = y0 + y_step;
        const auto* cb = cb_plane + (r_idx * c_step);
        const auto* cr = cr_plane + (r_idx * c_step);
        auto* d0 = dst_rgba + (r_idx * kYuvRowPair * d_step);
        auto* d1 = d0 + d_step;
        int col = 0;
        for (; col + kAvx2ChromaCols <= cols; col += kAvx2ChromaCols)
        {
            ConvertYuv420RowPairAvx2(y0, y1, cb, cr, d0, d1, col);
        }
        if (col < cols)
        {
            ConvertYuv420RowPairTailScalar(y0, y1, cb, cr, d0, d1, col, cols);
        }
    }
}
#elif defined(__ARM_NEON)
void ConvertYuv420ToRgbaNeon(const std::uint8_t* y_plane, int y_stride,
                             const std::uint8_t* cb_plane, const std::uint8_t* cr_plane,
                             int c_stride, int width, int height, std::uint8_t* dst_rgba,
                             int dst_stride_bytes) noexcept
{
    const int cols = width >> 1;
    const int rows = height >> 1;
    const int32x4_t c_off = vdupq_n_s32(kYuvCOffset);
    const int32x4_t y_off = vdupq_n_s32(kYuvYOffset);
    const int32x4_t y_mul = vdupq_n_s32(kYuvYScale);
    const int32x4_t cr_r = vdupq_n_s32(kYuvCrR);
    const int32x4_t cb_g = vdupq_n_s32(kYuvCbG);
    const int32x4_t cr_g = vdupq_n_s32(kYuvCrG);
    const int32x4_t cb_b = vdupq_n_s32(kYuvCbB);
    const int32x4_t zero = vdupq_n_s32(0);
    const int32x4_t max_b = vdupq_n_s32(kYuvClipHi);
    const uint8x8_t alpha = vdup_n_u8(0xFFU);
    auto clamp_u16 = [&](int32x4_t v) noexcept
    { return vqmovun_s32(vminq_s32(vmaxq_s32(v, zero), max_b)); };
    for (int row = 0; row < rows; ++row)
    {
        const auto* y0 = y_plane + (row * 2 * y_stride);
        const auto* y1 = y0 + y_stride;
        const auto* cb = cb_plane + (row * c_stride);
        const auto* cr = cr_plane + (row * c_stride);
        auto* d0 = dst_rgba + (row * 2 * dst_stride_bytes);
        auto* d1 = d0 + dst_stride_bytes;
        int col = 0;
        for (; col + 4 <= cols; col += 4)
        {
            const uint8x8_t cb8 =
                vreinterpret_u8_u32(vdup_n_u32(static_cast<std::uint32_t>(cb[col]) |
                                               (static_cast<std::uint32_t>(cb[col + 1]) << 8) |
                                               (static_cast<std::uint32_t>(cb[col + 2]) << 16) |
                                               (static_cast<std::uint32_t>(cb[col + 3]) << 24)));
            const uint8x8_t cr8 =
                vreinterpret_u8_u32(vdup_n_u32(static_cast<std::uint32_t>(cr[col]) |
                                               (static_cast<std::uint32_t>(cr[col + 1]) << 8) |
                                               (static_cast<std::uint32_t>(cr[col + 2]) << 16) |
                                               (static_cast<std::uint32_t>(cr[col + 3]) << 24)));
            const int32x4_t cbv =
                vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(vmovl_u8(cb8)))), c_off);
            const int32x4_t crv =
                vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(vmovl_u8(cr8)))), c_off);
            const int32x4_t r = vshrq_n_s32(vmulq_s32(crv, cr_r), 16);
            const int32x4_t g =
                vshrq_n_s32(vaddq_s32(vmulq_s32(cbv, cb_g), vmulq_s32(crv, cr_g)), 16);
            const int32x4_t b = vshrq_n_s32(vmulq_s32(cbv, cb_b), 16);
            const int32x4x2_t r2 = vzipq_s32(r, r);
            const int32x4x2_t g2 = vzipq_s32(g, g);
            const int32x4x2_t b2 = vzipq_s32(b, b);
            const int x = col * 2;
            const auto do_row = [&](const std::uint8_t* yr, std::uint8_t* dr) noexcept
            {
                const uint16x8_t y16 = vmovl_u8(vld1_u8(yr + x));
                const int32x4_t y_lo = vshrq_n_s32(
                    vmulq_s32(vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(y16))), y_off),
                              y_mul),
                    16);
                const int32x4_t y_hi = vshrq_n_s32(
                    vmulq_s32(
                        vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(vget_high_u16(y16))), y_off),
                        y_mul),
                    16);
                uint8x8x4_t rgba;
                rgba.val[0] = vqmovn_u16(vcombine_u16(clamp_u16(vaddq_s32(y_lo, r2.val[0])),
                                                      clamp_u16(vaddq_s32(y_hi, r2.val[1]))));
                rgba.val[1] = vqmovn_u16(vcombine_u16(clamp_u16(vsubq_s32(y_lo, g2.val[0])),
                                                      clamp_u16(vsubq_s32(y_hi, g2.val[1]))));
                rgba.val[2] = vqmovn_u16(vcombine_u16(clamp_u16(vaddq_s32(y_lo, b2.val[0])),
                                                      clamp_u16(vaddq_s32(y_hi, b2.val[1]))));
                rgba.val[3] = alpha;
                vst4_u8(dr + (x * 4), rgba);
            };
            do_row(y0, d0);
            do_row(y1, d1);
        }
        if (col < cols)
        {
            ConvertYuv420RowPairTailScalar(y0, y1, cb, cr, d0, d1, col, cols);
        }
    }
}
#endif

using YuvConvertFn = void (*)(const std::uint8_t*, int, const std::uint8_t*, const std::uint8_t*,
                              int, int, int, std::uint8_t*, int) noexcept;

struct YuvSimdKernels
{
    const char* name = "scalar";
    YuvConvertFn convert = &ConvertYuv420ToRgbaScalarImpl;
};

enum class YuvSimdIsa : std::uint8_t
{
    Scalar = 0U,
    Sse41 = 1U,
    Avx2 = 2U,
    Neon = 3U,
};

constexpr std::array<YuvSimdKernels, 4> kYuvSimdTable = {{
    {"scalar", &ConvertYuv420ToRgbaScalarImpl},
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    {"sse4.1", &ConvertYuv420ToRgbaSse41},
    {"avx2", &ConvertYuv420ToRgbaAvx2},
#else
    {"scalar", &ConvertYuv420ToRgbaScalarImpl},
    {"scalar", &ConvertYuv420ToRgbaScalarImpl},
#endif
#if defined(__ARM_NEON)
    {"neon", &ConvertYuv420ToRgbaNeon},
#else
    {"scalar", &ConvertYuv420ToRgbaScalarImpl},
#endif
}};

YuvSimdIsa SelectYuvSimdIsa() noexcept
{
    const core::CPUFeatureSet cpu = core::CPUFeatures();
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    if (cpu.avx2)
    {
        return YuvSimdIsa::Avx2;
    }
    if (cpu.sse4_1)
    {
        return YuvSimdIsa::Sse41;
    }
    return YuvSimdIsa::Scalar;
#elif defined(__ARM_NEON)
    if (cpu.neon)
    {
        return YuvSimdIsa::Neon;
    }
    return YuvSimdIsa::Scalar;
#else
    (void)cpu;
    return YuvSimdIsa::Scalar;
#endif
}

const YuvSimdKernels& ActiveYuvSimd() noexcept
{
    static std::atomic<std::uint32_t> s_gen{0U};
    static std::atomic<YuvSimdIsa> s_isa{YuvSimdIsa::Scalar};
    const std::uint32_t gen = core::CPUFeaturesGeneration();
    if (gen != s_gen.load(std::memory_order_acquire)) [[unlikely]]
    {
        s_isa.store(SelectYuvSimdIsa(), std::memory_order_release);
        s_gen.store(gen, std::memory_order_release);
    }
    return kYuvSimdTable[static_cast<std::size_t>(s_isa.load(std::memory_order_acquire))];
}

constexpr std::size_t kAhead = 6;
constexpr int kHeight = 1080;
constexpr int kAspectNumerator = 4;
constexpr int kAspectDenominator = 3;
constexpr std::size_t kFrames = 462;
constexpr std::uint8_t kSequence = 0xb3;
constexpr std::uint8_t kEnd = 0xb7;
constexpr std::size_t kCodeBytes = 4;
constexpr std::size_t kSequenceBytes = 12;
constexpr std::uint8_t kRate60 = 8;
constexpr std::uint8_t kNibble = 0x0f;
constexpr std::array kHeights{720, kHeight, 1440};

using PictureOffsets = std::array<std::size_t, kFrames>;

bool ValidHeader(std::span<const std::uint8_t> data)
{
    constexpr std::array<std::uint8_t, kCodeBytes> kStart{0, 0, 1, kSequence};
    constexpr std::array<std::uint8_t, kCodeBytes> kStop{0, 0, 1, kEnd};
    if (data.size() < kSequenceBytes || !std::ranges::equal(data.first(kCodeBytes), kStart) ||
        !std::ranges::equal(data.last(kCodeBytes), kStop))
    {
        return false;
    }
    constexpr int kByteBits = 8;
    const auto shape = data.subspan(kCodeBytes, kCodeBytes);
    const int width = (shape[0] << 4) | (shape[1] >> 4);
    const int height = ((shape[1] & kNibble) << kByteBits) | shape[2];
    return (shape.back() & kNibble) == kRate60 && std::ranges::contains(kHeights, height) &&
           width * kAspectDenominator == height * kAspectNumerator;
}

bool AcceptCode(std::span<const std::uint8_t> data, std::size_t offset, std::size_t& count,
                PictureOffsets& offsets)
{
    const auto part = data.subspan(offset);
    const auto code = part[kCodeBytes - 1];
    if (code == kSequence)
    {
        return part.size() >= kSequenceBytes &&
               std::ranges::equal(data.subspan(kCodeBytes, kCodeBytes),
                                  part.subspan(kCodeBytes, kCodeBytes));
    }
    if (code != 0)
    {
        return code != kEnd;
    }
    constexpr std::uint8_t kTypeMask = 7;
    constexpr std::size_t kPictureHeader = 8;
    if (part.size() < kPictureHeader || count == offsets.size())
    {
        return false;
    }
    const auto type = (part[kCodeBytes + 1] >> 3) & kTypeMask;
    if (type != 1 && (type != 2 || count == 0))
    {
        return false;
    }
    offsets[count++] = offset;
    return true;
}

bool IndexStream(std::span<const std::uint8_t> data, PictureOffsets& offsets)
{
    if (!ValidHeader(data))
    {
        return false;
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i + kCodeBytes < data.size(); ++i)
    {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1)
        {
            continue;
        }
        if (!AcceptCode(data, i, count, offsets))
        {
            return false;
        }
    }
    return count == kFrames;
}

class MpegMovie final : public platform::IMovieSource
{
public:
    explicit MpegMovie(std::vector<std::byte> bytes) : m_bytes(std::move(bytes)) {}

    bool Start(int required_height, bool probe, int limit)
    {
        auto* raw = reinterpret_cast<std::uint8_t*>(m_bytes.data());
        if (!IndexStream({raw, m_bytes.size()}, m_offsets))
        {
            return false;
        }
        Reset();
        m_height = plm_video_get_height(m_decoder.get());
        m_width = plm_video_get_width(m_decoder.get());
        if (!std::ranges::contains(kHeights, m_height) ||
            m_width * kAspectDenominator != m_height * kAspectNumerator ||
            (required_height != 0 && required_height != m_height) ||
            (limit != 0 && m_height > limit))
        {
            return false;
        }
        if (probe)
        {
            if (!KeepsPace())
            {
                return false;
            }
            Reset();
        }
        return !Frame(0).pixels.empty();
    }

    platform::MovieFrame Frame(std::uint64_t tick) override
    {
        if (tick >= kFrames || tick + 1 < m_next)
        {
            return {};
        }
        plm_frame_t* picture = nullptr;
        while (m_next <= tick)
        {
            if (m_next != 0)
            {
                Feed();
            }
            picture = plm_video_decode(m_decoder.get());
            if (!picture || !std::cmp_equal(picture->width, m_width) ||
                !std::cmp_equal(picture->height, m_height))
            {
                return {};
            }
            ++m_next;
        }
        if (picture)
        {
            constexpr int kBytes = sizeof(std::uint32_t);
            m_pixels.resize(static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height));
            ConvertYuv420ToRgba(picture->y.data, static_cast<int>(picture->y.width),
                                picture->cb.data, picture->cr.data,
                                static_cast<int>(picture->cb.width), m_width, m_height,
                                reinterpret_cast<std::uint8_t*>(m_pixels.data()), m_width * kBytes);
        }
        return {static_cast<unsigned>(m_width), static_cast<unsigned>(m_height), m_pixels};
    }

    void Exchange(std::vector<std::uint32_t>& next) { m_pixels.swap(next); }

private:
    void Reset()
    {
        constexpr std::size_t kBufferBytes = 64UZ * 1024;
        m_next = 0;
        m_sent = 0;
        m_decoder.reset();
        m_buffer = plm_buffer_create_with_capacity(kBufferBytes);
        if (m_buffer == nullptr)
        {
            return;
        }
        Feed();
        m_decoder.reset(plm_video_create_with_buffer(m_buffer, 1));
        if (m_decoder == nullptr)
        {
            // The decoder adopts the buffer only when creation succeeds.
            plm_buffer_destroy(m_buffer);
            m_buffer = nullptr;
            return;
        }
        plm_video_set_no_delay(m_decoder.get(), 1);
    }

    void Feed()
    {
        constexpr std::size_t kLookAhead = 8;
        const auto next = m_next + 1;
        const auto end = next < kFrames ? m_offsets[static_cast<std::size_t>(next)] + kLookAhead
                                        : m_bytes.size();
        auto* raw = reinterpret_cast<std::uint8_t*>(m_bytes.data());
        plm_buffer_write(m_buffer, raw + m_sent, end - m_sent);
        m_sent = end;
        if (next == kFrames)
        {
            plm_buffer_signal_end(m_buffer);
        }
    }

    bool KeepsPace()
    {
        constexpr auto kSampleFrames = 30U;
        constexpr auto kProbeRate = 72;
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        for (unsigned i = 0; i < kSampleFrames; ++i)
        {
            if (Frame(i).pixels.empty())
            {
                return false;
            }
            if (i + 1 == kAhead)
            {
                start = Clock::now();
            }
            if (i >= kAhead && Clock::now() - start > std::chrono::seconds(i - kAhead + 1) /
                                                          static_cast<double>(kProbeRate))
            {
                return false;
            }
        }
        return true;
    }

    PictureOffsets m_offsets{};
    std::size_t m_sent = 0;
    plm_buffer_t* m_buffer = nullptr;
    std::vector<std::byte> m_bytes;
    std::unique_ptr<plm_video_t, decltype(&plm_video_destroy)> m_decoder{nullptr,
                                                                         plm_video_destroy};
    std::uint64_t m_next = 0;
    int m_height = 0;
    int m_width = 0;
    std::vector<std::uint32_t> m_pixels;
};

class BufferedMovie final : public platform::IMovieSource
{
public:
    explicit BufferedMovie(std::unique_ptr<MpegMovie> source) : m_source(std::move(source)) {}

    BufferedMovie(const BufferedMovie&) = delete;
    BufferedMovie& operator=(const BufferedMovie&) = delete;

    ~BufferedMovie() override
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_space.notify_one();
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    bool Start()
    {
        for (; m_ready < kAhead; ++m_ready)
        {
            if (!Store(m_ready))
            {
                return false;
            }
        }
        m_worker = std::thread([this] { Fill(); });
        return true;
    }

    platform::MovieFrame Frame(std::uint64_t tick) override
    {
        const std::scoped_lock lock(m_mutex);
        if (tick >= kFrames || m_failed || (m_last && tick < *m_last))
        {
            return {};
        }
        if (!m_last || *m_last != tick)
        {
            m_last = tick;
            if (tick < m_ready)
            {
                m_visible.swap(m_ring[static_cast<std::size_t>(tick % kAhead)]);
                m_used = tick + 1;
            }
            else
            {
                ++m_repeats;
                m_used = m_ready;
            }
            m_space.notify_one();
        }
        return {m_width, m_height, m_visible};
    }

    [[nodiscard]] unsigned Repeats() const noexcept override { return m_repeats; }

private:
    bool Store(std::uint64_t tick)
    {
        const auto frame = m_source->Frame(tick);
        if (frame.pixels.empty())
        {
            return false;
        }
        if (tick == 0)
        {
            m_width = frame.width;
            m_height = frame.height;
        }
        m_source->Exchange(m_ring[static_cast<std::size_t>(tick % kAhead)]);
        return true;
    }

    void Fill()
    {
        std::unique_lock lock(m_mutex);
        while (m_ready < kFrames)
        {
            m_space.wait(lock, [this] { return m_stop || m_ready - m_used < kAhead; });
            if (m_stop)
            {
                return;
            }
            const auto tick = m_ready;
            lock.unlock();
            const auto ok = Store(tick);
            lock.lock();
            if (!ok)
            {
                m_failed = true;
                return;
            }
            ++m_ready;
        }
    }

    std::unique_ptr<MpegMovie> m_source;
    std::mutex m_mutex;
    std::condition_variable m_space;
    std::thread m_worker;
    std::array<std::vector<std::uint32_t>, kAhead> m_ring;
    std::vector<std::uint32_t> m_visible;
    std::optional<std::uint64_t> m_last;
    std::uint64_t m_used = 0;
    std::uint64_t m_ready = 0;
    unsigned m_width = 0;
    unsigned m_height = 0;
    unsigned m_repeats = 0;
    bool m_stop = false;
    bool m_failed = false;
};
}

int OpeningDisplayHeight()
{
    auto* window = static_cast<SDL_Window*>(platform::HostWindowHandle().value);
    if (window == nullptr)
    {
        return kHeight;
    }
    const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    return mode == nullptr ? kHeight
                           : std::min(mode->h, mode->w * kAspectDenominator / kAspectNumerator);
}

const char* ActiveYuvSimdName() noexcept
{
    return ActiveYuvSimd().name;
}

void ConvertYuv420ToRgbaScalar(const std::uint8_t* y_plane, int y_stride,
                               const std::uint8_t* cb_plane, const std::uint8_t* cr_plane,
                               int c_stride, int width, int height, std::uint8_t* dst_rgba,
                               int dst_stride_bytes) noexcept
{
    ConvertYuv420ToRgbaScalarImpl(y_plane, y_stride, cb_plane, cr_plane, c_stride, width, height,
                                  dst_rgba, dst_stride_bytes);
}

void ConvertYuv420ToRgba(const std::uint8_t* y_plane, int y_stride, const std::uint8_t* cb_plane,
                         const std::uint8_t* cr_plane, int c_stride, int width, int height,
                         std::uint8_t* dst_rgba, int dst_stride_bytes) noexcept
{
    if (y_plane == nullptr || cb_plane == nullptr || cr_plane == nullptr || dst_rgba == nullptr ||
        width < 2 || height < 2)
    {
        return;
    }
    ActiveYuvSimd().convert(y_plane, y_stride, cb_plane, cr_plane, c_stride, width, height,
                            dst_rgba, dst_stride_bytes);
}

std::unique_ptr<platform::IMovieSource> OpenMovie(std::vector<std::byte> bytes, int required_height,
                                                  bool probe, int limit, bool buffered)
{
    auto movie = std::make_unique<MpegMovie>(std::move(bytes));
    if (!movie->Start(required_height, probe, limit))
    {
        return {};
    }
    if (buffered)
    {
        auto queue = std::make_unique<BufferedMovie>(std::move(movie));
        if (!queue->Start())
        {
            return {};
        }
        return queue;
    }
    return movie;
}
}
