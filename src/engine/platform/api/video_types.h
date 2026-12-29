#pragma once

#include <algorithm>
#include <cstdint>

namespace platform::gfx
{

inline constexpr int kMinSceneryBrightness = 50;
inline constexpr int kFullSceneryBrightness = 100;

inline constexpr int kVsyncAuto = 0;
inline constexpr int kVsyncOff = 1;
inline constexpr int kVsyncOn = 2;
inline constexpr int kVsyncLimitless = 3;

enum class VsyncMode : int
{
    Auto = kVsyncAuto,
    Off = kVsyncOff,
    On = kVsyncOn,
    Limitless = kVsyncLimitless,
};

enum class AspectMode : int
{
    Fit = 0,
    FitCrt = 1,
    Integer = 2,
    ZoomFill = 3,
    Stretch = 4,
};

enum class TextureFilter : int
{
    Nearest = 0,
    Bilinear = 1,
    SharpBilinear = 2,
    PixelArtAA = 3,
    PixelArtSmooth = 4,
};

enum class TextureScale : int
{
    Off = 0,
    Scale2x = 2,
    Scale4x = 4,
    Scale8x = 8,
    Scale16x = 16,
};

enum class TextureScaleAlgo : int
{
    Mmpx = 1,
};

enum class AntiAliasMode : int
{
    Off = 0,
    Msaa2x = 1,
    Msaa4x = 2,
    Ssaa2x = 3,
};

enum class DitherMode : int
{
    Auto = 0,
    Off = 1,
    On = 2,
    Deband = 3,
};

enum class OutputFilter : int
{
    SharpBilinear = 0,
    Nearest = 1,
    Bilinear = 2,
    Bicubic = 3,
    PixelArtAA = 4,
    Lanczos = 5,
    Cas = 6,
    Fsr1 = 7,
    PixelArtSmooth = 8,
};

enum class PostAaMode : int
{
    None = 0,
    Fxaa = 1,
    Smaa = 2,
    Cmaa2 = 3,
};

enum class DisplayEffect : int
{
    None = 0,
    Crt = 1,
    CrtHeavy = 2,
    Ntsc = 3,
    Lcd = 4,
    NtscCrt = 5,
    NtscCrtHeavy = 6,
    SelectiveGlow = 7,
    CoolShadows = 8,
};

enum class TexturePolicy : int
{
    All = 0,
    PolysOnly = 1,
    SpritesOnly = 2,
    Smart = 3,
};

enum class MotionInterpolationMode : int
{
    Off = 0,
    Standard = 1,
    Smooth = 2,
    Fluid = 3,
};

enum class PostFilter : int
{
    None = 0,
    Fxaa = 1,
    Crt = 2,
    FxaaCrt = 3,
    Smaa = 4,
    CrtHeavy = 5,
    Ntsc = 6,
    Lcd = 7,
    SmaaCrt = 8,
    SmaaCrtHeavy = 9,
};

enum class BattleOcclusionMode : std::uint8_t
{
    Off = 0,
    Silhouette = 1,
    Translucent = 2,
    Contour = 3,
    Watercolor = 4,
    SoftWindow = 5,
    FresnelGlass = 6,
    ChrysmEcho = 7,
    BacklitRim = 8,
    DitherStipple = 9,
    SoftCutaway = 10,
};

enum class LayerIsolationDebugMode : std::uint8_t
{
    Composite = 0,
    WorldOnly = 1,
    GameUIOnly = 2,
    TopFadeOnly = 3,
    Disabled = 4,
};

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

struct GPUBusy
{
    float percent = 0.0F;
    bool whole_device = false;
};

inline constexpr float kDefaultMaxAnisotropy = 8.0F;
inline constexpr float kMaxAnisotropyLimit = 16.0F;

struct SamplerAnisotropyState
{
    bool enabled = false;
    float max_anisotropy = 1.0F;
};

[[nodiscard]] constexpr SamplerAnisotropyState
ResolveSamplerAnisotropy(bool linear_filter, bool device_anisotropy_supported,
                         float requested_max = kDefaultMaxAnisotropy) noexcept
{
    if (!linear_filter || !device_anisotropy_supported || !(requested_max > 1.0F))
    {
        return {};
    }
    const float clamped = std::min(requested_max, kMaxAnisotropyLimit);
    return {.enabled = true, .max_anisotropy = clamped};
}

enum class GpuAdapterClass : std::uint8_t
{
    Desktop,
    SteamDeck,
    PerformanceApu,
    Integrated,
    Basic,
};

struct VulkanDeviceFeatures
{
    bool anisotropy = false;
    bool depth_clamping = false;
    bool clip_distance = false;
    bool indirect_draw_first_instance = false;
};

struct VulkanDeviceProfile
{
    std::uint32_t api_major = 1U;
    std::uint32_t api_minor = 0U;
    VulkanDeviceFeatures features{};
    bool use_vulkan_options = true;
};

[[nodiscard]] constexpr std::uint32_t MakeVulkanApiVersion(std::uint32_t major, std::uint32_t minor,
                                                           std::uint32_t patch = 0U) noexcept
{
    constexpr std::uint32_t kMajorShift = 22U;
    constexpr std::uint32_t kMinorShift = 12U;
    return (major << kMajorShift) | (minor << kMinorShift) | patch;
}

} // namespace platform::gfx
