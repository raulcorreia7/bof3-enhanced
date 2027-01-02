#pragma once

#include "engine/core/math/math.h"
#include "engine/platform/api/video_types.h"

#include <array>
#include <cmath>
#include <cstddef>

namespace platform::gfx
{

[[nodiscard]] inline float ClampHdrPeakNits(float nits) noexcept
{
    return std::isfinite(nits) ? core::math::Clamp(nits, 200.0F, 4000.0F) : 1000.0F;
}

[[nodiscard]] inline float ClampHdrPaperWhiteNits(float nits) noexcept
{
    return std::isfinite(nits) ? core::math::Clamp(nits, 80.0F, 500.0F) : 200.0F;
}

[[nodiscard]] inline float HdrHeadroom(const HdrConfig& cfg, HdrSwapchainMode active) noexcept
{
    if (active == HdrSwapchainMode::Sdr)
    {
        return 1.0F;
    }
    const float peak = ClampHdrPeakNits(cfg.peak_nits);
    const float paper = ClampHdrPaperWhiteNits(cfg.paper_white_nits);
    return core::math::Max(1.0F, peak / paper);
}

// ST2084 (PQ) transfer functions normalized to 10,000 nits reference peak.
inline constexpr float kPqM1 = 0.1593017578125F;
inline constexpr float kPqM2 = 78.84375F;
inline constexpr float kPqC1 = 0.8359375F;
inline constexpr float kPqC2 = 18.8515625F;
inline constexpr float kPqC3 = 18.6875F;
inline constexpr float kPqRefNits = 10000.0F;
inline constexpr float kScRgbRefNits = 80.0F;

[[nodiscard]] inline float LinearToPq(float nits_norm) noexcept
{
    const float y = core::math::Clamp(nits_norm, 0.0F, 1.0F);
    if (y <= 0.0F)
    {
        return 0.0F;
    }
    const float ym1 = std::pow(y, kPqM1);
    const float num = kPqC1 + (kPqC2 * ym1);
    const float den = 1.0F + (kPqC3 * ym1);
    return std::pow(num / den, kPqM2);
}

[[nodiscard]] inline float PqToLinear(float pq) noexcept
{
    const float e = core::math::Clamp(pq, 0.0F, 1.0F);
    if (e <= 0.0F)
    {
        return 0.0F;
    }
    const float ep = std::pow(e, 1.0F / kPqM2);
    const float num = core::math::Max(ep - kPqC1, 0.0F);
    const float den = core::math::Max(kPqC2 - (kPqC3 * ep), 1e-6F);
    return std::pow(num / den, 1.0F / kPqM1);
}

// ITU-R BT.2087 exact linear Rec.709 (sRGB primaries) -> Rec.2020 matrix.
[[nodiscard]] inline std::array<float, 3> Rec709ToRec2020(const std::array<float, 3>& rgb) noexcept
{
    return {
        (0.6274039F * rgb[0]) + (0.3292830F * rgb[1]) + (0.0433131F * rgb[2]),
        (0.0690973F * rgb[0]) + (0.9195404F * rgb[1]) + (0.0113623F * rgb[2]),
        (0.0163914F * rgb[0]) + (0.0880133F * rgb[1]) + (0.8955953F * rgb[2]),
    };
}

[[nodiscard]] inline float TonemapReinhardChannel(float x, float white_point) noexcept
{
    const float v = core::math::Max(x, 0.0F);
    const float wp = core::math::Max(white_point, 1.0F);
    if (wp <= 1.001F)
    {
        return v / (1.0F + v);
    }
    const float wp2 = wp * wp;
    return (v * (1.0F + (v / wp2))) / (1.0F + v);
}

[[nodiscard]] inline std::array<float, 3> TonemapReinhard(const std::array<float, 3>& rgb,
                                                          float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    return {
        core::math::Min(TonemapReinhardChannel(rgb[0], h * 2.0F), h),
        core::math::Min(TonemapReinhardChannel(rgb[1], h * 2.0F), h),
        core::math::Min(TonemapReinhardChannel(rgb[2], h * 2.0F), h),
    };
}

// Narkowicz ACES fitted curve scaled cleanly to target display headroom.
[[nodiscard]] inline std::array<float, 3> TonemapAces(const std::array<float, 3>& rgb,
                                                      float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    const auto curve = [h](float x) noexcept
    {
        const float v = core::math::Max(x, 0.0F) / h;
        const float num = v * ((2.51F * v) + 0.03F);
        const float den = (v * ((2.43F * v) + 0.59F)) + 0.14F;
        return core::math::Clamp(num / core::math::Max(den, 1e-6F), 0.0F, 1.0F) * h;
    };
    return {curve(rgb[0]), curve(rgb[1]), curve(rgb[2])};
}

// Compact AgX-inspired sigmoid (log-encoded inset/outset) supporting HDR headroom.
[[nodiscard]] inline float AgxContrastApprox(float x) noexcept
{
    const float v = core::math::Clamp(x, 0.0F, 1.0F);
    const float x2 = v * v;
    const float x4 = x2 * x2;
    return (15.5F * x4 * x2) - (40.14F * x4 * v) + (31.96F * x4) - (6.868F * x2 * v) +
           (0.4298F * x2) + (0.1191F * v) - 0.00232F;
}

[[nodiscard]] inline std::array<float, 3> TonemapAgx(const std::array<float, 3>& rgb,
                                                     float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    const std::array<float, 3> scaled{core::math::Max(rgb[0], 0.0F) / h,
                                      core::math::Max(rgb[1], 0.0F) / h,
                                      core::math::Max(rgb[2], 0.0F) / h};
    const std::array<float, 3> inset{
        (0.842479F * scaled[0]) + (0.0784336F * scaled[1]) + (0.0792237F * scaled[2]),
        (0.0423282F * scaled[0]) + (0.8784686F * scaled[1]) + (0.0791661F * scaled[2]),
        (0.0423756F * scaled[0]) + (0.0784336F * scaled[1]) + (0.8791430F * scaled[2]),
    };
    constexpr float kMinEv = -12.47393F;
    constexpr float kMaxEv = 4.026069F;
    std::array<float, 3> curved{};
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        const float ev =
            core::math::Clamp(std::log2(core::math::Max(inset[i], 1e-6F)), kMinEv, kMaxEv);
        const float norm = (ev - kMinEv) / (kMaxEv - kMinEv);
        curved[i] = core::math::Max(AgxContrastApprox(norm), 0.0F);
    }
    const std::array<float, 3> outset{
        (1.1968790F * curved[0]) - (0.0980208F * curved[1]) - (0.0990297F * curved[2]),
        (-0.0528968F * curved[0]) + (1.1519031F * curved[1]) - (0.0989611F * curved[2]),
        (-0.0529716F * curved[0]) - (0.0980434F * curved[1]) + (1.1510736F * curved[2]),
    };
    return {
        core::math::Clamp(std::pow(core::math::Max(outset[0], 0.0F), 2.2F), 0.0F, 1.0F) * h,
        core::math::Clamp(std::pow(core::math::Max(outset[1], 0.0F), 2.2F), 0.0F, 1.0F) * h,
        core::math::Clamp(std::pow(core::math::Max(outset[2], 0.0F), 2.2F), 0.0F, 1.0F) * h,
    };
}

[[nodiscard]] inline float LinearChannelToSrgb(float v) noexcept
{
    const float c = core::math::Clamp(v, 0.0F, 1.0F);
    if (c <= 0.0031308F)
    {
        return c * 12.92F;
    }
    return (1.055F * std::pow(c, 1.0F / 2.4F)) - 0.055F;
}

[[nodiscard]] inline std::array<float, 3>
TonemapRetroHighlightRolloff(const std::array<float, 3>& rgb, float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    const std::array<float, 3> color{core::math::Max(rgb[0], 0.0F), core::math::Max(rgb[1], 0.0F),
                                     core::math::Max(rgb[2], 0.0F)};
    const float peak = core::math::Max(core::math::Max(color[0], color[1]), color[2]);
    if (peak <= h)
    {
        return color;
    }
    const float scale = h / core::math::Max(peak, 1e-6F);
    const float g = 1.0F - (1.0F / ((0.15F * (peak - h)) + 1.0F));
    return {
        (color[0] * scale) + ((h - (color[0] * scale)) * g),
        (color[1] * scale) + ((h - (color[1] * scale)) * g),
        (color[2] * scale) + ((h - (color[2] * scale)) * g),
    };
}

namespace detail
{
struct LabFloat
{
    float l = 0.0F;
    float a = 0.0F;
    float b = 0.0F;
};

// Bjorn Ottosson's Oklab matrices (https://bottosson.github.io/posts/oklab/).
// The particle color ramp and neutral shoulder both operate on linear Rec.709.
[[nodiscard]] inline LabFloat LinearToOklab(const std::array<float, 3>& rgb) noexcept
{
    const auto [r, g, b] = rgb;
    const float l = std::cbrt(0.4122214708F * r + 0.5363325363F * g + 0.0514459929F * b);
    const float m = std::cbrt(0.2119034982F * r + 0.6806995451F * g + 0.1073969566F * b);
    const float s = std::cbrt(0.0883024619F * r + 0.2817188376F * g + 0.6299787005F * b);
    return {
        0.2104542553F * l + 0.7936177850F * m - 0.0040720468F * s,
        1.9779984951F * l - 2.4285922050F * m + 0.4505937099F * s,
        0.0259040371F * l + 0.7827717662F * m - 0.8086757660F * s,
    };
}

[[nodiscard]] inline std::array<float, 3> OklabToLinear(LabFloat lab) noexcept
{
    const float l_cbrt = lab.l + 0.3963377774F * lab.a + 0.2158037573F * lab.b;
    const float m_cbrt = lab.l - 0.1055613458F * lab.a - 0.0638541728F * lab.b;
    const float s_cbrt = lab.l - 0.0894841775F * lab.a - 1.2914855480F * lab.b;
    const float l = l_cbrt * l_cbrt * l_cbrt;
    const float m = m_cbrt * m_cbrt * m_cbrt;
    const float s = s_cbrt * s_cbrt * s_cbrt;
    return {
        4.0767416621F * l - 3.3077115913F * m + 0.2309699292F * s,
        -1.2684380046F * l + 2.6097574011F * m - 0.3413193965F * s,
        -0.0041960863F * l - 0.7034186147F * m + 1.7076147010F * s,
    };
}

// Match restoreHighlightHue in color_space.slang before scaling by display headroom.
[[nodiscard]] inline std::array<float, 3>
RestoreHighlightHue(const std::array<float, 3>& source, const std::array<float, 3>& mapped) noexcept
{
    const auto hue = LinearToOklab(source);
    auto lab = LinearToOklab(mapped);
    const float source_c2 = hue.a * hue.a + hue.b * hue.b;
    const float mapped_c2 = lab.a * lab.a + lab.b * lab.b;
    constexpr float kNeutralChromaSquared = 1e-8F;
    if (core::math::Min(source_c2, mapped_c2) <= kNeutralChromaSquared)
    {
        return mapped;
    }
    const float scale = std::sqrt(mapped_c2 / source_c2);
    lab.a = hue.a * scale;
    lab.b = hue.b * scale;
    auto rgb = OklabToLinear(lab);
    const float peak = core::math::Max(core::math::Max(rgb[0], rgb[1]), rgb[2]);
    if (peak > 1.0F)
    {
        const float gray = lab.l * lab.l * lab.l;
        const float chroma_scale = (1.0F - gray) / core::math::Max(peak - gray, 1e-6F);
        rgb = OklabToLinear({lab.l, lab.a * chroma_scale, lab.b * chroma_scale});
    }
    for (float& c : rgb)
    {
        c = core::math::Clamp(c, 0.0F, 1.0F);
    }
    return rgb;
}
} // namespace detail

[[nodiscard]] inline std::array<float, 3> TonemapShoulderNeutral(const std::array<float, 3>& rgb,
                                                                 float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    std::array<float, 3> color{core::math::Max(rgb[0], 0.0F) / h, core::math::Max(rgb[1], 0.0F) / h,
                               core::math::Max(rgb[2], 0.0F) / h};
    constexpr float kStartCompression = 0.76F;
    constexpr float kDesaturation = 0.15F;
    const float peak = core::math::Max(core::math::Max(color[0], color[1]), color[2]);
    if (peak <= kStartCompression)
    {
        return {color[0] * h, color[1] * h, color[2] * h};
    }
    constexpr float kD = 1.0F - kStartCompression;
    const float new_peak = 1.0F - ((kD * kD) / (peak + kD - kStartCompression));
    const float scale = new_peak / core::math::Max(peak, 1e-6F);
    for (float& c : color)
    {
        c *= scale;
    }
    const float g = 1.0F - (1.0F / ((kDesaturation * (peak - new_peak)) + 1.0F));
    auto mapped = color;
    for (float& c : mapped)
    {
        c = core::math::Clamp(c + ((new_peak - c) * g), 0.0F, 1.0F);
    }
    const auto rgb_out = detail::RestoreHighlightHue(color, mapped);
    return {rgb_out[0] * h, rgb_out[1] * h, rgb_out[2] * h};
}

[[nodiscard]] inline std::array<float, 3> TonemapKhronosPbrNeutral(const std::array<float, 3>& rgb,
                                                                   float headroom) noexcept
{
    return TonemapShoulderNeutral(rgb, headroom);
}

[[nodiscard]] inline std::array<float, 3> ApplyTonemap(const std::array<float, 3>& rgb,
                                                       TonemapMode mode, float headroom) noexcept
{
    const float h = core::math::Max(headroom, 1.0F);
    switch (mode)
    {
    case TonemapMode::None:
        return TonemapRetroHighlightRolloff(rgb, h);
    case TonemapMode::Reinhard:
        return TonemapReinhard(rgb, h);
    case TonemapMode::Aces:
        return TonemapAces(rgb, h);
    case TonemapMode::Agx:
        return TonemapAgx(rgb, h);
    case TonemapMode::KhronosPbrNeutral:
        return TonemapKhronosPbrNeutral(rgb, h);
    }
    return {core::math::Clamp(rgb[0], 0.0F, h), core::math::Clamp(rgb[1], 0.0F, h),
            core::math::Clamp(rgb[2], 0.0F, h)};
}

[[nodiscard]] inline std::array<float, 3> EncodeHdrOutput(const std::array<float, 3>& linear_rgb,
                                                          HdrSwapchainMode swapchain_mode,
                                                          float paper_white_nits, float peak_nits,
                                                          TonemapMode tonemap) noexcept
{
    const float paper = ClampHdrPaperWhiteNits(paper_white_nits);
    const float peak = ClampHdrPeakNits(peak_nits);
    const float headroom =
        swapchain_mode == HdrSwapchainMode::Sdr ? 1.0F : core::math::Max(1.0F, peak / paper);
    const auto mapped = ApplyTonemap(linear_rgb, tonemap, headroom);
    if (swapchain_mode == HdrSwapchainMode::ScRgbLinear)
    {
        const float scale = paper / kScRgbRefNits;
        return {mapped[0] * scale, mapped[1] * scale, mapped[2] * scale};
    }
    if (swapchain_mode == HdrSwapchainMode::Hdr10Pq)
    {
        const auto rec2020 = Rec709ToRec2020(mapped);
        const float scale = paper / kPqRefNits;
        return {
            LinearToPq(core::math::Max(rec2020[0], 0.0F) * scale),
            LinearToPq(core::math::Max(rec2020[1], 0.0F) * scale),
            LinearToPq(core::math::Max(rec2020[2], 0.0F) * scale),
        };
    }
    return {
        LinearChannelToSrgb(mapped[0]),
        LinearChannelToSrgb(mapped[1]),
        LinearChannelToSrgb(mapped[2]),
    };
}

} // namespace platform::gfx
