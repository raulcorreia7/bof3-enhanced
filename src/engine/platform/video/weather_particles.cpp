#include "engine/platform/video/weather_particles.h"

#include "engine/core/text/strings.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

namespace platform::gfx
{
namespace
{
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kPi2 = 2.0F * kPi;
constexpr float kMaxDtSec = 0.1F;
constexpr float kMinLifeSec = 0.05F;
constexpr float kMaxIntensity = 2.0F;
constexpr float kInv255 = 1.0F / 255.0F;
constexpr float kSplashGroundMinY = 0.62F;
constexpr float kSplashGroundMaxY = 0.96F;
constexpr float kMinEmissiveForLight = 0.35F;
constexpr std::uint32_t kDefaultSeed = 0x9E3779B9U;
constexpr std::uint32_t kInitialLightID = 0x70000000U;
constexpr std::uint32_t kRgbMask = 0xFFFFFFU;
constexpr std::uint32_t kChannelMask = 0xFFU;
constexpr unsigned kRedShift = 16U;
constexpr unsigned kGreenShift = 8U;
constexpr std::size_t kAreaOverrideCount = 512U;
constexpr std::uint32_t kLightSerialMask = (1U << 28U) - 1U;

// Xorshift32 parameters and 24-bit mantissa normalization.
constexpr unsigned kRngShiftA = 13U;
constexpr unsigned kRngShiftB = 17U;
constexpr unsigned kRngShiftC = 5U;
constexpr float kInv24BitRange = 1.0F / 16777216.0F;

// Spawn, simulation, and emission constants.
constexpr float kFrontLayerChance = 0.35F;
constexpr float kEmitMinSizeScale = 0.25F;
constexpr float kEmitDefaultSize = 6.0F;
constexpr float kEmitRainVx = -0.10F;
constexpr float kEmitRainMinSpeed = 0.9F;
constexpr float kEmitRainWidth = 2.2F;
constexpr float kEmitRainHeight = 20.0F;
constexpr float kEmitSandMinSpeed = 0.6F;
constexpr float kEmitSandVyMin = -0.04F;
constexpr float kEmitSandVyMax = 0.06F;
constexpr float kEmitSplashWidth = 12.0F;
constexpr float kEmitSplashHeight = 6.0F;
constexpr float kEmitBeamWidth = 5.5F;
constexpr float kEmitBeamHeight = 28.0F;
constexpr float kEmitStarScale = 1.15F;
constexpr float kEmitDefaultAlpha = 0.64F;
constexpr float kEmitSpeedMinMul = 0.45F;
constexpr float kEmitSpeedMaxMul = 1.15F;

constexpr float kSnowSwayFreq = 2.4F;
constexpr float kSnowSwayAmp = 0.08F;
constexpr float kFireflySwayFreqX = 1.8F;
constexpr float kFireflySwayFreqY = 2.2F;
constexpr float kFireflySwayAmp = 0.05F;
constexpr float kRainSplashChanceRate = 4.5F;
constexpr float kRainSplashInitW = 10.0F;
constexpr float kRainSplashInitH = 5.0F;
constexpr float kRainSplashLife = 0.24F;
constexpr float kRainSplashR = 0.82F;
constexpr float kRainSplashG = 0.91F;
constexpr float kRainSplashB = 1.0F;
constexpr float kRainSplashA = 0.55F;
constexpr float kRainSplashGrowX = 26.0F;
constexpr float kRainSplashGrowY = 13.0F;
constexpr float kBoundsMin = -0.25F;
constexpr float kBoundsMaxX = 1.25F;
constexpr float kBoundsMaxY = 1.2F;

constexpr float kMinVisibleAlpha = 0.004F;
constexpr float kHalf = 0.5F;
constexpr float kTwinkleBase = 0.55F;
constexpr float kTwinkleAmp = 0.45F;
constexpr float kTwinkleFreq = 7.5F;
constexpr float kAmbientLightGain = 0.31F;
constexpr float kEffectLightGain = 0.20F;
constexpr float kLightIntensityMax = 0.42F;
constexpr float kLightIntensityMin = 0.02F;
constexpr float kBaseViewWidth = 320.0F;
constexpr float kBaseViewHeight = 240.0F;
constexpr float kLightRadiusBase = 28.0F;
constexpr float kLightRadiusSizeScale = 2.5F;
constexpr float kVelocityStretchX = 1.85F;
constexpr float kVelocityStretchY = 0.48F;
constexpr float kFullConeThreshold = kPi - 1.0e-4F;
constexpr float kMinVelAlignLenSq = 1.0e-4F;
constexpr float kMinAlphaScale = 0.1F;
constexpr float kMaxAlphaScale = 1.5F;
constexpr float kSrgbLinearCut = 0.04045F;
constexpr float kLinearSrgbCut = 0.0031308F;
constexpr float kSrgbLinearDiv = 12.92F;
constexpr float kSrgbCurveOff = 0.055F;
constexpr float kSrgbCurveDiv = 1.055F;
constexpr float kSrgbExp = 2.4F;
constexpr float kInvSrgbExp = 1.0F / 2.4F;
constexpr float kColorEps = 1.0e-4F;
constexpr std::uint8_t kParticleFlagVelocityAligned = 1U << 0U;
constexpr std::uint8_t kParticleFlagWorldAnchored = 1U << 1U;
constexpr std::uint8_t kParticleFlagOklabShift = 1U << 2U;
constexpr std::uint8_t kParticleFlagAnimatedLifetime = 1U << 3U;
constexpr std::uint8_t kParticleFlagAmbient = 1U << 4U;
constexpr float kAnimatedKindFracBase = 0.125F;
constexpr float kAnimatedKindFracSpan = 0.25F;

// Ambient spawn parameter ranges per weather family.
struct Range
{
    float lo = 0.0F;
    float hi = 0.0F;
};

struct RainSpec
{
    float wind_bias = 0.0F;
    Range vy{};
    float sx = 0.0F;
    float sy = 0.0F;
    float alpha = 0.0F;
};

constexpr Range kRainXRange{-0.08F, 1.18F};
constexpr float kRainStartY = -0.06F;
constexpr Range kRainLifeRange{0.65F, 0.95F};
constexpr float kRainBaseR = 0.72F;
constexpr float kRainBaseG = 0.84F;
constexpr RainSpec kRainNormal{-0.10F, {1.05F, 1.40F}, 2.0F, 18.0F, 0.34F};
constexpr RainSpec kRainStorm{-0.32F, {1.45F, 1.85F}, 2.6F, 24.0F, 0.44F};

struct SnowSpec
{
    Range size{};
    float wind_bias = 0.0F;
    Range vy{};
    float alpha = 0.0F;
};

constexpr Range kSnowXRange{-0.10F, 1.15F};
constexpr float kSnowStartY = -0.04F;
constexpr Range kSnowLifeRange{3.2F, 5.8F};
constexpr float kSnowBaseR = 0.96F;
constexpr float kSnowBaseG = 0.98F;
constexpr SnowSpec kSnowNormal{{2.4F, 5.2F}, -0.04F, {0.11F, 0.22F}, 0.46F};
constexpr SnowSpec kSnowBlizzard{{3.0F, 6.2F}, -0.45F, {0.32F, 0.52F}, 0.54F};

constexpr Range kFireflySize{6.0F, 10.5F};
constexpr Range kFireflyX{0.05F, 0.95F};
constexpr Range kFireflyY{0.15F, 0.88F};
constexpr Range kFireflyVx{-0.03F, 0.03F};
constexpr Range kFireflyVy{-0.03F, 0.02F};
constexpr Range kFireflyLife{3.5F, 6.5F};
constexpr float kFireflyG = 0.92F;
constexpr float kFireflyB = 0.42F;
constexpr float kFireflyAlpha = 0.80F;
constexpr float kFireflyEmissive = 0.68F;

constexpr Range kEmberSize{3.5F, 7.2F};
constexpr Range kEmberX{0.02F, 0.98F};
constexpr Range kEmberY{0.75F, 1.05F};
constexpr Range kEmberVxBias{-0.08F, 0.10F};
constexpr Range kEmberVy{-0.34F, -0.14F};
constexpr Range kEmberLife{1.8F, 3.6F};
constexpr float kEmberG = 0.48F;
constexpr float kEmberB = 0.16F;
constexpr float kEmberAlpha = 0.68F;

constexpr Range kDustDiameter{1.2F, 2.6F};
constexpr Range kDustLife{2.8F, 5.2F};
constexpr Range kDustAlpha{0.08F, 0.16F};
constexpr float kWispLength = 16.0F;
constexpr float kWispWidth = 1.3F;

constexpr Range kChrysmSize{5.5F, 10.0F};
constexpr float kChrysmCyanChance = 0.65F;
constexpr Range kChrysmX{0.06F, 0.94F};
constexpr Range kChrysmY{0.10F, 0.90F};
constexpr Range kChrysmVx{-0.02F, 0.02F};
constexpr Range kChrysmVy{-0.07F, -0.02F};
constexpr Range kChrysmLife{1.8F, 3.8F};
constexpr float kChrysmCyanR = 0.45F;
constexpr float kChrysmCyanG = 0.95F;
constexpr float kChrysmGoldG = 0.86F;
constexpr float kChrysmGoldB = 0.48F;
constexpr float kChrysmAlpha = 0.84F;
constexpr float kChrysmEmissive = 0.65F;

constexpr Range kLeafSize{5.5F, 9.0F};
constexpr float kLeafPetalChance = 0.45F;
constexpr Range kLeafX{-0.05F, 1.05F};
constexpr float kLeafStartY = -0.04F;
constexpr Range kLeafVxBias{-0.06F, 0.08F};
constexpr Range kLeafVy{0.11F, 0.20F};
constexpr float kLeafAspect = 0.75F;
constexpr Range kLeafLife{3.5F, 6.2F};
constexpr float kPetalR = 0.96F;
constexpr float kPetalG = 0.68F;
constexpr float kPetalB = 0.74F;
constexpr float kLeafR = 0.62F;
constexpr float kLeafG = 0.80F;
constexpr float kLeafB = 0.36F;
constexpr float kLeafAlpha = 0.78F;

// Base ambient spawn rates (particles/sec at intensity = 1.0).
constexpr float kRateRain = 140.0F;
constexpr float kRateStorm = 260.0F;
constexpr float kRateSnow = 42.0F;
constexpr float kRateBlizzard = 125.0F;
constexpr float kRateDust = 16.0F;
constexpr float kRateFireflies = 30.0F;
constexpr float kRateEmbers = 36.0F;
constexpr float kRateSandstorm = 54.0F;
constexpr float kRateChrysm = 46.0F;
constexpr float kRateLeaves = 36.0F;

struct ParticleSOA
{
    std::array<float, kMaxWeatherParticles> pos_x{};
    std::array<float, kMaxWeatherParticles> pos_y{};
    std::array<float, kMaxWeatherParticles> vel_x{};
    std::array<float, kMaxWeatherParticles> vel_y{};
    std::array<float, kMaxWeatherParticles> size_x{};
    std::array<float, kMaxWeatherParticles> size_y{};
    std::array<float, kMaxWeatherParticles> life{};
    std::array<float, kMaxWeatherParticles> max_life{};
    std::array<float, kMaxWeatherParticles> phase{};
    std::array<float, kMaxWeatherParticles> r{};
    std::array<float, kMaxWeatherParticles> g{};
    std::array<float, kMaxWeatherParticles> b{};
    std::array<float, kMaxWeatherParticles> end_r{};
    std::array<float, kMaxWeatherParticles> end_g{};
    std::array<float, kMaxWeatherParticles> end_b{};
    std::array<float, kMaxWeatherParticles> a{};
    std::array<float, kMaxWeatherParticles> emissive{};
    std::array<std::uint32_t, kMaxWeatherParticles> light_id{};
    std::array<float, kMaxWeatherParticles> gravity{};
    std::array<float, kMaxWeatherParticles> drag{};
    std::array<std::uint8_t, kMaxWeatherParticles> kind{};
    std::array<std::uint8_t, kMaxWeatherParticles> layer{};
    std::array<std::uint8_t, kMaxWeatherParticles> flags{};
    std::size_t count = 0U;
    std::uint32_t rng = kDefaultSeed;
    std::uint32_t light_serial = 0U;
    static constexpr std::uint16_t kUnsetArea = 0xFFFFU;
    std::uint16_t ambient_area = kUnsetArea;
    WeatherPreset ambient_preset = WeatherPreset::Clear;
    float spawn_accum = 0.0F;
    float wind_time = 0.0F;

    void Reset() noexcept
    {
        count = 0U;
        wind_time = 0.0F;
        ambient_area = kUnsetArea;
        spawn_accum = 0.0F;
    }

    [[nodiscard]] float NextFloat01() noexcept
    {
        std::uint32_t x = rng;
        x ^= x << kRngShiftA;
        x ^= x >> kRngShiftB;
        x ^= x << kRngShiftC;
        rng = x != 0U ? x : kDefaultSeed;
        return static_cast<float>(rng & kRgbMask) * kInv24BitRange;
    }

    [[nodiscard]] float NextRange(float lo, float hi) noexcept
    {
        return lo + ((hi - lo) * NextFloat01());
    }

    [[nodiscard]] float NextIn(Range range) noexcept { return NextRange(range.lo, range.hi); }

    void RemoveAt(std::size_t idx) noexcept
    {
        if (idx >= count)
        {
            return;
        }
        const std::size_t last = count - 1U;
        if (idx != last)
        {
            pos_x[idx] = pos_x[last];
            pos_y[idx] = pos_y[last];
            vel_x[idx] = vel_x[last];
            vel_y[idx] = vel_y[last];
            size_x[idx] = size_x[last];
            size_y[idx] = size_y[last];
            life[idx] = life[last];
            max_life[idx] = max_life[last];
            phase[idx] = phase[last];
            r[idx] = r[last];
            g[idx] = g[last];
            b[idx] = b[last];
            end_r[idx] = end_r[last];
            end_g[idx] = end_g[last];
            end_b[idx] = end_b[last];
            a[idx] = a[last];
            emissive[idx] = emissive[last];
            light_id[idx] = light_id[last];
            gravity[idx] = gravity[last];
            drag[idx] = drag[last];
            kind[idx] = kind[last];
            layer[idx] = layer[last];
            flags[idx] = flags[last];
        }
        --count;
    }
};

struct WeatherState
{
    std::mutex mutex;
    std::atomic<std::size_t> active_count{0U};
    std::atomic<bool> vanilla_disabled_atomic{false};
    std::atomic<bool> has_weather_config{false};
    std::atomic<float> logical_view_w_atomic{kBaseViewWidth};
    bool vanilla_disabled = false;
    bool has_global_override = false;
    bool projected_weather = false;
    float logical_view_w = kBaseViewWidth;
    WeatherConfig global_override{};
    WeatherConfig builtin_config{};
    std::array<std::optional<WeatherConfig>, kAreaOverrideCount> area_overrides{};
    ParticleSOA pool{};
    std::array<std::size_t, kMaxWeatherParticles> light_candidates{};
    std::array<float, kMaxWeatherParticles> light_intensities{};
};

WeatherState& State() noexcept
{
    static WeatherState s_state;
    return s_state;
}

struct RgbFloat
{
    float r = 1.0F;
    float g = 1.0F;
    float b = 1.0F;
};

struct LabFloat
{
    float l = 0.0F;
    float a = 0.0F;
    float b = 0.0F;
};

inline float SrgbToLinear(float c) noexcept
{
    const float v = std::clamp(c, 0.0F, 1.0F);
    return v <= kSrgbLinearCut ? (v / kSrgbLinearDiv)
                               : std::pow((v + kSrgbCurveOff) / kSrgbCurveDiv, kSrgbExp);
}

inline float LinearToSrgb(float c) noexcept
{
    const float v = std::clamp(c, 0.0F, 1.0F);
    return v <= kLinearSrgbCut ? (v * kSrgbLinearDiv)
                               : ((kSrgbCurveDiv * std::pow(v, kInvSrgbExp)) - kSrgbCurveOff);
}

struct Row3
{
    float x;
    float y;
    float z;
};

struct Mat3
{
    Row3 row0;
    Row3 row1;
    Row3 row2;
};

constexpr float Dot(const Row3& row, float x, float y, float z) noexcept
{
    return (row.x * x) + (row.y * y) + (row.z * z);
}

// Reference matrices from Bjorn Ottosson's Oklab (https://bottosson.github.io/posts/oklab/).
constexpr Mat3 kLinearToLms{
    {0.4122214708F, 0.5363325363F, 0.0514459929F},
    {0.2119034982F, 0.6806995451F, 0.1073969566F},
    {0.0883024619F, 0.2817188376F, 0.6299787005F},
};
constexpr Mat3 kLmsCbrtToOklab{
    {0.2104542553F, 0.7936177850F, -0.0040720468F},
    {1.9779984951F, -2.4285922050F, 0.4505937099F},
    {0.0259040371F, 0.7827717662F, -0.8086757660F},
};
constexpr Mat3 kOklabToLmsCbrt{
    {1.0F, 0.3963377774F, 0.2158037573F},
    {1.0F, -0.1055613458F, -0.0638541728F},
    {1.0F, -0.0894841775F, -1.2914855480F},
};
constexpr Mat3 kLmsToLinear{
    {4.0767416621F, -3.3077115913F, 0.2309699292F},
    {-1.2684380046F, 2.6097574011F, -0.3413193965F},
    {-0.0041960863F, -0.7034186147F, 1.7076147010F},
};

inline LabFloat SrgbToOklab(RgbFloat srgb) noexcept
{
    const float lr = SrgbToLinear(srgb.r);
    const float lg = SrgbToLinear(srgb.g);
    const float lb = SrgbToLinear(srgb.b);
    const float l = std::cbrt(Dot(kLinearToLms.row0, lr, lg, lb));
    const float m = std::cbrt(Dot(kLinearToLms.row1, lr, lg, lb));
    const float s = std::cbrt(Dot(kLinearToLms.row2, lr, lg, lb));
    return {
        Dot(kLmsCbrtToOklab.row0, l, m, s),
        Dot(kLmsCbrtToOklab.row1, l, m, s),
        Dot(kLmsCbrtToOklab.row2, l, m, s),
    };
}

inline RgbFloat OklabToSrgb(LabFloat lab) noexcept
{
    const float l_cbrt = Dot(kOklabToLmsCbrt.row0, lab.l, lab.a, lab.b);
    const float m_cbrt = Dot(kOklabToLmsCbrt.row1, lab.l, lab.a, lab.b);
    const float s_cbrt = Dot(kOklabToLmsCbrt.row2, lab.l, lab.a, lab.b);
    const float l = l_cbrt * l_cbrt * l_cbrt;
    const float m = m_cbrt * m_cbrt * m_cbrt;
    const float s = s_cbrt * s_cbrt * s_cbrt;
    return {
        LinearToSrgb(Dot(kLmsToLinear.row0, l, m, s)),
        LinearToSrgb(Dot(kLmsToLinear.row1, l, m, s)),
        LinearToSrgb(Dot(kLmsToLinear.row2, l, m, s)),
    };
}

inline float ParticleAgeFrac(const ParticleSOA& pool, std::size_t i) noexcept
{
    const float max_life = pool.max_life[i];
    return max_life > 0.0F ? std::clamp(pool.life[i] / max_life, 0.0F, 1.0F) : 0.0F;
}

inline RgbFloat SampleParticleColor(const ParticleSOA& pool, std::size_t i, float t) noexcept
{
    const RgbFloat start{pool.r[i], pool.g[i], pool.b[i]};
    if ((pool.flags[i] & kParticleFlagOklabShift) == 0U)
    {
        return start;
    }
    return OklabToSrgb({
        start.r + ((pool.end_r[i] - start.r) * t),
        start.g + ((pool.end_g[i] - start.g) * t),
        start.b + ((pool.end_b[i] - start.b) * t),
    });
}

RgbFloat UnpackRGB(std::uint32_t rgb) noexcept
{
    return {
        static_cast<float>((rgb >> kRedShift) & kChannelMask) * kInv255,
        static_cast<float>((rgb >> kGreenShift) & kChannelMask) * kInv255,
        static_cast<float>(rgb & kChannelMask) * kInv255,
    };
}

WeatherConfig ResolveConfigLocked(const WeatherState& st, std::uint16_t area_id,
                                  bool spawning) noexcept
{
    if (st.vanilla_disabled)
    {
        return {};
    }
    if (area_id < st.area_overrides.size())
    {
        if (const auto& ov = st.area_overrides[area_id]; ov.has_value())
        {
            return *ov;
        }
    }
    if (st.has_global_override)
    {
        return st.global_override;
    }
    // Scripts see the configured sky even when the field shader owns its particles.
    return spawning && st.projected_weather ? WeatherConfig{} : st.builtin_config;
}

void PushOneLocked(ParticleSOA& pool, ParticleKind kind, ParticleLayer layer, float px, float py,
                   float vx, float vy, float sx, float sy, float life_sec, float r, float g,
                   float b, float a, float emissive, float grav = 0.0F, float damping = 0.0F,
                   std::uint8_t flags = 0U, float end_r = -1.0F, float end_g = -1.0F,
                   float end_b = -1.0F) noexcept
{
    if (pool.count >= kMaxWeatherParticles)
    {
        return;
    }
    const std::size_t i = pool.count++;
    pool.pos_x[i] = px;
    pool.pos_y[i] = py;
    pool.vel_x[i] = vx;
    pool.vel_y[i] = vy;
    pool.size_x[i] = sx;
    pool.size_y[i] = sy;
    pool.life[i] = 0.0F;
    pool.max_life[i] = std::max(kMinLifeSec, life_sec);
    pool.phase[i] = pool.NextRange(0.0F, kPi2);
    const bool has_shift = end_r >= 0.0F && end_g >= 0.0F && end_b >= 0.0F;
    if (has_shift)
    {
        const LabFloat start_lab = SrgbToOklab({r, g, b});
        const LabFloat end_lab = SrgbToOklab({end_r, end_g, end_b});
        pool.r[i] = start_lab.l;
        pool.g[i] = start_lab.a;
        pool.b[i] = start_lab.b;
        pool.end_r[i] = end_lab.l;
        pool.end_g[i] = end_lab.a;
        pool.end_b[i] = end_lab.b;
    }
    else
    {
        pool.r[i] = r;
        pool.g[i] = g;
        pool.b[i] = b;
        pool.end_r[i] = r;
        pool.end_g[i] = g;
        pool.end_b[i] = b;
    }
    pool.a[i] = a;
    pool.emissive[i] = emissive;
    // The light tracker follows each mote through brightness changes and pool compaction.
    pool.light_id[i] = kInitialLightID | (pool.light_serial++ & kLightSerialMask);
    pool.gravity[i] = grav;
    pool.drag[i] = damping;
    pool.kind[i] = static_cast<std::uint8_t>(kind);
    pool.layer[i] = static_cast<std::uint8_t>(layer);
    pool.flags[i] = has_shift ? static_cast<std::uint8_t>(flags | kParticleFlagOklabShift) : flags;
}

void SpawnRainLocked(ParticleSOA& pool, const WeatherConfig& cfg, ParticleLayer layer,
                     RgbFloat tint) noexcept
{
    const RainSpec& spec = cfg.preset == WeatherPreset::Storm ? kRainStorm : kRainNormal;
    // Sample in a defined order so a seeded emitter follows the same path on all hosts.
    const float x = pool.NextIn(kRainXRange);
    const float vy = pool.NextIn(spec.vy);
    PushOneLocked(pool, ParticleKind::Rain, layer, x, kRainStartY, spec.wind_bias, vy, spec.sx,
                  spec.sy, pool.NextIn(kRainLifeRange), kRainBaseR * tint.r, kRainBaseG * tint.g,
                  tint.b, spec.alpha, 0.0F);
}

void SpawnSnowLocked(ParticleSOA& pool, const WeatherConfig& cfg, ParticleLayer layer,
                     RgbFloat tint) noexcept
{
    const SnowSpec& spec = cfg.preset == WeatherPreset::Blizzard ? kSnowBlizzard : kSnowNormal;
    const float sz = pool.NextIn(spec.size);
    const float x = pool.NextIn(kSnowXRange);
    const float vy = pool.NextIn(spec.vy);
    PushOneLocked(pool, ParticleKind::Snow, layer, x, kSnowStartY, spec.wind_bias, vy, sz, sz,
                  pool.NextIn(kSnowLifeRange), kSnowBaseR * tint.r, kSnowBaseG * tint.g, tint.b,
                  spec.alpha, 0.0F);
}

void SpawnDustLocked(ParticleSOA& pool, ParticleLayer layer, RgbFloat tint) noexcept
{
    const float diameter = pool.NextIn(kDustDiameter);
    const float x = pool.NextFloat01();
    const float y = pool.NextFloat01();
    const float vx = pool.NextRange(0.012F, 0.046F);
    const float vy = pool.NextRange(-0.021F, 0.009F);
    const float life = pool.NextIn(kDustLife);
    PushOneLocked(pool, ParticleKind::DustMote, layer, x, y, vx, vy, diameter, diameter, life,
                  tint.r, 0.91F * tint.g, 0.71F * tint.b, pool.NextIn(kDustAlpha), 0.0F);
}

void SpawnSandLocked(ParticleSOA& pool, RgbFloat tint) noexcept
{
    // Near wisps cross the view sooner. All three planes reach the far edge before fading.
    const float plane = pool.NextFloat01();
    const float depth = plane < 1.0F / 3.0F ? 0.75F : (plane < 2.0F / 3.0F ? 1.0F : 1.25F);
    const auto layer = depth > 1.0F ? ParticleLayer::EffectFront : ParticleLayer::Effect;
    const float y = pool.NextFloat01();
    const float speed = depth * pool.NextRange(0.60F, 0.74F);
    const float drift = pool.NextRange(-0.025F, 0.032F);
    PushOneLocked(pool, ParticleKind::DesertSand, layer, -0.04F, y, speed, drift,
                  kWispLength * depth, kWispWidth * depth, 1.15F / speed, 0.97F * tint.r,
                  0.83F * tint.g, 0.61F * tint.b, 0.18F + 0.16F * (depth - 1.0F), 0.0F, 0.0F, 0.0F,
                  kParticleFlagVelocityAligned);
}

void SpawnGlowLocked(ParticleSOA& pool, const WeatherConfig& cfg, ParticleLayer layer,
                     RgbFloat tint) noexcept
{
    if (cfg.preset == WeatherPreset::Fireflies)
    {
        const float sz = pool.NextIn(kFireflySize);
        const float x = pool.NextIn(kFireflyX);
        const float y = pool.NextIn(kFireflyY);
        const float vx = pool.NextIn(kFireflyVx);
        const float vy = pool.NextIn(kFireflyVy);
        PushOneLocked(pool, ParticleKind::Firefly, layer, x, y, vx, vy, sz, sz,
                      pool.NextIn(kFireflyLife), tint.r, kFireflyG * tint.g, kFireflyB * tint.b,
                      kFireflyAlpha, kFireflyEmissive * cfg.light_gain);
        return;
    }
    if (cfg.preset == WeatherPreset::Embers)
    {
        const float sz = pool.NextIn(kEmberSize);
        const float x = pool.NextIn(kEmberX);
        const float y = pool.NextIn(kEmberY);
        const float vx = pool.NextIn(kEmberVxBias);
        const float vy = pool.NextIn(kEmberVy);
        PushOneLocked(pool, ParticleKind::Ember, layer, x, y, vx, vy, sz, sz,
                      pool.NextIn(kEmberLife), tint.r, kEmberG * tint.g, kEmberB * tint.b,
                      kEmberAlpha, cfg.light_gain);
        return;
    }
    const float sz = pool.NextIn(kChrysmSize);
    const bool cyan = pool.NextFloat01() < kChrysmCyanChance;
    const float x = pool.NextIn(kChrysmX);
    const float y = pool.NextIn(kChrysmY);
    const float vx = pool.NextIn(kChrysmVx);
    const float vy = pool.NextIn(kChrysmVy);
    PushOneLocked(
        pool, ParticleKind::ChrysmSparkle, layer, x, y, vx, vy, sz, sz, pool.NextIn(kChrysmLife),
        (cyan ? kChrysmCyanR : 1.0F) * tint.r, (cyan ? kChrysmCyanG : kChrysmGoldG) * tint.g,
        (cyan ? 1.0F : kChrysmGoldB) * tint.b, kChrysmAlpha, kChrysmEmissive * cfg.light_gain);
}

void SpawnLeafLocked(ParticleSOA& pool, ParticleLayer layer, RgbFloat tint) noexcept
{
    const float sz = pool.NextIn(kLeafSize);
    const bool petal = pool.NextFloat01() < kLeafPetalChance;
    const float x = pool.NextIn(kLeafX);
    const float vx = pool.NextIn(kLeafVxBias);
    const float vy = pool.NextIn(kLeafVy);
    PushOneLocked(pool, ParticleKind::LeafPetal, layer, x, kLeafStartY, vx, vy, sz * kLeafAspect,
                  sz, pool.NextIn(kLeafLife), (petal ? kPetalR : kLeafR) * tint.r,
                  (petal ? kPetalG : kLeafG) * tint.g, (petal ? kPetalB : kLeafB) * tint.b,
                  kLeafAlpha, 0.0F);
}

void SpawnAmbientParticleLocked(ParticleSOA& pool, const WeatherConfig& cfg) noexcept
{
    const auto i = pool.count;
    const RgbFloat tint = UnpackRGB(cfg.tint_rgb);
    const ParticleLayer layer =
        pool.NextFloat01() < kFrontLayerChance ? ParticleLayer::EffectFront : ParticleLayer::Effect;
    switch (cfg.preset)
    {
    case WeatherPreset::Rain:
    case WeatherPreset::Storm:
        SpawnRainLocked(pool, cfg, layer, tint);
        break;
    case WeatherPreset::Snow:
    case WeatherPreset::Blizzard:
        SpawnSnowLocked(pool, cfg, layer, tint);
        break;
    case WeatherPreset::Sandstorm:
        SpawnSandLocked(pool, tint);
        break;
    case WeatherPreset::Dust:
        SpawnDustLocked(pool, layer, tint);
        break;
    case WeatherPreset::Fireflies:
    case WeatherPreset::Embers:
    case WeatherPreset::Chrysm:
        SpawnGlowLocked(pool, cfg, layer, tint);
        break;
    case WeatherPreset::Leaves:
        SpawnLeafLocked(pool, layer, tint);
        break;
    case WeatherPreset::Clear:
        break;
    }
    if (i < pool.count)
    {
        pool.flags[i] |= kParticleFlagAmbient;
        pool.vel_x[i] += cfg.wind_x;
        pool.vel_y[i] += cfg.wind_y;
    }
}

float SpawnRateFor(const WeatherConfig& cfg) noexcept
{
    if (!cfg.enabled || cfg.intensity <= 0.0F)
    {
        return 0.0F;
    }
    const float k = std::clamp(cfg.intensity, 0.0F, kMaxIntensity);
    switch (cfg.preset)
    {
    case WeatherPreset::Rain:
        return kRateRain * k;
    case WeatherPreset::Storm:
        return kRateStorm * k;
    case WeatherPreset::Snow:
        return kRateSnow * k;
    case WeatherPreset::Blizzard:
        return kRateBlizzard * k;
    case WeatherPreset::Dust:
        return kRateDust * k;
    case WeatherPreset::Fireflies:
        return kRateFireflies * k;
    case WeatherPreset::Embers:
        return kRateEmbers * k;
    case WeatherPreset::Sandstorm:
        return kRateSandstorm * k;
    case WeatherPreset::Chrysm:
        return kRateChrysm * k;
    case WeatherPreset::Leaves:
        return kRateLeaves * k;
    case WeatherPreset::Clear:
        return 0.0F;
    }
    return 0.0F;
}

float EffectiveAlpha(const ParticleSOA& pool, std::size_t i, float t) noexcept
{
    if ((pool.flags[i] & kParticleFlagAnimatedLifetime) != 0U)
    {
        // Keep a readable silhouette through the first third, then fade into the trail.
        constexpr float kAttack = 0.08F;
        constexpr float kDecay = 0.68F;
        const float fade = std::min(1.0F, (1.0F - t) / kDecay);
        return pool.a[i] * std::min(1.0F, t / kAttack) * fade * fade;
    }
    const auto kind = static_cast<ParticleKind>(pool.kind[i]);
    if (kind == ParticleKind::Firefly || kind == ParticleKind::ChrysmSparkle ||
        kind == ParticleKind::ArcaneSpark || kind == ParticleKind::HolyMote ||
        kind == ParticleKind::AuraMote || kind == ParticleKind::ShimmerGlint ||
        kind == ParticleKind::StarGlimmer)
    {
        const float env = std::sin(t * kPi);
        const float twinkle =
            kTwinkleBase + (kTwinkleAmp * std::sin((pool.life[i] * kTwinkleFreq) + pool.phase[i]));
        return pool.a[i] * env * twinkle;
    }
    if (kind == ParticleKind::LightBeam || kind == ParticleKind::DustMote ||
        (kind == ParticleKind::DesertSand && (pool.flags[i] & kParticleFlagAmbient) != 0U))
    {
        return pool.a[i] * std::sin(t * kPi);
    }
    if (kind == ParticleKind::RainSplash)
    {
        return pool.a[i] * (1.0F - t);
    }
    const float raw_in = std::clamp(t / 0.12F, 0.0F, 1.0F);
    const float ease_in = raw_in * raw_in * (3.0F - (2.0F * raw_in));
    const float rem = 1.0F - t;
    const float ease_out = rem * rem * rem;
    const float fade_in = std::min(ease_in, 1.0F);
    const float fade_out = (t > 0.12F) ? std::min(1.0F, ease_out / (0.88F * 0.88F * 0.88F)) : 1.0F;
    return pool.a[i] * fade_in * fade_out;
}

void EmitQuad(WeatherParticleVertex* out, std::size_t& written, float cx, float cy, float hw,
              float hh, float r, float g, float b, float a, float kind, float emissive) noexcept
{
    const float x0 = cx - hw;
    const float x1 = cx + hw;
    const float y0 = cy - hh;
    const float y1 = cy + hh;
    out[written++] = {x0, y0, 0.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {x1, y0, 1.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {x1, y1, 1.0F, 1.0F, r, g, b, a, kind, emissive};
    out[written++] = {x0, y1, 0.0F, 1.0F, r, g, b, a, kind, emissive};
}

void EmitRotatedQuad(WeatherParticleVertex* out, std::size_t& written, float cx, float cy, float hw,
                     float hh, float dir_x, float dir_y, float r, float g, float b, float a,
                     float kind, float emissive) noexcept
{
    const float ax = dir_x * hw;
    const float ay = dir_y * hw;
    const float bx = -dir_y * hh;
    const float by = dir_x * hh;
    out[written++] = {cx - ax - bx, cy - ay - by, 0.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {cx + ax - bx, cy + ay - by, 1.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {cx + ax + bx, cy + ay + by, 1.0F, 1.0F, r, g, b, a, kind, emissive};
    out[written++] = {cx - ax + bx, cy - ay + by, 0.0F, 1.0F, r, g, b, a, kind, emissive};
}

void StepWeatherSpawnerLocked(ParticleSOA& pool, const WeatherConfig& cfg, std::uint16_t area_id,
                              float dt) noexcept
{
    const float rate = SpawnRateFor(cfg);
    const auto preset = rate > 0.0F ? cfg.preset : WeatherPreset::Clear;
    // Rain and snow can cross an outdoor area seam. World-anchored bursts
    // belong to the old coordinate space, and a new sky retires the old weather.
    const bool had_area = pool.ambient_area != ParticleSOA::kUnsetArea;
    const bool area_changed = had_area && pool.ambient_area != area_id;
    const bool preset_changed = pool.ambient_preset != preset;
    if (area_changed || preset_changed || !had_area)
    {
        if (area_changed || preset_changed)
        {
            const auto evict_mask = (area_changed ? kParticleFlagWorldAnchored : 0U) |
                                    (preset_changed ? kParticleFlagAmbient : 0U);
            for (auto i = pool.count; i != 0U; --i)
            {
                if ((pool.flags[i - 1U] & evict_mask) != 0U)
                {
                    pool.RemoveAt(i - 1U);
                }
            }
        }
        if (preset_changed)
        {
            pool.spawn_accum = 0.0F;
            pool.wind_time = 0.0F;
        }
        pool.ambient_area = area_id;
        pool.ambient_preset = preset;
    }
    if (rate <= 0.0F)
    {
        return;
    }
    if (preset == WeatherPreset::Sandstorm)
    {
        pool.wind_time += dt;
    }
    pool.spawn_accum += rate * dt;
    while (pool.spawn_accum >= 1.0F && pool.count < kMaxWeatherParticles)
    {
        pool.spawn_accum -= 1.0F;
        SpawnAmbientParticleLocked(pool, cfg);
    }
    if (pool.count >= kMaxWeatherParticles)
    {
        pool.spawn_accum = 0.0F;
    }
}

bool StepOneParticleLocked(ParticleSOA& pool, std::size_t i, float dt, float cam_dx_norm,
                           float cam_dy_norm) noexcept
{
    pool.life[i] += dt;
    if (pool.life[i] >= pool.max_life[i])
    {
        return false;
    }
    const auto kind = static_cast<ParticleKind>(pool.kind[i]);
    if ((pool.flags[i] & kParticleFlagWorldAnchored) != 0U)
    {
        pool.pos_x[i] -= cam_dx_norm;
        pool.pos_y[i] -= cam_dy_norm;
    }
    float vx = pool.vel_x[i];
    float vy = pool.vel_y[i];
    vy += pool.gravity[i] * dt;
    if (pool.drag[i] > 0.0F)
    {
        const float damp = std::exp(-pool.drag[i] * dt);
        vx *= damp;
        vy *= damp;
    }
    if (kind == ParticleKind::Snow || kind == ParticleKind::LeafPetal)
    {
        vx += std::sin((pool.life[i] * kSnowSwayFreq) + pool.phase[i]) * kSnowSwayAmp * dt;
    }
    else if (kind == ParticleKind::Firefly)
    {
        vx += std::cos((pool.life[i] * kFireflySwayFreqX) + pool.phase[i]) * kFireflySwayAmp * dt;
        vy += std::sin((pool.life[i] * kFireflySwayFreqY) + pool.phase[i]) * kFireflySwayAmp * dt;
    }
    pool.vel_x[i] = vx;
    pool.vel_y[i] = vy;
    // Air flow displaces ambient particles without accumulating acceleration.
    if (kind == ParticleKind::DesertSand && (pool.flags[i] & kParticleFlagAmbient) != 0U)
    {
        const float wave = pool.wind_time * 1.73F - pool.pos_y[i] * 4.0F;
        const float gust = std::sin(wave + 0.85F * std::sin(0.71F * pool.wind_time));
        vx *= 1.0F + 0.17F * gust;
        vy += 0.024F * std::cos(wave + pool.phase[i]);
    }
    else if (kind == ParticleKind::DustMote && (pool.flags[i] & kParticleFlagAmbient) != 0U)
    {
        const float phase = pool.phase[i] + pool.life[i] * 1.65F;
        vx += 0.012F * std::cos(phase);
        vy += 0.016F * std::sin(phase);
    }
    pool.pos_x[i] += vx * dt;
    pool.pos_y[i] += vy * dt;

    if (kind == ParticleKind::Rain && pool.pos_y[i] >= kSplashGroundMinY &&
        pool.pos_y[i] <= kSplashGroundMaxY && pool.NextFloat01() < (dt * kRainSplashChanceRate))
    {
        PushOneLocked(pool, ParticleKind::RainSplash, ParticleLayer::Effect, pool.pos_x[i],
                      pool.pos_y[i], 0.0F, 0.0F, kRainSplashInitW, kRainSplashInitH,
                      kRainSplashLife, kRainSplashR, kRainSplashG, kRainSplashB, kRainSplashA, 0.0F,
                      0.0F, 0.0F, pool.flags[i] & kParticleFlagAmbient);
    }
    if (kind == ParticleKind::RainSplash)
    {
        pool.size_x[i] += kRainSplashGrowX * dt;
        pool.size_y[i] += kRainSplashGrowY * dt;
    }
    return pool.pos_y[i] <= kBoundsMaxY && pool.pos_y[i] >= kBoundsMin &&
           pool.pos_x[i] <= kBoundsMaxX && pool.pos_x[i] >= kBoundsMin;
}

void EmitParticleLayer(const ParticleSOA& pool, std::uint8_t layer, WeatherParticleVertex* out,
                       std::size_t capacity, std::size_t& written, float view_w,
                       float view_h) noexcept
{
    const float scaled_factor = std::max(1.0F, view_h / kBaseViewHeight);
    for (std::size_t i = 0U; i < pool.count; ++i)
    {
        if (pool.layer[i] != layer)
        {
            continue;
        }
        if (written + kVerticesPerWeatherParticle > capacity)
        {
            return;
        }
        const float t = ParticleAgeFrac(pool, i);
        const float alpha = EffectiveAlpha(pool, i, t);
        if (alpha <= kMinVisibleAlpha)
        {
            continue;
        }
        const float cx = pool.pos_x[i] * view_w;
        const float cy = pool.pos_y[i] * view_h;
        const bool animated = (pool.flags[i] & kParticleFlagAnimatedLifetime) != 0U;
        const bool ambient = (pool.flags[i] & kParticleFlagAmbient) != 0U;
        const float size_scale = animated || ambient ? scaled_factor : 1.0F;
        const float hw = pool.size_x[i] * kHalf * size_scale;
        const float hh = pool.size_y[i] * kHalf * size_scale;
        const RgbFloat rgb = SampleParticleColor(pool, i, t);
        float encoded_kind = static_cast<float>(pool.kind[i]);
        if (animated)
        {
            encoded_kind += kAnimatedKindFracBase + (kAnimatedKindFracSpan * t);
        }
        const bool drop = ambient && static_cast<ParticleKind>(pool.kind[i]) == ParticleKind::Rain;
        if (drop || (pool.flags[i] & kParticleFlagVelocityAligned) != 0U)
        {
            const float svx = pool.vel_x[i] * view_w;
            const float svy = pool.vel_y[i] * view_h;
            const float len_sq = (svx * svx) + (svy * svy);
            if (len_sq > kMinVelAlignLenSq)
            {
                const float inv_len = 1.0F / std::sqrt(len_sq);
                // The long axis is vertical on a raindrop and horizontal on combat streaks.
                const float dir_x = (drop ? svy : svx) * inv_len;
                const float dir_y = (drop ? -svx : svy) * inv_len;
                EmitRotatedQuad(out, written, cx, cy, hw, hh, dir_x, dir_y, rgb.r, rgb.g, rgb.b,
                                alpha, encoded_kind, pool.emissive[i]);
                continue;
            }
        }
        EmitQuad(out, written, cx, cy, hw, hh, rgb.r, rgb.g, rgb.b, alpha, encoded_kind,
                 pool.emissive[i]);
    }
}

struct PresetAlias
{
    std::string_view name;
    WeatherPreset value;
};

struct KindAlias
{
    std::string_view name;
    ParticleKind value;
};

constexpr std::array<PresetAlias, 19U> kPresetAliases = {{
    {"clear", WeatherPreset::Clear},         {"none", WeatherPreset::Clear},
    {"off", WeatherPreset::Clear},           {"rain", WeatherPreset::Rain},
    {"storm", WeatherPreset::Storm},         {"snow", WeatherPreset::Snow},
    {"blizzard", WeatherPreset::Blizzard},   {"dust", WeatherPreset::Dust},
    {"fireflies", WeatherPreset::Fireflies}, {"firefly", WeatherPreset::Fireflies},
    {"embers", WeatherPreset::Embers},       {"ember", WeatherPreset::Embers},
    {"ash", WeatherPreset::Embers},          {"sandstorm", WeatherPreset::Sandstorm},
    {"sand", WeatherPreset::Sandstorm},      {"chrysm", WeatherPreset::Chrysm},
    {"sparkles", WeatherPreset::Chrysm},     {"leaves", WeatherPreset::Leaves},
    {"petals", WeatherPreset::Leaves},
}};

constexpr auto kKindAliases = std::to_array<KindAlias>({
    {"rain", ParticleKind::Rain},
    {"splash", ParticleKind::RainSplash},
    {"rain_splash", ParticleKind::RainSplash},
    {"snow", ParticleKind::Snow},
    {"firefly", ParticleKind::Firefly},
    {"fireflies", ParticleKind::Firefly},
    {"ember", ParticleKind::Ember},
    {"embers", ParticleKind::Ember},
    {"sand", ParticleKind::DesertSand},
    {"desert_sand", ParticleKind::DesertSand},
    {"chrysm", ParticleKind::ChrysmSparkle},
    {"chrysm_sparkle", ParticleKind::ChrysmSparkle},
    {"sparkle", ParticleKind::ChrysmSparkle},
    {"leaf", ParticleKind::LeafPetal},
    {"petal", ParticleKind::LeafPetal},
    {"leaf_petal", ParticleKind::LeafPetal},
    {"flame_cinder", ParticleKind::FlameCinder},
    {"frost_shard", ParticleKind::FrostShard},
    {"arcane_spark", ParticleKind::ArcaneSpark},
    {"holy_mote", ParticleKind::HolyMote},
    {"aura_mote", ParticleKind::AuraMote},
    {"shimmer_glint", ParticleKind::ShimmerGlint},
    {"light_beam", ParticleKind::LightBeam},
    {"beam", ParticleKind::LightBeam},
    {"ray", ParticleKind::LightBeam},
    {"star_glimmer", ParticleKind::StarGlimmer},
    {"glimmer", ParticleKind::StarGlimmer},
    {"twinkle", ParticleKind::StarGlimmer},
    {"slash_arc", ParticleKind::SlashArc},
    {"impact_ring", ParticleKind::ImpactRing},
    {"claw_rend", ParticleKind::ClawRend},
    {"lightning_bolt", ParticleKind::LightningBolt},
    {"venom_bubble", ParticleKind::VenomBubble},
    {"void_wisp", ParticleKind::VoidWisp},
    {"rock_debris", ParticleKind::RockDebris},
    {"water_droplet", ParticleKind::WaterDroplet},
    {"sacred_sigil", ParticleKind::SacredSigil},
    {"status_spiral", ParticleKind::StatusSpiral},
    {"sound_wave", ParticleKind::SoundWave},
    {"shield_hex", ParticleKind::ShieldHex},
    {"dust_mote", ParticleKind::DustMote},
});

template <typename Entry, std::size_t N>
[[nodiscard]] auto LookupAlias(const std::array<Entry, N>& table, std::string_view name) noexcept
    -> std::optional<decltype(Entry::value)>
{
    const auto it =
        std::ranges::find_if(table, [name](const Entry& entry) noexcept
                             { return core::string::EqualsIgnoreCaseAscii(name, entry.name); });
    return it == table.end() ? std::nullopt : std::optional{it->value};
}
} // namespace

std::optional<WeatherPreset> FindWeatherPreset(std::string_view name) noexcept
{
    return LookupAlias(kPresetAliases, name);
}

std::string_view WeatherPresetName(WeatherPreset preset) noexcept
{
    switch (preset)
    {
    case WeatherPreset::Clear:
        return "clear";
    case WeatherPreset::Rain:
        return "rain";
    case WeatherPreset::Storm:
        return "storm";
    case WeatherPreset::Snow:
        return "snow";
    case WeatherPreset::Blizzard:
        return "blizzard";
    case WeatherPreset::Dust:
        return "dust";
    case WeatherPreset::Fireflies:
        return "fireflies";
    case WeatherPreset::Embers:
        return "embers";
    case WeatherPreset::Sandstorm:
        return "sandstorm";
    case WeatherPreset::Chrysm:
        return "chrysm";
    case WeatherPreset::Leaves:
        return "leaves";
    }
    return "clear";
}

std::optional<ParticleKind> FindParticleKind(std::string_view name) noexcept
{
    return LookupAlias(kKindAliases, name);
}

// Indexed by the contiguous ParticleKind enumerator values.
constexpr std::array<std::string_view, kParticleKindCount> kParticleKindNames = {
    "rain",          "rain_splash",    "snow",        "firefly",       "ember",
    "desert_sand",   "chrysm_sparkle", "leaf_petal",  "flame_cinder",  "frost_shard",
    "arcane_spark",  "holy_mote",      "aura_mote",   "shimmer_glint", "light_beam",
    "star_glimmer",  "slash_arc",      "impact_ring", "claw_rend",     "lightning_bolt",
    "venom_bubble",  "void_wisp",      "rock_debris", "water_droplet", "sacred_sigil",
    "status_spiral", "sound_wave",     "shield_hex",  "dust_mote",
};

std::string_view ParticleKindName(ParticleKind kind) noexcept
{
    const auto index = static_cast<std::size_t>(kind);
    return index < kParticleKindNames.size() ? kParticleKindNames[index] : "ember";
}

WeatherConfig MakeDefaultWeatherConfig(WeatherPreset preset, float intensity) noexcept
{
    WeatherConfig cfg{};
    cfg.preset = preset;
    cfg.intensity = std::clamp(intensity, 0.0F, kMaxIntensity);
    cfg.enabled = preset != WeatherPreset::Clear && cfg.intensity > 0.0F;
    return cfg;
}

namespace
{
thread_local int s_weather_lock_depth = 0;

class WeatherLockGuard final
{
public:
    explicit WeatherLockGuard(std::mutex& m) noexcept
        : m_mutex(m), m_owned(s_weather_lock_depth == 0)
    {
        if (m_owned)
        {
            m_mutex.lock();
        }
        ++s_weather_lock_depth;
    }

    ~WeatherLockGuard() noexcept
    {
        --s_weather_lock_depth;
        if (m_owned)
        {
            m_mutex.unlock();
        }
    }

    WeatherLockGuard(const WeatherLockGuard&) = delete;
    WeatherLockGuard& operator=(const WeatherLockGuard&) = delete;

private:
    std::mutex& m_mutex;
    bool m_owned = false;
};
} // namespace

ScopedWeatherLock::ScopedWeatherLock() noexcept
{
    auto& st = State();
    if (s_weather_lock_depth == 0)
    {
        st.mutex.lock();
    }
    ++s_weather_lock_depth;
}

ScopedWeatherLock::~ScopedWeatherLock() noexcept
{
    --s_weather_lock_depth;
    if (s_weather_lock_depth == 0)
    {
        State().mutex.unlock();
    }
}

void SetWeatherVanillaDisabled(bool disabled) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    st.vanilla_disabled = disabled;
    st.vanilla_disabled_atomic.store(disabled, std::memory_order_release);
    if (disabled)
    {
        st.pool.Reset();
        st.active_count.store(0U, std::memory_order_release);
    }
}

bool IsWeatherVanillaDisabled() noexcept
{
    return State().vanilla_disabled_atomic.load(std::memory_order_acquire);
}

bool IsWeatherConfigActive(const WeatherConfig& cfg) noexcept
{
    return cfg.enabled && cfg.intensity > 0.0F && cfg.preset != WeatherPreset::Clear;
}

void RefreshHasWeatherConfigLocked(WeatherState& st) noexcept
{
    bool active = (!st.projected_weather && IsWeatherConfigActive(st.builtin_config)) ||
                  (st.has_global_override && IsWeatherConfigActive(st.global_override));
    if (!active)
    {
        for (const auto& ov : st.area_overrides)
        {
            if (ov.has_value() && IsWeatherConfigActive(*ov))
            {
                active = true;
                break;
            }
        }
    }
    st.has_weather_config.store(active, std::memory_order_release);
}

void SetWeatherOverride(const WeatherConfig& config) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    st.has_global_override = true;
    st.global_override = config;
    RefreshHasWeatherConfigLocked(st);
}

void ClearWeatherOverride() noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    st.has_global_override = false;
    st.global_override = {};
    RefreshHasWeatherConfigLocked(st);
}

void SetAreaWeatherOverride(std::uint16_t area_id, const WeatherConfig& config) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    if (area_id < st.area_overrides.size())
    {
        st.area_overrides[area_id] = config;
        RefreshHasWeatherConfigLocked(st);
    }
}

void ClearAreaWeatherOverride(std::uint16_t area_id) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    if (area_id < st.area_overrides.size())
    {
        st.area_overrides[area_id].reset();
        RefreshHasWeatherConfigLocked(st);
    }
}

void ClearWeatherModOverrides() noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    st.has_global_override = false;
    st.global_override = {};
    for (auto& slot : st.area_overrides)
    {
        slot.reset();
    }
    st.pool.Reset();
    st.active_count.store(0U, std::memory_order_release);
    RefreshHasWeatherConfigLocked(st);
}

void SetBuiltinWeather(const FieldEnvironment& field, int weather_mode, int ambient_particles_level,
                       bool projected) noexcept
{
    auto& st = State();
    // Indexed by the saved weather choice. Script preset numbers have a different order.
    using enum WeatherPreset;
    constexpr int kDrizzleMode = 9;
    constexpr float kDrizzleRate = 0.55F;
    constexpr auto kPresets =
        std::to_array<WeatherPreset>({Clear, Fireflies, Rain, Snow, Leaves, Storm, Embers,
                                      Sandstorm, Chrysm, Rain, Blizzard, Rain});
    static_assert(kPresets.size() == kShowersMode + 1U);
    const int mode = std::clamp(weather_mode, 0, kShowersMode);
    const float rate = mode == kDrizzleMode ? kDrizzleRate : WeatherStrength(field, mode);
    const auto preset = kPresets[static_cast<std::size_t>(mode)];
    const auto cfg = MakeDefaultWeatherConfig(
        preset, rate * (ambient_particles_level > 0 ? EffectIntensityScalar(ambient_particles_level)
                                                    : 1.0F));
    const WeatherLockGuard lock(st.mutex);
    if (st.builtin_config == cfg && st.projected_weather == projected)
    {
        return;
    }
    st.builtin_config = cfg;
    st.projected_weather = projected;
    RefreshHasWeatherConfigLocked(st);
}

bool UsesWeatherParticlePool(std::uint16_t area_id) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    // An explicit clear also overrides shader precipitation. Before the first simulation
    // step, previews and paused frames still need the procedural sky particles.
    if (st.has_global_override ||
        (area_id < st.area_overrides.size() && st.area_overrides[area_id]))
    {
        return true;
    }
    if (st.projected_weather || st.pool.ambient_area != area_id ||
        st.pool.ambient_preset != st.builtin_config.preset)
    {
        return false;
    }
    for (std::size_t i = 0; i < st.pool.count; ++i)
    {
        if ((st.pool.flags[i] & kParticleFlagAmbient) != 0U)
        {
            return true;
        }
    }
    return false;
}

WeatherConfig GetEffectiveWeather(std::uint16_t area_id) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    return ResolveConfigLocked(st, area_id, false);
}

float WeatherStrength(const FieldEnvironment& field, int mode) noexcept
{
    if (mode != kShowersMode)
    {
        return mode > 0 ? 1.0F : 0.0F;
    }
    // A front takes two minutes of outdoor time to pass. Its clear and wet plateaus
    // are joined by 40-second ramps, with zero rate of change at either end.
    constexpr std::uint32_t kPeriod = 30U * 120U;
    constexpr float kPlateau = 30.0F * 10.0F;
    constexpr float kRamp = 30.0F * 40.0F;
    const auto phase = OutdoorClockTick(field) % kPeriod;
    const auto distance = static_cast<float>(std::min(phase, kPeriod - phase));
    const auto t = std::clamp((distance - kPlateau) / kRamp, 0.0F, 1.0F);
    return 1.0F - t * t * (3.0F - 2.0F * t);
}

void SeedWeatherParticles(std::uint32_t seed) noexcept
{
    auto& st = State();
    const WeatherLockGuard lock(st.mutex);
    st.pool.rng = seed != 0U ? seed : kDefaultSeed;
}

void ClearParticles() noexcept
{
    auto& st = State();
    if (st.active_count.load(std::memory_order_acquire) == 0U)
    {
        return;
    }
    const WeatherLockGuard lock(st.mutex);
    st.pool.Reset();
    st.active_count.store(0U, std::memory_order_release);
}

std::size_t ActiveParticleCount() noexcept
{
    const auto& st = State();
    return st.vanilla_disabled_atomic.load(std::memory_order_acquire)
               ? 0U
               : st.active_count.load(std::memory_order_acquire);
}

bool HasActiveWeatherParticles(std::uint16_t area_id) noexcept
{
    auto& st = State();
    if (st.vanilla_disabled_atomic.load(std::memory_order_acquire))
    {
        return false;
    }
    if (st.active_count.load(std::memory_order_acquire) > 0U)
    {
        return true;
    }
    if (!st.has_weather_config.load(std::memory_order_acquire))
    {
        return false;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled)
    {
        return false;
    }
    if (st.pool.count > 0U)
    {
        return true;
    }
    const WeatherConfig cfg = ResolveConfigLocked(st, area_id, true);
    return cfg.enabled && cfg.intensity > 0.0F && cfg.preset != WeatherPreset::Clear;
}

void SetWeatherLogicalViewWidth(float width) noexcept
{
    auto& st = State();
    const float clamped = std::max(kBaseViewWidth, width);
    if (st.logical_view_w_atomic.load(std::memory_order_relaxed) == clamped)
    {
        return;
    }
    const WeatherLockGuard lock(st.mutex);
    st.logical_view_w = clamped;
    st.logical_view_w_atomic.store(clamped, std::memory_order_relaxed);
}

namespace
{
struct EmitMotion
{
    float vx;
    float vy;
    float sx;
    float sy;
};

// Per-kind velocity and size overrides. Random draws happen in the same order as the emitter loop.
EmitMotion ResolveEmitMotion(ParticleSOA& pool, const ParticleEmitParams& params, float ang,
                             float spd, float size_scale) noexcept
{
    const float base_size = kEmitDefaultSize * size_scale;
    EmitMotion motion{std::cos(ang) * spd, std::sin(ang) * spd, base_size, base_size};
    if (params.velocity_aligned)
    {
        motion.sx = base_size * kVelocityStretchX;
        motion.sy = base_size * kVelocityStretchY;
    }
    if (params.kind == ParticleKind::Rain)
    {
        motion = {kEmitRainVx, std::max(kEmitRainMinSpeed, params.speed),
                  kEmitRainWidth * size_scale, kEmitRainHeight * size_scale};
    }
    else if (params.kind == ParticleKind::DesertSand && !params.animated_lifetime)
    {
        motion.vx = std::max(kEmitSandMinSpeed, params.speed);
        motion.vy = pool.NextRange(kEmitSandVyMin, kEmitSandVyMax);
        motion.sx = kWispLength * size_scale;
        motion.sy = kWispWidth * size_scale;
    }
    else if (params.kind == ParticleKind::RainSplash)
    {
        motion = {0.0F, 0.0F, kEmitSplashWidth * size_scale, kEmitSplashHeight * size_scale};
    }
    else if (params.kind == ParticleKind::LightBeam && !params.velocity_aligned)
    {
        motion.sx = kEmitBeamWidth * size_scale;
        motion.sy = kEmitBeamHeight * size_scale;
    }
    else if (params.kind == ParticleKind::StarGlimmer && !params.velocity_aligned)
    {
        motion.sx = base_size * kEmitStarScale;
        motion.sy = motion.sx;
    }
    else if (params.kind == ParticleKind::ImpactRing || params.kind == ParticleKind::SacredSigil ||
             params.kind == ParticleKind::SoundWave || params.kind == ParticleKind::ShieldHex)
    {
        motion.sx = base_size * 1.45F;
        motion.sy = motion.sx;
    }
    else if (params.kind == ParticleKind::SlashArc || params.kind == ParticleKind::ClawRend ||
             params.kind == ParticleKind::LightningBolt)
    {
        if (params.velocity_aligned)
        {
            motion.sx = std::max(base_size * kVelocityStretchX, 9.0F);
            motion.sy = std::max(base_size * 1.15F, 6.0F);
        }
        else
        {
            motion.sx = base_size * 1.65F;
            motion.sy = std::max(base_size * 0.72F, 6.0F);
        }
    }
    return motion;
}

std::uint8_t EmitFlags(const ParticleEmitParams& params) noexcept
{
    std::uint8_t flags = 0U;
    if (params.velocity_aligned)
    {
        flags |= kParticleFlagVelocityAligned;
    }
    if (params.world_anchored)
    {
        flags |= kParticleFlagWorldAnchored;
    }
    if (params.animated_lifetime)
    {
        flags |= kParticleFlagAnimatedLifetime;
    }
    return flags;
}

bool IsColorShift(const RgbFloat& color, const RgbFloat& end_color, bool has_end_rgb) noexcept
{
    return has_end_rgb && (std::abs(end_color.r - color.r) > kColorEps ||
                           std::abs(end_color.g - color.g) > kColorEps ||
                           std::abs(end_color.b - color.b) > kColorEps);
}
} // namespace

std::size_t EmitParticles(const ParticleEmitParams& params) noexcept
{
    auto& st = State();
    if (params.count == 0U || st.vanilla_disabled_atomic.load(std::memory_order_acquire))
    {
        return 0U;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled || params.count == 0U)
    {
        return 0U;
    }
    const RgbFloat color = UnpackRGB(params.color_rgb);
    const bool has_end_rgb = (params.end_color_rgb & kRgbMask) != 0U;
    const RgbFloat end_color = has_end_rgb ? UnpackRGB(params.end_color_rgb) : color;
    const bool shift_color = IsColorShift(color, end_color, has_end_rgb);
    const float alpha_val =
        kEmitDefaultAlpha * std::clamp(params.alpha_scale, kMinAlphaScale, kMaxAlphaScale);
    const std::size_t to_emit = std::min(params.count, kMaxWeatherParticles - st.pool.count);
    const float size_scale = std::max(kEmitMinSizeScale, params.size);
    const bool use_cone = params.cone_half_angle_rad < kFullConeThreshold;
    const std::uint8_t flags = EmitFlags(params);
    const RgbFloat shift_end = shift_color ? end_color : RgbFloat{-1.0F, -1.0F, -1.0F};
    const float damping = std::max(0.0F, params.drag);
    // Combat spread is authored for 320 logical columns. Its trajectory angle is in
    // square screen pixels, with speed measured in view heights per second.
    const float spread_x = params.animated_lifetime
                               ? params.spread_x * (kBaseViewWidth / st.logical_view_w)
                               : params.spread_x;
    const float velocity_x_scale =
        params.animated_lifetime ? kBaseViewHeight / st.logical_view_w : 1.0F;
    for (std::size_t n = 0; n < to_emit; ++n)
    {
        const float px = params.origin_x + st.pool.NextRange(-spread_x, spread_x);
        const float py = params.origin_y + st.pool.NextRange(-params.spread_y, params.spread_y);
        const float ang =
            use_cone ? (params.dir_angle_rad +
                        st.pool.NextRange(-params.cone_half_angle_rad, params.cone_half_angle_rad))
                     : st.pool.NextRange(0.0F, kPi2);
        const float spd = params.speed * st.pool.NextRange(kEmitSpeedMinMul, kEmitSpeedMaxMul);
        const auto [vx, vy, sx, sy] = ResolveEmitMotion(st.pool, params, ang, spd, size_scale);
        PushOneLocked(st.pool, params.kind, params.layer, px, py, vx * velocity_x_scale, vy, sx, sy,
                      params.life_sec, color.r, color.g, color.b, alpha_val, params.emissive,
                      params.gravity, damping, flags, shift_end.r, shift_end.g, shift_end.b);
    }
    st.active_count.store(st.pool.count, std::memory_order_release);
    return to_emit;
}

void StepWeatherParticles(float dt_sec, std::uint16_t area_id, float cam_dx_norm,
                          float cam_dy_norm) noexcept
{
    auto& st = State();
    if (dt_sec <= 0.0F || st.vanilla_disabled_atomic.load(std::memory_order_acquire))
    {
        return;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled || dt_sec <= 0.0F)
    {
        return;
    }
    const float dt = std::min(dt_sec, kMaxDtSec);
    StepWeatherSpawnerLocked(st.pool, ResolveConfigLocked(st, area_id, true), area_id, dt);
    std::size_t i = 0U;
    while (i < st.pool.count)
    {
        if (!StepOneParticleLocked(st.pool, i, dt, cam_dx_norm, cam_dy_norm))
        {
            st.pool.RemoveAt(i);
            continue;
        }
        ++i;
    }
    st.active_count.store(st.pool.count, std::memory_order_release);
}

std::size_t FillParticleVertices(WeatherParticleVertex* out, std::size_t capacity, float view_w,
                                 float view_h) noexcept
{
    if (out == nullptr || capacity < kVerticesPerWeatherParticle || view_w <= 0.0F ||
        view_h <= 0.0F)
    {
        return 0U;
    }
    auto& st = State();
    if (st.vanilla_disabled_atomic.load(std::memory_order_acquire) ||
        st.active_count.load(std::memory_order_acquire) == 0U)
    {
        return 0U;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled || st.pool.count == 0U)
    {
        return 0U;
    }
    std::size_t written = 0U;
    // Depth-sorted two-pass emit: Effect (ot[3]) first, then EffectFront (ot[2]).
    EmitParticleLayer(st.pool, static_cast<std::uint8_t>(ParticleLayer::Effect), out, capacity,
                      written, view_w, view_h);
    EmitParticleLayer(st.pool, static_cast<std::uint8_t>(ParticleLayer::EffectFront), out, capacity,
                      written, view_w, view_h);
    return written;
}

namespace
{
// Visible energy follows the same lifetime and twinkle envelope as the drawn
// mote. A fading ember cannot reserve a light or keep the lighting pass alive.
float ParticleLightEnergy(const ParticleSOA& pool, std::size_t i) noexcept
{
    if (pool.emissive[i] < kMinEmissiveForLight)
    {
        return 0.0F;
    }
    const bool ambient = (pool.flags[i] & kParticleFlagAmbient) != 0U;
    const float gain = ambient ? kAmbientLightGain : kEffectLightGain;
    return std::clamp(EffectiveAlpha(pool, i, ParticleAgeFrac(pool, i)) * pool.emissive[i] * gain,
                      0.0F, kLightIntensityMax);
}

std::size_t CollectLightCandidatesLocked(WeatherState& st) noexcept
{
    std::size_t cand_count = 0U;
    for (std::size_t i = 0U; i < st.pool.count; ++i)
    {
        const float intensity = ParticleLightEnergy(st.pool, i);
        if (intensity <= kLightIntensityMin)
        {
            continue;
        }
        st.light_candidates[cand_count++] = i;
        st.light_intensities[i] = intensity;
    }
    return cand_count;
}

std::uint32_t PackLightColor(const RgbFloat& rgb) noexcept
{
    const auto cr = static_cast<std::uint32_t>(std::clamp(rgb.r, 0.0F, 1.0F) * 255.0F);
    const auto cg = static_cast<std::uint32_t>(std::clamp(rgb.g, 0.0F, 1.0F) * 255.0F);
    const auto cb = static_cast<std::uint32_t>(std::clamp(rgb.b, 0.0F, 1.0F) * 255.0F);
    return (cr << kRedShift) | (cg << kGreenShift) | cb;
}

std::size_t SelectTopParticleLightsLocked(const WeatherState& st, std::size_t cand_count,
                                          std::size_t limit, std::span<std::size_t> top) noexcept
{
    const auto better = [&st](std::size_t a, std::size_t b) noexcept
    {
        return st.light_intensities[a] != st.light_intensities[b]
                   ? st.light_intensities[a] > st.light_intensities[b]
                   : st.pool.light_id[a] < st.pool.light_id[b];
    };
    // Single-pass O(N) top-K selection (K <= 8) replaces O(N log K) std::partial_sort.
    std::size_t top_count = 0U;
    for (std::size_t ci = 0U; ci < cand_count; ++ci)
    {
        const std::size_t idx = st.light_candidates[ci];
        if (top_count == limit && !better(idx, top[top_count - 1U]))
        {
            continue;
        }
        std::size_t pos = top_count < limit ? top_count++ : (limit - 1U);
        while (pos > 0U && better(idx, top[pos - 1U]))
        {
            top[pos] = top[pos - 1U];
            --pos;
        }
        top[pos] = idx;
    }
    return top_count;
}
} // namespace

std::size_t FillParticleLights(RenderDynamicLight* out, std::size_t capacity,
                               float logical_view_w) noexcept
{
    if (out == nullptr || capacity == 0U)
    {
        return 0U;
    }
    auto& st = State();
    if (st.vanilla_disabled_atomic.load(std::memory_order_acquire) ||
        st.active_count.load(std::memory_order_acquire) == 0U)
    {
        return 0U;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled || st.pool.count == 0U)
    {
        return 0U;
    }
    const std::size_t cand_count = CollectLightCandidatesLocked(st);
    if (cand_count == 0U)
    {
        return 0U;
    }
    const std::size_t limit = std::min({cand_count, capacity, kMaxWeatherParticleLights});
    std::array<std::size_t, kMaxWeatherParticleLights> top{};
    const std::size_t top_count = SelectTopParticleLightsLocked(st, cand_count, limit, top);
    constexpr float kMaxEmitterWidth = 12.0F;
    const float logical_w = logical_view_w >= kBaseViewWidth ? logical_view_w : st.logical_view_w;
    const float margin = 0.5F * (logical_w - kBaseViewWidth);
    std::size_t n = 0U;
    for (std::size_t c = 0U; c < top_count; ++c)
    {
        const std::size_t i = top[c];
        const RgbFloat rgb = SampleParticleColor(st.pool, i, ParticleAgeFrac(st.pool, i));
        out[n++] = RenderDynamicLight{
            .id = st.pool.light_id[i],
            .space = LightSpace::Screen,
            .x = (st.pool.pos_x[i] * logical_w) - margin,
            .y = st.pool.pos_y[i] * kBaseViewHeight,
            // An elongated slash casts from its core, not the length of its trail.
            .radius = kLightRadiusBase +
                      std::min(st.pool.size_x[i], kMaxEmitterWidth) * kLightRadiusSizeScale,
            .intensity = st.light_intensities[i],
            .color_rgb = PackLightColor(rgb),
            .flicker_amp = 0.0F,
            .flicker_hz = 0.0F,
            .enabled = true,
        };
    }
    return n;
}

bool HasActiveParticleLights() noexcept
{
    auto& st = State();
    if (st.vanilla_disabled_atomic.load(std::memory_order_acquire) ||
        st.active_count.load(std::memory_order_acquire) == 0U)
    {
        return false;
    }
    const WeatherLockGuard lock(st.mutex);
    if (st.vanilla_disabled)
    {
        return false;
    }
    for (std::size_t i = 0U; i < st.pool.count; ++i)
    {
        if (ParticleLightEnergy(st.pool, i) > kLightIntensityMin)
        {
            return true;
        }
    }
    return false;
}

} // namespace platform::gfx
