#pragma once

#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace platform::gfx
{

inline constexpr std::size_t kDragonFormPaletteCount = 26U;
inline constexpr std::size_t kStatBuffPaletteCount = 4U;

struct PigmentPair
{
    std::uint32_t start_rgb = 0xFFFFFFU;
    std::uint32_t end_rgb = 0xFFFFFFU;
};

struct ElementalVisualSignature
{
    float shader_element_hint = 0.0F;
    ParticleKind primary_kind = ParticleKind::HolyMote;
    ParticleKind accent_kind = ParticleKind::StarGlimmer;
    LightImpulsePreset impulse_preset = LightImpulsePreset::Holy;
    PigmentPair pigment{};
    float gravity = -0.20F;
    float drag = 2.2F;
    float speed = 0.28F;
    float emissive = 0.85F;
};

struct CombatantAuraSignature
{
    int priority = 0;
    float shader_kind = 1.0F;
    float beam_strength = 0.45F;
    PigmentPair pigment{0xFFE694U, 0xF08C34U};
    bool active = false;
};

struct VisualViewportCoord
{
    float norm_x = 0.5F;
    float norm_y = 0.5F;
    float screen_x = 160.0F;
    float screen_y = 120.0F;
    bool in_view = true;
};

enum class VisualLuminanceTier : std::uint8_t
{
    NonLuminous = 0,
    SubtleGlint = 1,
    ElementalGlow = 2,
    RadiantUltimate = 3,
};

struct VisualFxPolicy
{
    bool vanilla_disabled = false;
    bool flash_reduction = false;
    bool diorama_details = false;
    int combat_particles = 0;
    int spell_particles = 0;
    int status_aura_fx = 0;
    int battle_modern_fx = 0;
    int experimental_spell_aura_mode = 0;
};

struct VisualDispatchGates
{
    bool allow_particles = true;
    bool allow_impulses = true;
    bool allow_waves = false;
};

struct VisualMotifDesc
{
    bool emit_primary = false;
    ParticleEmitParams primary{};
    bool emit_secondary = false;
    ParticleEmitParams secondary{};
    VisualViewportCoord anchor{};
    PigmentPair cascade_pigment{};
    std::size_t beam_count = 0U;
    std::size_t glimmer_count = 0U;
    float beam_alpha = 0.36F;
    float beam_size = 0.95F;
    float glimmer_size = 0.80F;
    float cascade_emissive = 0.58F;
    bool cascade_world_anchored = false;
    bool cascade_animated_lifetime = false;
    VisualLuminanceTier luminance = VisualLuminanceTier::NonLuminous;
    bool use_preset_impulse = false;
    LightImpulsePreset impulse_preset = LightImpulsePreset::Custom;
    float preset_impulse_scale = 0.0F;
    std::uint32_t custom_impulse_rgb = 0xFFE4A8U;
    float custom_impulse_radius = 40.0F;
    float custom_impulse_peak = 0.0F;
    float custom_impulse_duration_sec = 0.20F;
    bool trigger_wave = false;
    BattleImpactPulse wave{};
};

struct VisualDispatchResult
{
    std::size_t emitted_particles = 0U;
    std::uint32_t impulse_id = 0U;
    bool wave_triggered = false;
};

// Single source of truth for the 26 Dragon/Weretiger gouache pigment pairs.
constexpr PigmentPair ResolveDragonFormPigment(std::uint8_t form_id) noexcept
{
    constexpr std::array<PigmentPair, kDragonFormPaletteCount> kPalette = {{
        {0xDCEEFFU, 0x7AA6E8U}, // 0: Whelp/Default
        {0xFFD488U, 0xD8682CU}, // 1: Flame Dragon
        {0xE0F2FFU, 0x6C9CE8U}, // 2: Warrior
        {0xE8C884U, 0x9E6E38U}, // 3: Mammoth
        {0xFFF4C8U, 0x7AE4FFU}, // 4: True Kaiser
        {0xFFD474U, 0x58B8FFU}, // 5: Trygon
        {0xFFE07AU, 0xE83818U}, // 6: Wildfire
        {0xFFAE70U, 0x984830U}, // 7: Failure Kaiser
        {0xFF8450U, 0xC82028U}, // 8: Berserk Kaiser
        {0xFFDCA0U, 0xE07834U}, // 9: Whelp
        {0x9EF2E0U, 0x6C98FFU}, // 10: Hybrid
        {0xA68CE8U, 0x42306CU}, // 11: Tiamat
        {0xBEE8FFU, 0x5C8CE0U}, // 12: Myrmidon
        {0xEAD294U, 0x9A723CU}, // 13: Mammoth variant
        {0xB8F6B4U, 0x5AC890U}, // 14: Pygmy
        {0xB8F0FFU, 0x7098F0U}, // 15: Party fusion
        {0xC4E8FFU, 0x7C88F0U}, // 16: Party fusion
        {0xFFD088U, 0xD06034U}, // 17: Party fusion
        {0xFFE098U, 0xC84E28U}, // 18: Party fusion
        {0xB8ECFFU, 0x5E7EE8U}, // 19: Party fusion
        {0xE2C4FFU, 0x6280E8U}, // 20: Party fusion
        {0xC8FFE0U, 0x5AC89AU}, // 21: Party fusion
        {0xD8FFBAU, 0x64C87AU}, // 22: Party fusion
        {0xD8F4FFU, 0x5098E0U}, // 23: Party fusion
        {0xE0EEFFU, 0x86A4D8U}, // 24: Party fusion
        {0xFF9A40U, 0xC83A20U}, // 25: Weretiger
    }};
    if (form_id < kPalette.size())
    {
        return kPalette[form_id];
    }
    return kPalette[0];
}

constexpr PigmentPair ResolveStatBuffPigment(std::uint8_t stat_hint) noexcept
{
    constexpr std::array<PigmentPair, kStatBuffPaletteCount> kPalette = {{
        {0xFFB068U, 0xDC4C28U}, // 0: Offense
        {0xEAD288U, 0xA48844U}, // 1: Defense
        {0x9EF6C8U, 0x4CC89EU}, // 2: Speed
        {0x96DCFFU, 0x6280E8U}, // 3: Mind
    }};
    if (stat_hint < kPalette.size())
    {
        return kPalette[stat_hint];
    }
    return kPalette[0];
}

struct ActiveBattleImpactPulse
{
    float screen_x = 160.0F;
    float screen_y = 120.0F;
    float intensity = 0.0F;
    float radius = 48.0F;
    float elapsed_sec = 0.0F;
    float duration_sec = 0.28F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    bool shockwave = false;
    bool active = false;
};

void SetVisualFxFlashReduction(bool enabled) noexcept;
void SyncVisualFxFieldControls(const FieldEffects& effects) noexcept;
void SyncVisualFxLightControls(const LightControls& controls) noexcept;
void SetActiveVisualViewportWidth(int width) noexcept;
void StepBattleImpactPulses(float dt_sec) noexcept;
[[nodiscard]] bool QueryPeakBattleImpactPulse(ActiveBattleImpactPulse& out) noexcept;

// Coalesces multiple impact-pulse calls on the calling thread into a single lock acquire.
class ScopedVisualFxLock final
{
public:
    ScopedVisualFxLock() noexcept;
    ~ScopedVisualFxLock() noexcept;
    ScopedVisualFxLock(const ScopedVisualFxLock&) = delete;
    ScopedVisualFxLock& operator=(const ScopedVisualFxLock&) = delete;
};

[[nodiscard]] VisualFxPolicy ResolveActiveVisualFxPolicy() noexcept;
[[nodiscard]] ElementalVisualSignature
ResolveElementalSignature(std::uint16_t retail_element_mask) noexcept;
[[nodiscard]] CombatantAuraSignature
ResolveCombatantAuraSignature(const BattleCombatantVisual& combatant) noexcept;

[[nodiscard]] float VisualIntensityScale(int level) noexcept;
[[nodiscard]] VisualViewportCoord MapScreenToVisualCoord(float screen_x, float screen_y) noexcept;
[[nodiscard]] VisualViewportCoord
MapOptionalScreenToVisualCoord(std::int16_t raw_x, std::int16_t raw_y, std::int16_t unset_sentinel,
                               float fallback_x = 160.0F, float fallback_y = 120.0F) noexcept;
[[nodiscard]] float ComputeVisualTrajectoryAngle(const VisualViewportCoord& from,
                                                 const VisualViewportCoord& to,
                                                 float fallback_rad) noexcept;

[[nodiscard]] VisualMotifDesc MakeBurstMotif(const VisualViewportCoord& anchor,
                                             const ParticleEmitParams& primary) noexcept;
[[nodiscard]] VisualMotifDesc MakePillarAndGlimmerMotif(const VisualViewportCoord& anchor,
                                                        PigmentPair pigment, std::size_t beam_count,
                                                        std::size_t glimmer_count, float beam_alpha,
                                                        float emissive,
                                                        bool world_anchored = false) noexcept;
[[nodiscard]] VisualMotifDesc MakeSustainedMoteMotif(const VisualViewportCoord& anchor,
                                                     ParticleKind kind, PigmentPair pigment,
                                                     float gravity, float speed, float life_sec,
                                                     float alpha_scale, float emissive) noexcept;
[[nodiscard]] VisualMotifDesc MakeActiveSpellStreamMotif(const VisualViewportCoord& anchor,
                                                         std::uint16_t retail_element_mask,
                                                         int level, bool spell_active) noexcept;
[[nodiscard]] VisualMotifDesc MakeMicroPresenceMotif(const VisualViewportCoord& anchor,
                                                     ParticleKind kind, std::size_t count,
                                                     float spread_x, float spread_y, float speed,
                                                     float size, float life_sec, float emissive,
                                                     std::uint32_t color_rgb) noexcept;

VisualDispatchResult DispatchVisualMotif(const VisualMotifDesc& motif,
                                         VisualDispatchGates gates) noexcept;
VisualDispatchResult DispatchVisualMotif(const VisualMotifDesc& motif,
                                         bool flash_muted = false) noexcept;

} // namespace platform::gfx
