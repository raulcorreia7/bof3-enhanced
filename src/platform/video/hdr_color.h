#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace platform::gfx
{

enum class HdrMode : std::uint8_t
{
    Off = 0,
    Auto = 1,
    On = 2,
};

enum class TonemapMode : std::uint8_t
{
    None = 0,
    Reinhard = 1,
    Aces = 2,
    Agx = 3,
    KhronosPbrNeutral = 4,
};

enum class HdrSwapchainMode : std::uint8_t
{
    Sdr = 0,
    ScRgbLinear = 1,
    Hdr10Pq = 2,
};

struct HdrConfig
{
    HdrMode mode = HdrMode::Off;
    TonemapMode tonemap = TonemapMode::None;
    float peak_nits = 1000.0F;
    float paper_white_nits = 200.0F;

    [[nodiscard]] bool operator==(const HdrConfig&) const noexcept = default;
};

[[nodiscard]] inline float ClampHdrPeakNits(float nits) noexcept
{
    return std::isfinite(nits) ? std::clamp(nits, 200.0F, 4000.0F) : 1000.0F;
}

[[nodiscard]] inline float ClampHdrPaperWhiteNits(float nits) noexcept
{
    return std::isfinite(nits) ? std::clamp(nits, 80.0F, 500.0F) : 200.0F;
}

[[nodiscard]] inline float HdrHeadroom(const HdrConfig& cfg, HdrSwapchainMode active) noexcept
{
    if (active == HdrSwapchainMode::Sdr)
    {
        return 1.0F;
    }
    const float peak = ClampHdrPeakNits(cfg.peak_nits);
    const float paper = ClampHdrPaperWhiteNits(cfg.paper_white_nits);
    return std::max(1.0F, peak / paper);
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
    const float y = std::clamp(nits_norm, 0.0F, 1.0F);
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
    const float e = std::clamp(pq, 0.0F, 1.0F);
    if (e <= 0.0F)
    {
        return 0.0F;
    }
    const float ep = std::pow(e, 1.0F / kPqM2);
    const float num = std::max(ep - kPqC1, 0.0F);
    const float den = std::max(kPqC2 - (kPqC3 * ep), 1e-6F);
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
    const float v = std::max(x, 0.0F);
    const float wp = std::max(white_point, 1.0F);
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
    const float h = std::max(headroom, 1.0F);
    return {
        std::min(TonemapReinhardChannel(rgb[0], h * 2.0F), h),
        std::min(TonemapReinhardChannel(rgb[1], h * 2.0F), h),
        std::min(TonemapReinhardChannel(rgb[2], h * 2.0F), h),
    };
}

// Narkowicz ACES fitted curve scaled cleanly to target display headroom.
[[nodiscard]] inline std::array<float, 3> TonemapAces(const std::array<float, 3>& rgb,
                                                      float headroom) noexcept
{
    const float h = std::max(headroom, 1.0F);
    const auto curve = [h](float x) noexcept
    {
        const float v = std::max(x, 0.0F) / h;
        const float num = v * ((2.51F * v) + 0.03F);
        const float den = (v * ((2.43F * v) + 0.59F)) + 0.14F;
        return std::clamp(num / std::max(den, 1e-6F), 0.0F, 1.0F) * h;
    };
    return {curve(rgb[0]), curve(rgb[1]), curve(rgb[2])};
}

// Compact AgX-inspired sigmoid (log-encoded inset/outset) supporting HDR headroom.
[[nodiscard]] inline float AgxContrastApprox(float x) noexcept
{
    const float v = std::clamp(x, 0.0F, 1.0F);
    const float x2 = v * v;
    const float x4 = x2 * x2;
    return (15.5F * x4 * x2) - (40.14F * x4 * v) + (31.96F * x4) - (6.868F * x2 * v) +
           (0.4298F * x2) + (0.1191F * v) - 0.00232F;
}

[[nodiscard]] inline std::array<float, 3> TonemapAgx(const std::array<float, 3>& rgb,
                                                     float headroom) noexcept
{
    const float h = std::max(headroom, 1.0F);
    const std::array<float, 3> scaled{std::max(rgb[0], 0.0F) / h, std::max(rgb[1], 0.0F) / h,
                                      std::max(rgb[2], 0.0F) / h};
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
        const float ev = std::clamp(std::log2(std::max(inset[i], 1e-6F)), kMinEv, kMaxEv);
        const float norm = (ev - kMinEv) / (kMaxEv - kMinEv);
        curved[i] = std::max(AgxContrastApprox(norm), 0.0F);
    }
    const std::array<float, 3> outset{
        (1.1968790F * curved[0]) - (0.0980208F * curved[1]) - (0.0990297F * curved[2]),
        (-0.0528968F * curved[0]) + (1.1519031F * curved[1]) - (0.0989611F * curved[2]),
        (-0.0529716F * curved[0]) - (0.0980434F * curved[1]) + (1.1510736F * curved[2]),
    };
    return {
        std::clamp(std::pow(std::max(outset[0], 0.0F), 2.2F), 0.0F, 1.0F) * h,
        std::clamp(std::pow(std::max(outset[1], 0.0F), 2.2F), 0.0F, 1.0F) * h,
        std::clamp(std::pow(std::max(outset[2], 0.0F), 2.2F), 0.0F, 1.0F) * h,
    };
}

[[nodiscard]] inline std::array<float, 3> TonemapKhronosPbrNeutral(const std::array<float, 3>& rgb,
                                                                   float headroom) noexcept
{
    const float h = std::max(headroom, 1.0F);
    std::array<float, 3> color{std::max(rgb[0], 0.0F) / h, std::max(rgb[1], 0.0F) / h,
                               std::max(rgb[2], 0.0F) / h};
    constexpr float kStartCompression = 0.8F - 0.04F;
    constexpr float kDesaturation = 0.15F;
    const float x = std::min({color[0], color[1], color[2]});
    const float offset = x < 0.08F ? (x - (6.25F * x * x)) : 0.04F;
    for (float& c : color)
    {
        c -= offset;
    }
    const float peak = std::max({color[0], color[1], color[2]});
    if (peak < kStartCompression)
    {
        return {std::clamp(color[0], 0.0F, 1.0F) * h, std::clamp(color[1], 0.0F, 1.0F) * h,
                std::clamp(color[2], 0.0F, 1.0F) * h};
    }
    constexpr float kD = 1.0F - kStartCompression;
    const float new_peak = 1.0F - ((kD * kD) / (peak + kD - kStartCompression));
    const float scale = new_peak / std::max(peak, 1e-6F);
    for (float& c : color)
    {
        c *= scale;
    }
    const float g = 1.0F - (1.0F / ((kDesaturation * (peak - new_peak)) + 1.0F));
    for (float& c : color)
    {
        c = std::clamp(c + ((new_peak - c) * g), 0.0F, 1.0F) * h;
    }
    return color;
}

[[nodiscard]] inline std::array<float, 3> ApplyTonemap(const std::array<float, 3>& rgb,
                                                       TonemapMode mode, float headroom) noexcept
{
    const float h = std::max(headroom, 1.0F);
    switch (mode)
    {
    case TonemapMode::None:
        return {std::clamp(rgb[0], 0.0F, h), std::clamp(rgb[1], 0.0F, h),
                std::clamp(rgb[2], 0.0F, h)};
    case TonemapMode::Reinhard:
        return TonemapReinhard(rgb, h);
    case TonemapMode::Aces:
        return TonemapAces(rgb, h);
    case TonemapMode::Agx:
        return TonemapAgx(rgb, h);
    case TonemapMode::KhronosPbrNeutral:
        return TonemapKhronosPbrNeutral(rgb, h);
    }
    return {std::clamp(rgb[0], 0.0F, h), std::clamp(rgb[1], 0.0F, h), std::clamp(rgb[2], 0.0F, h)};
}

[[nodiscard]] inline std::array<float, 3> EncodeHdrOutput(const std::array<float, 3>& linear_rgb,
                                                          HdrSwapchainMode swapchain_mode,
                                                          float paper_white_nits, float peak_nits,
                                                          TonemapMode tonemap) noexcept
{
    const float paper = ClampHdrPaperWhiteNits(paper_white_nits);
    const float peak = ClampHdrPeakNits(peak_nits);
    const float headroom =
        swapchain_mode == HdrSwapchainMode::Sdr ? 1.0F : std::max(1.0F, peak / paper);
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
            LinearToPq(std::max(rec2020[0], 0.0F) * scale),
            LinearToPq(std::max(rec2020[1], 0.0F) * scale),
            LinearToPq(std::max(rec2020[2], 0.0F) * scale),
        };
    }
    return {
        std::pow(std::clamp(mapped[0], 0.0F, 1.0F), 1.0F / 2.2F),
        std::pow(std::clamp(mapped[1], 0.0F, 1.0F), 1.0F / 2.2F),
        std::pow(std::clamp(mapped[2], 0.0F, 1.0F), 1.0F / 2.2F),
    };
}

} // namespace platform::gfx
