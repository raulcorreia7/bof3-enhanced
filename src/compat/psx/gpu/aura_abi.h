#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // Game-independent C11 POD contract for tailored character/state/action aura samples.
    // Zero game IDs, containers, or renderer-private handles cross this seam.
    typedef struct EngineAuraLayerSample
    {
        float radiance[4]; // linear primary RGB in [0,1], w = peak * phase_gain
        float
            motion[4]; // x = recipe [1..8], y = phase_rad, z = travel [0..1], w = reach_px [2..12]
        float
            band[4]; // x = centre_h + shift, y = half_span >= 0.06, z = bend_px, w = side [-1..+1]
        float segment[4]; // start_x, start_y, end_x, end_y in logical pixels relative to foot
        float shape[4]; // outward unit normal x, y, allowed seed dist_px, half_width [0.5..1.0]
        float trim[4]; // optional second linear RGB, w = tip_mix [0..1]
    } EngineAuraLayerSample;

    typedef struct EngineAuraSample
    {
        uint32_t abi_version;
        uint32_t struct_size;
        uint64_t instance;
        uint32_t owner;
        uint32_t scene_generation;
        uint32_t action_serial;
        uint32_t flags;
        float pose[4]; // x = facing (+/-1), y = torso_lean, z = bounce_share [0..0.08], w = vis
                       // [0..1]
        float guard[2]
                   [4]; // protected face/joint rects (min_x, min_y, max_x, max_y) relative to foot
        float limits[4]; // x = max_Y, y = max_alpha, z = max_bounce_Y, w = max_delta_C
        EngineAuraLayerSample layer[2];
    } EngineAuraSample;

    enum EngineAuraControl
    {
        EngineAuraDisabled = 1U,
        EngineAuraStill = 2U
    };

    typedef uint32_t (*EngineAuraControls)(void* host);
    typedef uint32_t (*EngineSubmitAuras)(void* host, const EngineAuraSample* samples,
                                          uint32_t count);

#if defined(__cplusplus)
  #define ENGINE_AURA_STATIC_ASSERT static_assert
#else
  #define ENGINE_AURA_STATIC_ASSERT _Static_assert
#endif
    ENGINE_AURA_STATIC_ASSERT(sizeof(float) == 4, "EngineAuraSample requires 32-bit IEEE float");
    ENGINE_AURA_STATIC_ASSERT(sizeof(EngineAuraLayerSample) == 96,
                              "EngineAuraLayerSample must be 96 bytes");
    ENGINE_AURA_STATIC_ASSERT(offsetof(EngineAuraSample, instance) == 8,
                              "EngineAuraSample::instance offset");
    ENGINE_AURA_STATIC_ASSERT(offsetof(EngineAuraSample, pose) == 32,
                              "EngineAuraSample::pose offset");
    ENGINE_AURA_STATIC_ASSERT(offsetof(EngineAuraSample, layer) == 96,
                              "EngineAuraSample::layer offset");
    ENGINE_AURA_STATIC_ASSERT(sizeof(EngineAuraSample) == 288,
                              "EngineAuraSample must be 288 bytes");
#undef ENGINE_AURA_STATIC_ASSERT

#ifdef __cplusplus
} // extern "C"

  #include <algorithm>
  #include <cmath>
  #include <cstdint>
  #include <span>
  #include <type_traits>

namespace psx
{

inline constexpr std::uint32_t kEngineAuraAbiVersion = 1U;
inline constexpr std::uint32_t kMaxSubmittedAuras = 11U;

using AuraHandle = std::uint32_t;

struct AuraPhaseEnvelope
{
    std::uint16_t duration_ms[4]{};
    float gain[5]{};
    float travel[5]{};
    float centre_shift[5]{};
};

struct AuraProfile
{
    AuraHandle foundation = 0U;
    AuraHandle gesture = 0U;
    std::uint16_t rank = 0U;
    std::uint16_t flags = 0U;
    float bounce_share = 0.0F;
};

struct AuraQuery
{
    std::uint32_t character_archetype = 0U;
    std::uint32_t status_state = 0U;
    std::uint32_t action_type = 0U;
    std::uint32_t anim_phase = 0U;
    std::uint32_t palette_anchor = 0U;
    float anim_progress = 0.0F;
};

struct AuraAtlasView
{
    std::span<const AuraHandle> page_of{};
    std::span<const AuraHandle> profile_of{};
    std::span<const AuraProfile> profiles{};
    std::uint32_t states = 0U;
    std::uint32_t actions = 0U;
};

struct AuraCurvePoint
{
    float gain = 0.0F;
    float travel = 0.0F;
    float shift = 0.0F;
};

[[nodiscard]] constexpr AuraProfile SelectAuraProfile(const AuraAtlasView& atlas,
                                                      const AuraQuery& q) noexcept
{
    if (atlas.states == 0U || atlas.actions == 0U || q.status_state >= atlas.states ||
        q.action_type >= atlas.actions ||
        q.character_archetype >= atlas.page_of.size() / atlas.states)
    {
        return {};
    }
    const auto page =
        atlas.page_of[(static_cast<std::size_t>(q.character_archetype) * atlas.states) +
                      q.status_state];
    if (page >= atlas.profile_of.size() / atlas.actions)
    {
        return {};
    }
    const auto id =
        atlas.profile_of[(static_cast<std::size_t>(page) * atlas.actions) + q.action_type];
    if (id == 0U || id >= atlas.profiles.size())
    {
        return {};
    }
    return atlas.profiles[id];
}

[[nodiscard]] inline AuraCurvePoint EvaluateAuraCurve(const AuraPhaseEnvelope& e,
                                                      const AuraQuery& q) noexcept
{
    const auto k = q.anim_phase;
    if (k >= 4U || !std::isfinite(q.anim_progress))
    {
        return {};
    }
    const float t = std::clamp(q.anim_progress, 0.0F, 1.0F);
    const float r = 1.0F - t;
    const float s = (k == 1U || k == 3U) ? (1.0F - (r * r * r)) : (t * t * (3.0F - (2.0F * t)));
    const auto sample = [k, s](const float (&v)[5]) noexcept -> float
    { return std::lerp(v[k], v[k + 1U], s); };
    return {sample(e.gain), sample(e.travel), sample(e.centre_shift)};
}

[[nodiscard]] inline bool ValidateEngineAuraLayer(const EngineAuraLayerSample& layer) noexcept
{
    for (int i = 0; i < 4; ++i)
    {
        if (!std::isfinite(layer.radiance[i]) || !std::isfinite(layer.motion[i]) ||
            !std::isfinite(layer.band[i]) || !std::isfinite(layer.segment[i]) ||
            !std::isfinite(layer.shape[i]) || !std::isfinite(layer.trim[i]))
        {
            return false;
        }
    }
    if (std::ranges::any_of(layer.radiance, [](float v) { return v < 0.0F || v > 1.0F; }) ||
        std::ranges::any_of(layer.trim, [](float v) { return v < 0.0F || v > 1.0F; }))
    {
        return false;
    }
    if (layer.radiance[3] == 0.0F)
    {
        return true;
    }
    if (layer.motion[0] < 1.0F || layer.motion[0] > 8.0F ||
        std::floor(layer.motion[0]) != layer.motion[0] || layer.motion[2] < 0.0F ||
        layer.motion[2] > 1.0F || layer.motion[3] < 2.0F || layer.motion[3] > 12.0F ||
        layer.band[1] < 0.06F || std::abs(layer.band[3]) > 1.0F || layer.shape[3] < 0.5F ||
        layer.shape[3] > 1.0F)
    {
        return false;
    }
    const float nx = layer.shape[0];
    const float ny = layer.shape[1];
    const float n2 = (nx * nx) + (ny * ny);
    if (n2 < 0.80F || n2 > 1.25F)
    {
        return false;
    }
    const float dx = layer.segment[2] - layer.segment[0];
    const float dy = layer.segment[3] - layer.segment[1];
    return ((dx * dx) + (dy * dy)) >= 0.99F;
}

[[nodiscard]] inline bool ValidateEngineAuraSamples(const EngineAuraSample* samples,
                                                    std::uint32_t count,
                                                    std::uint32_t max_count) noexcept
{
    if (count == 0U)
    {
        return true;
    }
    if (samples == nullptr || count > max_count || count > kMaxSubmittedAuras)
    {
        return false;
    }
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        const EngineAuraSample& s = samples[i];
        if (s.abi_version != kEngineAuraAbiVersion || s.struct_size != sizeof(EngineAuraSample) ||
            s.owner == 0U || s.owner > kMaxSubmittedAuras || s.instance == 0U)
        {
            return false;
        }
        for (int k = 0; k < 4; ++k)
        {
            if (!std::isfinite(s.pose[k]) || !std::isfinite(s.guard[0][k]) ||
                !std::isfinite(s.guard[1][k]) || !std::isfinite(s.limits[k]) ||
                s.limits[k] < 0.0F || s.limits[k] > 1.0F)
            {
                return false;
            }
        }
        if (!ValidateEngineAuraLayer(s.layer[0]) || !ValidateEngineAuraLayer(s.layer[1]))
        {
            return false;
        }
        for (std::uint32_t j = 0U; j < i; ++j)
        {
            if (samples[j].owner == s.owner)
            {
                return false;
            }
        }
    }
    return true;
}

static_assert(std::is_standard_layout_v<EngineAuraLayerSample> &&
              std::is_trivially_copyable_v<EngineAuraLayerSample>);
static_assert(std::is_standard_layout_v<EngineAuraSample> &&
              std::is_trivially_copyable_v<EngineAuraSample>);

} // namespace psx
#endif
