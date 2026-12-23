#include "engine/feedback/visual_feedback.h"

#include "console/gpu/scene.h"

#include "engine/visuals/mechanic_catalog.h"
#include "platform/video/render_overrides.h"
#include "platform/video/video.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"
#include "runtime/feedback.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace runtime
{
namespace
{
// NOLINTBEGIN(readability-magic-numbers)

constexpr float kDefaultCenterX = 160.0F;
constexpr float kDefaultCenterY = 120.0F;
constexpr float kUpAngle = -std::numbers::pi_v<float> * 0.5F;
constexpr float kPi = std::numbers::pi_v<float>;

// StatusFlags bits matching decomp character.h.
constexpr std::uint16_t kStatusParalyzed = 1U << 2U;
constexpr std::uint16_t kStatusBlind = 1U << 3U;
constexpr std::uint16_t kStatusSilenced = 1U << 4U;
constexpr std::uint16_t kStatusConfused = 1U << 5U;
constexpr std::uint16_t kStatusSleeping = 1U << 6U;
constexpr std::uint16_t kStatusPoisoned = 1U << 7U;
constexpr std::uint16_t kStatusPetrified = 1U << 8U;
constexpr std::uint16_t kStatusEgg = 1U << 11U;

using NormPos = platform::VisualViewportCoord;
using Gates = platform::VisualDispatchGates;

float LevelScale(int level) noexcept
{
    return platform::VisualIntensityScale(std::max(1, level));
}

NormPos ToNormPos(std::int16_t raw_x, std::int16_t raw_y, float fallback_x = kDefaultCenterX,
                  float fallback_y = kDefaultCenterY) noexcept
{
    return platform::MapOptionalScreenToVisualCoord(raw_x, raw_y, kFeedbackCoordUnset, fallback_x,
                                                    fallback_y);
}

platform::VisualLuminanceTier ToPlatformLum(LuminanceClass lum) noexcept
{
    switch (lum)
    {
    case LuminanceClass::NonLuminous:
        return platform::VisualLuminanceTier::NonLuminous;
    case LuminanceClass::SubtleGlint:
        return platform::VisualLuminanceTier::SubtleGlint;
    case LuminanceClass::ElementalGlow:
        return platform::VisualLuminanceTier::ElementalGlow;
    case LuminanceClass::RadiantUltimate:
        return platform::VisualLuminanceTier::RadiantUltimate;
    }
    return platform::VisualLuminanceTier::NonLuminous;
}

void AttachCustomImpulse(platform::VisualMotifDesc& motif, LuminanceClass lum,
                         std::uint32_t color_rgb, float radius, float peak,
                         float duration_sec) noexcept
{
    motif.luminance = ToPlatformLum(lum);
    motif.custom_impulse_rgb = color_rgb;
    motif.custom_impulse_radius = radius;
    motif.custom_impulse_peak = peak;
    motif.custom_impulse_duration_sec = duration_sec;
}

void AttachPresetImpulse(platform::VisualMotifDesc& motif, LuminanceClass lum,
                         platform::LightImpulsePreset preset, float scale) noexcept
{
    motif.luminance = ToPlatformLum(lum);
    motif.use_preset_impulse = true;
    motif.impulse_preset = preset;
    motif.preset_impulse_scale = scale;
    motif.custom_impulse_rgb = 0xFFE4A8U;
}

void AttachWave(platform::VisualMotifDesc& motif, const NormPos& pos, float intensity, float radius,
                std::uint32_t color_rgb, bool shockwave, float duration_sec = 0.28F) noexcept
{
    motif.trigger_wave = true;
    motif.wave = {
        .screen_x = pos.screen_x,
        .screen_y = pos.screen_y,
        .intensity = std::clamp(intensity, 0.0F, 1.25F),
        .radius = radius,
        .duration_sec = duration_sec,
        .color_rgb = color_rgb,
        .shockwave = shockwave,
    };
}

void DispatchPillarAndGlimmer(const NormPos& target, std::uint32_t c0, std::uint32_t c1,
                              std::size_t beam_count, std::size_t star_count, float beam_alpha,
                              float emissive, const Gates& gates,
                              bool world_anchored = false) noexcept
{
    (void)platform::DispatchVisualMotif(
        platform::MakePillarAndGlimmerMotif(target, {c0, c1}, beam_count, star_count, beam_alpha,
                                            emissive, world_anchored),
        gates);
}

std::size_t ResolveProfileBaseCount(const AbilityVisualProfile& prof) noexcept
{
    if (prof.family == MechanicFamily::TacticalTrick)
    {
        return 2U;
    }
    if (prof.family == MechanicFamily::SummonUltimate)
    {
        return 8U;
    }
    return static_cast<std::size_t>(3U + (prof.tier * 2U));
}

float ResolveProfileEmissive(LuminanceClass lum) noexcept
{
    switch (lum)
    {
    case LuminanceClass::NonLuminous:
        return 0.0F;
    case LuminanceClass::SubtleGlint:
        return 0.35F;
    case LuminanceClass::ElementalGlow:
        return 0.68F;
    case LuminanceClass::RadiantUltimate:
        return 0.90F;
    }
    return 0.0F;
}

bool IsVelocityAlignedFamily(MechanicFamily family) noexcept
{
    return family == MechanicFamily::PhysicalStrike || family == MechanicFamily::PrecisionBlade ||
           family == MechanicFamily::HeavySlam || family == MechanicFamily::ElementalStrike;
}

void ResolveBurstDirection(const AbilityVisualProfile& prof, const NormPos& target,
                           const NormPos& origin, bool is_hit, bool drain, float& dir,
                           float& cone) noexcept
{
    dir = kUpAngle;
    cone = kPi;
    if (drain)
    {
        dir = platform::ComputeVisualTrajectoryAngle(target, origin, kUpAngle);
        cone = 0.52F;
        return;
    }
    if (prof.directional && origin.screen_x != kDefaultCenterX)
    {
        dir = platform::ComputeVisualTrajectoryAngle(origin, target, kUpAngle);
        cone = 0.85F;
        return;
    }
    if (is_hit)
    {
        cone = 1.15F;
    }
}

void AttachProfileSecondary(platform::VisualMotifDesc& motif, const AbilityVisualProfile& prof,
                            const NormPos& target, std::size_t count, float emissive, float dir,
                            float cone) noexcept
{
    if (prof.secondary_kind == prof.primary_kind || count < 4U)
    {
        return;
    }
    motif.emit_secondary = true;
    motif.secondary = {
        .kind = prof.secondary_kind,
        .layer = platform::ParticleLayer::EffectFront,
        .count = std::max<std::size_t>(1U, count / 3U),
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = 0.04F,
        .spread_y = 0.03F,
        .speed = prof.speed * 0.72F,
        .size = 0.70F,
        .life_sec = prof.life_sec * 1.12F,
        .emissive = emissive * 0.75F,
        .color_rgb = prof.start_rgb,
        .end_color_rgb = prof.end_rgb,
        .alpha_scale = prof.alpha_scale * 0.78F,
        .dir_angle_rad = dir,
        .cone_half_angle_rad = cone,
        .gravity = prof.gravity * 0.8F,
        .drag = prof.drag * 0.9F,
    };
}

void AttachProfileCascadeAndWave(platform::VisualMotifDesc& motif, const AbilityVisualProfile& prof,
                                 const NormPos& target, int level, bool crit_boost,
                                 int battle_modern_fx_level, bool retail_aoe,
                                 int exp_spell_aura_mode) noexcept
{
    if (exp_spell_aura_mode >= 2 && prof.luminance != LuminanceClass::NonLuminous)
    {
        motif.cascade_pigment = {prof.start_rgb, prof.end_rgb};
        motif.beam_count = static_cast<std::size_t>(std::min(4, 1 + level));
        motif.glimmer_count = static_cast<std::size_t>(std::min(5, 2 + level));
        motif.beam_alpha = 0.38F;
        motif.beam_size = retail_aoe ? 1.08F : 0.92F;
        motif.glimmer_size = 0.82F;
        motif.cascade_emissive = 0.82F;
    }
    if (battle_modern_fx_level > 0 && (prof.impact_wave || crit_boost))
    {
        AttachWave(motif, target, (crit_boost ? 0.85F : 0.72F) * LevelScale(battle_modern_fx_level),
                   prof.tier >= 3U ? 62.0F : 46.0F, prof.start_rgb, prof.impact_wave || crit_boost);
    }
}

void DispatchProfileBurst(const AbilityVisualProfile& prof, const NormPos& target,
                          const NormPos& origin, int level, bool crit_boost, bool is_hit,
                          int battle_modern_fx_level, const Gates& gates,
                          std::uint8_t retail_power = 0U, bool retail_aoe = false,
                          int exp_spell_aura_mode = 0) noexcept
{
    if (prof.family == MechanicFamily::Placeholder)
    {
        return;
    }
    const float scale = LevelScale(level);
    const float power_ratio = std::clamp(static_cast<float>(retail_power) / 120.0F, 0.0F, 1.0F);
    const float retail_power_mul = retail_power > 0U ? (0.88F + (0.36F * power_ratio)) : 1.0F;
    const float aoe_mul = retail_aoe ? 1.18F : 1.0F;
    const bool drain =
        prof.family == MechanicFamily::DrainLife || prof.family == MechanicFamily::DrainMana;
    float dir = kUpAngle;
    float cone = kPi;
    ResolveBurstDirection(prof, target, origin, is_hit, drain, dir, cone);
    const auto count =
        std::min<std::size_t>(16U, static_cast<std::size_t>(std::lround(
                                       static_cast<float>(ResolveProfileBaseCount(prof)) * scale *
                                       retail_power_mul * aoe_mul * (crit_boost ? 1.45F : 1.0F))));
    const float emissive = ResolveProfileEmissive(prof.luminance);
    const bool high_tier = prof.tier >= 3U;
    platform::VisualMotifDesc motif = platform::MakeBurstMotif(
        target,
        {
            .kind = prof.primary_kind,
            .layer = platform::ParticleLayer::Effect,
            .count = std::max<std::size_t>(1U, count),
            .origin_x = target.norm_x,
            .origin_y = target.norm_y,
            .spread_x = high_tier ? 0.08F : 0.045F,
            .spread_y = high_tier ? 0.06F : 0.035F,
            .speed = prof.speed * (crit_boost ? 1.25F : 1.0F),
            .size = (0.72F + (0.14F * static_cast<float>(prof.tier))) * (crit_boost ? 1.15F : 1.0F),
            .life_sec = prof.life_sec * (crit_boost ? 1.12F : 1.0F),
            .emissive = emissive,
            .color_rgb = prof.start_rgb,
            .end_color_rgb = prof.end_rgb,
            .alpha_scale = prof.alpha_scale,
            .dir_angle_rad = dir,
            .cone_half_angle_rad = cone,
            .gravity = prof.gravity,
            .drag = prof.drag,
            .velocity_aligned = IsVelocityAlignedFamily(prof.family) || drain || crit_boost,
            .world_anchored = false,
        });
    AttachProfileSecondary(motif, prof, target, count, emissive, dir, cone);
    AttachPresetImpulse(motif, prof.luminance, prof.impulse_preset,
                        scale * retail_power_mul * (crit_boost ? 1.25F : 0.85F));
    AttachProfileCascadeAndWave(motif, prof, target, level, crit_boost, battle_modern_fx_level,
                                retail_aoe, exp_spell_aura_mode);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void AttachBasicHitExtras(platform::VisualMotifDesc& motif, const NormPos& target, std::uint32_t c0,
                          std::uint32_t c1, int level, bool crit, bool combo,
                          int battle_modern_fx_level) noexcept
{
    if (!crit && !combo)
    {
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, c0, 34.0F, 0.11F, 0.14F);
        return;
    }
    motif.cascade_pigment = {c0, c1};
    motif.glimmer_count = static_cast<std::size_t>(std::min(4, 1 + level));
    motif.glimmer_size = crit ? 0.88F : 0.72F;
    motif.cascade_emissive = 0.72F;
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, c0, crit ? 52.0F : 40.0F,
                        crit ? 0.26F : 0.16F, crit ? 0.24F : 0.16F);
    if (battle_modern_fx_level > 0)
    {
        AttachWave(motif, target, (crit ? 0.88F : 0.55F) * LevelScale(battle_modern_fx_level),
                   crit ? 56.0F : 42.0F, c0, crit);
    }
}

void HandleBasicHitBurst(const FeedbackEvent& ev, const NormPos& target, int level, bool crit,
                         int battle_modern_fx_level, const Gates& gates) noexcept
{
    const float scale = LevelScale(level);
    const bool combo = ev.cue == FeedbackCueID::SuperComboStep;
    const float combo_mul =
        combo ? (1.0F + (0.12F * static_cast<float>(std::min<int>(ev.combo_step, 6)))) : 1.0F;
    const auto count = std::min<std::size_t>(
        16U, static_cast<std::size_t>(std::lround((crit ? 9.0F : 5.0F) * scale * combo_mul)));
    const std::uint32_t c0 = crit ? 0xFFF4C8U : 0xFFD888U;
    const std::uint32_t c1 = crit ? 0xFF6A28U : 0xD8762CU;
    platform::VisualMotifDesc motif =
        platform::MakeBurstMotif(target, {
                                             .kind = platform::ParticleKind::ShimmerGlint,
                                             .layer = platform::ParticleLayer::Effect,
                                             .count = count,
                                             .origin_x = target.norm_x,
                                             .origin_y = target.norm_y,
                                             .spread_x = 0.032F,
                                             .spread_y = 0.028F,
                                             .speed = (crit ? 0.50F : 0.38F) * combo_mul,
                                             .size = crit ? 0.90F : 0.72F,
                                             .life_sec = crit ? 0.34F : 0.26F,
                                             .emissive = crit ? 0.88F : 0.60F,
                                             .color_rgb = c0,
                                             .end_color_rgb = c1,
                                             .alpha_scale = crit ? 0.92F : 0.82F,
                                             .dir_angle_rad = kUpAngle,
                                             .cone_half_angle_rad = 1.15F,
                                             .gravity = 0.95F,
                                             .drag = 3.8F,
                                             .velocity_aligned = true,
                                         });
    AttachBasicHitExtras(motif, target, c0, c1, level, crit, combo, battle_modern_fx_level);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void HandleParryBurst(const FeedbackEvent& ev, const NormPos& target, int level,
                      const Gates& gates) noexcept
{
    const float dir = ev.actor_slot < 3U ? -0.45F : -2.69F;
    platform::VisualMotifDesc motif = platform::MakeBurstMotif(
        target,
        {
            .kind = platform::ParticleKind::FrostShard,
            .layer = platform::ParticleLayer::EffectFront,
            .count = std::max<std::size_t>(3U, static_cast<std::size_t>(3 * std::max(1, level))),
            .origin_x = target.norm_x,
            .origin_y = target.norm_y,
            .spread_x = 0.025F,
            .spread_y = 0.025F,
            .speed = 0.42F,
            .size = 0.72F,
            .life_sec = 0.26F,
            .emissive = 0.55F,
            .color_rgb = 0xE8F6FFU,
            .end_color_rgb = 0x6CA8E8U,
            .alpha_scale = 0.86F,
            .dir_angle_rad = dir,
            .cone_half_angle_rad = 0.52F,
            .gravity = 0.80F,
            .drag = 4.2F,
            .velocity_aligned = true,
        });
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, 0xB8E4FFU, 36.0F, 0.13F, 0.14F);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void HandleDragonShiftBurst(const FeedbackEvent& ev, const NormPos& target, int level,
                            int battle_modern_fx_level, const Gates& gates) noexcept
{
    const auto form_id = static_cast<std::uint8_t>(ev.form_genes & 0xFFU);
    const auto& form = LookupDragonFormVisualProfile(form_id);
    const auto gene0 = static_cast<std::uint8_t>((ev.form_genes >> 16U) & 0xFFU);
    const auto gene_count = static_cast<std::uint8_t>((ev.form_genes >> 8U) & 0xFFU);
    const std::uint32_t c0 = gene_count > 0U && gene0 < kMechanicGeneCount
                                 ? LookupGeneVisualProfile(gene0).start_rgb
                                 : form.start_rgb;
    const bool shifting = ev.cue == FeedbackCueID::DragonShift;
    platform::VisualMotifDesc motif = platform::MakeBurstMotif(
        target, {
                    .kind = form.primary_kind,
                    .layer = platform::ParticleLayer::EffectFront,
                    .count = std::min<std::size_t>(16U, static_cast<std::size_t>(4 + (level * 3))),
                    .origin_x = target.norm_x,
                    .origin_y = target.norm_y,
                    .spread_x = 0.055F,
                    .spread_y = 0.050F,
                    .speed = shifting ? 0.44F : 0.24F,
                    .size = shifting ? 0.96F : 0.72F,
                    .life_sec = shifting ? 0.62F : 0.42F,
                    .emissive = shifting ? 0.85F : 0.35F,
                    .color_rgb = c0,
                    .end_color_rgb = form.end_rgb,
                    .alpha_scale = shifting ? 0.88F : 0.62F,
                    .dir_angle_rad = kUpAngle,
                    .cone_half_angle_rad = kPi,
                    .gravity = form.gravity,
                    .drag = 2.6F,
                });
    if (shifting)
    {
        motif.cascade_pigment = {c0, form.end_rgb};
        motif.beam_count = static_cast<std::size_t>(std::min(5, 2 + level));
        motif.beam_alpha = 0.44F;
        motif.beam_size = 1.05F;
        motif.cascade_emissive = 0.88F;
        AttachPresetImpulse(motif, LuminanceClass::RadiantUltimate,
                            platform::LightImpulsePreset::Dragon, LevelScale(level));
        if (battle_modern_fx_level > 0)
        {
            AttachWave(motif, target, 0.90F * LevelScale(battle_modern_fx_level), 64.0F, c0, true,
                       0.34F);
        }
    }
    (void)platform::DispatchVisualMotif(motif, gates);
}

SustainedStatusKind ResolveStatusKind(std::uint16_t status_mask) noexcept
{
    if ((status_mask & kStatusSleeping) != 0U)
    {
        return SustainedStatusKind::Sleep;
    }
    if ((status_mask & kStatusParalyzed) != 0U)
    {
        return SustainedStatusKind::Paralysis;
    }
    if ((status_mask & kStatusConfused) != 0U)
    {
        return SustainedStatusKind::Confuse;
    }
    if ((status_mask & kStatusBlind) != 0U)
    {
        return SustainedStatusKind::Blind;
    }
    if ((status_mask & kStatusSilenced) != 0U)
    {
        return SustainedStatusKind::Silence;
    }
    if ((status_mask & kStatusPetrified) != 0U)
    {
        return SustainedStatusKind::Petrified;
    }
    return SustainedStatusKind::Poison;
}

void HandleStatusEvent(const FeedbackEvent& ev, const NormPos& target, int level,
                       const Gates& gates) noexcept
{
    if (ev.spell_id != 0U)
    {
        DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, target, level, false,
                             false, 0, gates);
        return;
    }
    const auto& prof = LookupSustainedStatusProfile(ResolveStatusKind(ev.status_mask));
    const std::size_t count = static_cast<std::size_t>(std::max(0, level)) + 2U;
    (void)platform::DispatchVisualMotif(
        platform::MakeBurstMotif(target,
                                 {
                                     .kind = prof.kind,
                                     .layer = platform::ParticleLayer::Effect,
                                     .count = count,
                                     .origin_x = target.norm_x,
                                     .origin_y = target.norm_y,
                                     .spread_x = 0.038F,
                                     .spread_y = 0.032F,
                                     .speed = 0.14F,
                                     .size = 0.72F,
                                     .life_sec = prof.life_sec * 0.75F,
                                     .emissive = 0.0F,
                                     .color_rgb = prof.start_rgb,
                                     .end_color_rgb = prof.end_rgb,
                                     .alpha_scale = prof.alpha_scale,
                                     .gravity = prof.gravity,
                                     .drag = 2.0F,
                                 }),
        gates);
}

void HandleChestOrKeyItem(const NormPos& target, int level, float scale,
                          const Gates& gates) noexcept
{
    platform::VisualMotifDesc motif = platform::MakeBurstMotif(
        target, {
                    .kind = platform::ParticleKind::ChrysmSparkle,
                    .layer = platform::ParticleLayer::EffectFront,
                    .count = static_cast<std::size_t>(std::lround(4.0F * scale)),
                    .origin_x = target.norm_x,
                    .origin_y = target.norm_y,
                    .spread_x = 0.035F,
                    .spread_y = 0.025F,
                    .speed = 0.22F,
                    .size = 0.78F,
                    .life_sec = 0.56F,
                    .emissive = 0.65F,
                    .color_rgb = 0xFFF2A4U,
                    .end_color_rgb = 0xF09C2CU,
                    .alpha_scale = 0.85F,
                    .dir_angle_rad = kUpAngle,
                    .cone_half_angle_rad = 0.65F,
                    .gravity = -0.22F,
                    .drag = 2.4F,
                    .world_anchored = true,
                });
    motif.cascade_pigment = {0xFFF6C8U, 0xF2A83CU};
    motif.beam_count = 1U;
    motif.glimmer_count = static_cast<std::size_t>(std::max(2, level + 1));
    motif.beam_alpha = 0.34F;
    motif.cascade_emissive = 0.58F;
    motif.cascade_world_anchored = true;
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, 0xFFE68CU, 40.0F, 0.16F, 0.26F);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void HandleCampOrInn(const NormPos& target, int level, float scale, const Gates& gates) noexcept
{
    const std::size_t count = static_cast<std::size_t>(std::max(0, level)) + 2U;
    platform::VisualMotifDesc motif =
        platform::MakeBurstMotif(target, {
                                             .kind = platform::ParticleKind::HolyMote,
                                             .layer = platform::ParticleLayer::Effect,
                                             .count = count,
                                             .origin_x = target.norm_x,
                                             .origin_y = target.norm_y,
                                             .spread_x = 0.048F,
                                             .spread_y = 0.032F,
                                             .speed = 0.12F,
                                             .size = 0.74F,
                                             .life_sec = 0.74F,
                                             .emissive = 0.45F,
                                             .color_rgb = 0x9AFFC2U,
                                             .end_color_rgb = 0xFFF098U,
                                             .alpha_scale = 0.62F,
                                             .dir_angle_rad = kUpAngle,
                                             .cone_half_angle_rad = 0.85F,
                                             .gravity = -0.20F,
                                             .drag = 1.8F,
                                             .world_anchored = true,
                                         });
    motif.cascade_pigment = {0xA4FFD0U, 0xFFF2A8U};
    motif.beam_count = 2U;
    motif.glimmer_count = count;
    motif.beam_alpha = 0.36F;
    motif.cascade_emissive = 0.52F;
    motif.cascade_world_anchored = true;
    AttachPresetImpulse(motif, LuminanceClass::SubtleGlint, platform::LightImpulsePreset::Heal,
                        0.65F * scale);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void HandleDoorWarp(const NormPos& target, int level, const Gates& gates) noexcept
{
    const std::size_t count = static_cast<std::size_t>(std::max(0, level)) + 2U;
    platform::VisualMotifDesc motif =
        platform::MakeBurstMotif(target, {
                                             .kind = platform::ParticleKind::AuraMote,
                                             .layer = platform::ParticleLayer::Effect,
                                             .count = count,
                                             .origin_x = target.norm_x,
                                             .origin_y = target.norm_y,
                                             .spread_x = 0.045F,
                                             .spread_y = 0.045F,
                                             .speed = 0.16F,
                                             .size = 0.76F,
                                             .life_sec = 0.60F,
                                             .emissive = 0.38F,
                                             .color_rgb = 0xB8F2FFU,
                                             .end_color_rgb = 0x8A64F8U,
                                             .alpha_scale = 0.56F,
                                             .dir_angle_rad = kUpAngle,
                                             .cone_half_angle_rad = kPi,
                                             .gravity = -0.14F,
                                             .drag = 2.0F,
                                             .world_anchored = true,
                                         });
    motif.cascade_pigment = {0xB8F2FFU, 0x8A64F8U};
    motif.beam_count = 1U;
    motif.glimmer_count = count;
    motif.beam_alpha = 0.32F;
    motif.cascade_emissive = 0.55F;
    motif.cascade_world_anchored = true;
    (void)platform::DispatchVisualMotif(motif, gates);
}

void HandleFloorDamageCue(const NormPos& target, float scale, const Gates& gates) noexcept
{
    (void)platform::DispatchVisualMotif(
        platform::MakeBurstMotif(target,
                                 {
                                     .kind = platform::ParticleKind::FlameCinder,
                                     .layer = platform::ParticleLayer::Effect,
                                     .count = static_cast<std::size_t>(std::lround(3.0F * scale)),
                                     .origin_x = target.norm_x,
                                     .origin_y = target.norm_y,
                                     .spread_x = 0.03F,
                                     .spread_y = 0.02F,
                                     .speed = 0.20F,
                                     .size = 0.68F,
                                     .life_sec = 0.36F,
                                     .emissive = 0.45F,
                                     .color_rgb = 0xFF883CU,
                                     .end_color_rgb = 0xB82820U,
                                     .alpha_scale = 0.72F,
                                     .dir_angle_rad = kUpAngle,
                                     .cone_half_angle_rad = 0.90F,
                                     .gravity = -0.26F,
                                     .drag = 2.8F,
                                     .world_anchored = true,
                                 }),
        gates);
}

void HandleFishingCue(const NormPos& target, int level, float scale, bool record,
                      const Gates& gates) noexcept
{
    if (record)
    {
        const std::size_t stars = static_cast<std::size_t>(std::max(0, level)) + 3U;
        DispatchPillarAndGlimmer(target, 0xFFF2B8U, 0x78E0FFU, 1U, stars, 0.36F, 0.62F, gates,
                                 true);
    }
    (void)platform::DispatchVisualMotif(
        platform::MakeBurstMotif(target,
                                 {
                                     .kind = platform::ParticleKind::RainSplash,
                                     .layer = platform::ParticleLayer::EffectFront,
                                     .count = static_cast<std::size_t>(std::lround(3.0F * scale)),
                                     .origin_x = target.norm_x,
                                     .origin_y = target.norm_y,
                                     .spread_x = 0.04F,
                                     .spread_y = 0.02F,
                                     .speed = 0.16F,
                                     .size = 0.85F,
                                     .life_sec = 0.32F,
                                     .emissive = 0.0F,
                                     .color_rgb = 0xDCEFFFU,
                                     .end_color_rgb = 0x62A8E8U,
                                     .alpha_scale = 0.70F,
                                     .world_anchored = true,
                                 }),
        gates);
}

void HandleFieldOrMinigame(const FeedbackEvent& ev, const NormPos& target, int level,
                           const Gates& gates) noexcept
{
    const float scale = LevelScale(level);
    const std::size_t stars = static_cast<std::size_t>(std::max(0, level)) + 2U;
    switch (ev.cue)
    {
    case FeedbackCueID::ChestOpen:
    case FeedbackCueID::KeyItem:
        HandleChestOrKeyItem(target, level, scale, gates);
        break;
    case FeedbackCueID::CampInn:
    case FeedbackCueID::PartyRest:
        HandleCampOrInn(target, level, scale, gates);
        break;
    case FeedbackCueID::DoorWarp:
        HandleDoorWarp(target, level, gates);
        break;
    case FeedbackCueID::UISave:
    case FeedbackCueID::UISkillLearn:
    case FeedbackCueID::UIMasterEnroll:
        DispatchPillarAndGlimmer(target, 0xFFF4C4U, 0x74DCFFU,
                                 ev.cue == FeedbackCueID::UISave ? 2U : 1U, stars, 0.35F, 0.55F,
                                 gates, false);
        break;
    case FeedbackCueID::FloorDamage:
        HandleFloorDamageCue(target, scale, gates);
        break;
    case FeedbackCueID::FishingRecordCatch:
        HandleFishingCue(target, level, scale, true, gates);
        break;
    case FeedbackCueID::FishingBite:
    case FeedbackCueID::FishingSplash:
    case FeedbackCueID::FishingCatch:
        HandleFishingCue(target, level, scale, false, gates);
        break;
    case FeedbackCueID::FairyNews:
    case FeedbackCueID::WoodchopPass:
    case FeedbackCueID::CasinoPayout:
        DispatchPillarAndGlimmer(target, 0xFFF6C0U, 0xFFD060U, 0U, stars, 0.0F, 0.56F, gates, true);
        break;
    case FeedbackCueID::DishScore:
        if (ev.intensity >= 0.70F)
        {
            DispatchPillarAndGlimmer(target, 0xFFF6C0U, 0xFFB854U, 0U, stars, 0.0F, 0.52F, gates,
                                     true);
        }
        break;
    default:
        break;
    }
}

void EmitOneSustainedMote(const NormPos& pos, platform::ParticleKind kind, std::uint32_t c0,
                          std::uint32_t c1, float grav, float speed, float life_sec,
                          float alpha_scale, float emissive) noexcept
{
    (void)platform::DispatchVisualMotif(platform::MakeSustainedMoteMotif(pos, kind, {c0, c1}, grav,
                                                                         speed, life_sec,
                                                                         alpha_scale, emissive),
                                        false);
}

SustainedStatusKind PickAilmentKind(std::uint16_t flags, bool& out_found) noexcept
{
    out_found = true;
    if ((flags & kStatusPoisoned) != 0U)
    {
        return SustainedStatusKind::Poison;
    }
    if ((flags & kStatusSleeping) != 0U)
    {
        return SustainedStatusKind::Sleep;
    }
    if ((flags & kStatusParalyzed) != 0U)
    {
        return SustainedStatusKind::Paralysis;
    }
    if ((flags & kStatusConfused) != 0U)
    {
        return SustainedStatusKind::Confuse;
    }
    if ((flags & kStatusBlind) != 0U)
    {
        return SustainedStatusKind::Blind;
    }
    if ((flags & kStatusSilenced) != 0U)
    {
        return SustainedStatusKind::Silence;
    }
    if ((flags & kStatusPetrified) != 0U)
    {
        return SustainedStatusKind::Petrified;
    }
    if ((flags & kStatusEgg) != 0U)
    {
        return SustainedStatusKind::Egg;
    }
    out_found = false;
    return SustainedStatusKind::Poison;
}

SustainedStatusKind PickAuraKind(const BattleCombatantVisual& c, bool& out_found) noexcept
{
    out_found = true;
    if ((c.aura_flags & SceneAuraWardBarrier) != 0U)
    {
        return SustainedStatusKind::WardBarrier;
    }
    if ((c.aura_flags & SceneAuraStanceFocus) != 0U)
    {
        return SustainedStatusKind::StanceFocus;
    }
    if ((c.aura_flags & SceneAuraVulnCurse) != 0U)
    {
        return SustainedStatusKind::VulnHolyGloom;
    }
    if ((c.aura_flags & SceneAuraStatBuff) != 0U)
    {
        switch (c.form_or_stat_hint & SceneCombatantHintMask)
        {
        case 1U:
            return SustainedStatusKind::BuffDefense;
        case 2U:
            return SustainedStatusKind::BuffSpeed;
        case 3U:
            return SustainedStatusKind::BuffMind;
        default:
            return SustainedStatusKind::BuffOffense;
        }
    }
    if ((c.aura_flags & SceneAuraStatDebuff) != 0U)
    {
        return SustainedStatusKind::DebuffStat;
    }
    out_found = false;
    return SustainedStatusKind::Poison;
}

SustainedStatusKind PickPrimaryAilmentOrAura(const BattleCombatantVisual& c,
                                             bool& out_found) noexcept
{
    const SustainedStatusKind ailment = PickAilmentKind(c.status_flags, out_found);
    if (out_found)
    {
        return ailment;
    }
    return PickAuraKind(c, out_found);
}

void DispatchHealOrReviveCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                             int plevel, int battle_modern_fx_level, int exp_spell_aura_mode,
                             const Gates& gates) noexcept
{
    if (ev.spell_id != 0U)
    {
        DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, plevel, false,
                             false, battle_modern_fx_level, gates, ev.power, ev.aoe != 0U,
                             exp_spell_aura_mode);
        return;
    }
    if (ev.cue == FeedbackCueID::Heal && ev.status_mask == 2U)
    {
        platform::VisualMotifDesc motif =
            platform::MakeBurstMotif(target, {
                                                 .kind = platform::ParticleKind::ArcaneSpark,
                                                 .layer = platform::ParticleLayer::Effect,
                                                 .count = static_cast<std::size_t>(plevel) + 2U,
                                                 .origin_x = target.norm_x,
                                                 .origin_y = target.norm_y,
                                                 .spread_x = 0.036F,
                                                 .spread_y = 0.030F,
                                                 .speed = 0.14F,
                                                 .size = 0.70F,
                                                 .life_sec = 0.52F,
                                                 .emissive = 0.45F,
                                                 .color_rgb = 0x9CE8FFU,
                                                 .end_color_rgb = 0x6488F8U,
                                                 .alpha_scale = 0.66F,
                                                 .dir_angle_rad = kUpAngle,
                                                 .cone_half_angle_rad = 0.90F,
                                                 .gravity = -0.18F,
                                                 .drag = 2.0F,
                                             });
        motif.cascade_pigment = {0xA8F0FFU, 0x6C88F8U};
        motif.glimmer_count = 2U;
        motif.cascade_emissive = 0.48F;
        (void)platform::DispatchVisualMotif(motif, gates);
        return;
    }
    const std::uint16_t fallback_id = ev.cue == FeedbackCueID::Revive ? 76U : 70U;
    DispatchProfileBurst(LookupAbilityVisualProfile(fallback_id), target, origin, plevel, false,
                         false, battle_modern_fx_level, gates);
}

void DispatchHeartbeatCue(const FeedbackEvent& ev, const NormPos& target, int plevel,
                          const Gates& gates) noexcept
{
    if (ev.status_mask != 0U)
    {
        platform::VisualMotifDesc motif = platform::MakePillarAndGlimmerMotif(
            target, {0xFFF0A8U, 0xF07828U}, 2U, static_cast<std::size_t>(plevel) + 2U, 0.42F, 0.72F,
            false);
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, 0xFFD070U, 46.0F, 0.22F, 0.28F);
        (void)platform::DispatchVisualMotif(motif, gates);
        return;
    }
    (void)platform::DispatchVisualMotif(
        platform::MakeBurstMotif(target,
                                 {
                                     .kind = platform::ParticleKind::AuraMote,
                                     .layer = platform::ParticleLayer::Effect,
                                     .count = 2U,
                                     .origin_x = target.norm_x,
                                     .origin_y = target.norm_y,
                                     .spread_x = 0.032F,
                                     .spread_y = 0.028F,
                                     .speed = 0.09F,
                                     .size = 0.66F,
                                     .life_sec = 0.54F,
                                     .emissive = 0.25F,
                                     .color_rgb = 0xE84848U,
                                     .end_color_rgb = 0x781C24U,
                                     .alpha_scale = 0.42F,
                                     .dir_angle_rad = kUpAngle,
                                     .cone_half_angle_rad = kPi,
                                     .gravity = -0.10F,
                                     .drag = 1.6F,
                                 }),
        gates);
}

void DispatchEnemyDefeatCue(const FeedbackEvent& ev, const NormPos& target, int plevel,
                            int battle_modern_fx_level, const Gates& gates) noexcept
{
    const float scale = LevelScale(plevel) * (ev.boss_flag ? 1.65F : 1.0F);
    platform::VisualMotifDesc motif = platform::MakeBurstMotif(
        target, {
                    .kind = ev.boss_flag ? platform::ParticleKind::ChrysmSparkle
                                         : platform::ParticleKind::Ember,
                    .layer = platform::ParticleLayer::EffectFront,
                    .count = std::min<std::size_t>(
                        16U, static_cast<std::size_t>(std::lround(5.0F * scale))),
                    .origin_x = target.norm_x,
                    .origin_y = target.norm_y,
                    .spread_x = ev.boss_flag ? 0.065F : 0.042F,
                    .spread_y = ev.boss_flag ? 0.055F : 0.036F,
                    .speed = 0.22F,
                    .size = ev.boss_flag ? 0.96F : 0.74F,
                    .life_sec = ev.boss_flag ? 0.76F : 0.52F,
                    .emissive = ev.boss_flag ? 0.78F : 0.42F,
                    .color_rgb = ev.boss_flag ? 0xFFF2B8U : 0xFFA852U,
                    .end_color_rgb = ev.boss_flag ? 0x74C8FFU : 0xC83A28U,
                    .alpha_scale = 0.80F,
                    .dir_angle_rad = kUpAngle,
                    .cone_half_angle_rad = 1.05F,
                    .gravity = -0.26F,
                    .drag = 1.4F,
                });
    if (ev.boss_flag && battle_modern_fx_level > 0)
    {
        AttachWave(motif, target, 0.92F * LevelScale(battle_modern_fx_level), 68.0F, 0xFFF0B4U,
                   true, 0.38F);
    }
    (void)platform::DispatchVisualMotif(motif, gates);
}

bool DispatchCombatCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                       int plevel, int battle_modern_fx_level, int exp_spell_aura_mode,
                       const Gates& gates) noexcept
{
    switch (ev.cue)
    {
    case FeedbackCueID::OutgoingHit:
    case FeedbackCueID::IncomingHit:
        if (ev.spell_id != 0U)
        {
            DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, plevel,
                                 false, true, battle_modern_fx_level, gates, ev.power, ev.aoe != 0U,
                                 exp_spell_aura_mode);
        }
        else
        {
            HandleBasicHitBurst(ev, target, plevel, false, battle_modern_fx_level, gates);
        }
        return true;
    case FeedbackCueID::OutgoingCrit:
    case FeedbackCueID::IncomingCrit:
    case FeedbackCueID::SuperComboStep:
        if (ev.spell_id != 0U && ev.cue != FeedbackCueID::SuperComboStep)
        {
            DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, plevel,
                                 true, true, battle_modern_fx_level, gates, ev.power, ev.aoe != 0U,
                                 exp_spell_aura_mode);
        }
        else
        {
            HandleBasicHitBurst(ev, target, plevel, true, battle_modern_fx_level, gates);
        }
        return true;
    case FeedbackCueID::ParryBlock:
        HandleParryBurst(ev, target, plevel, gates);
        return true;
    case FeedbackCueID::SpellCast:
    case FeedbackCueID::SpellImpact:
        if (ev.spell_id != 0U)
        {
            DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, plevel,
                                 ev.aoe, false, battle_modern_fx_level, gates, ev.power,
                                 ev.aoe != 0U, exp_spell_aura_mode);
        }
        return true;
    case FeedbackCueID::Heal:
    case FeedbackCueID::Revive:
        DispatchHealOrReviveCue(ev, target, origin, plevel, battle_modern_fx_level,
                                exp_spell_aura_mode, gates);
        return true;
    default:
        return false;
    }
}

void DispatchLevelUpCue(const NormPos& target, int plevel, const Gates& gates) noexcept
{
    platform::VisualMotifDesc motif = platform::MakePillarAndGlimmerMotif(
        target, {0xFFF4C4U, 0xF0A830U}, static_cast<std::size_t>(std::min(5, 2 + plevel)),
        static_cast<std::size_t>(std::min(12, 4 + (plevel * 2))), 0.46F, 0.76F, false);
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, 0xFFE89CU, 54.0F, 0.24F, 0.34F);
    (void)platform::DispatchVisualMotif(motif, gates);
}

void DispatchPartyKoCue(const NormPos& target, const Gates& gates) noexcept
{
    (void)platform::DispatchVisualMotif(
        platform::MakeBurstMotif(target,
                                 {
                                     .kind = platform::ParticleKind::AuraMote,
                                     .layer = platform::ParticleLayer::Effect,
                                     .count = 3U,
                                     .origin_x = target.norm_x,
                                     .origin_y = target.norm_y,
                                     .spread_x = 0.038F,
                                     .spread_y = 0.030F,
                                     .speed = 0.12F,
                                     .size = 0.74F,
                                     .life_sec = 0.68F,
                                     .emissive = 0.0F,
                                     .color_rgb = 0xD8E0F0U,
                                     .end_color_rgb = 0x50586CU,
                                     .alpha_scale = 0.48F,
                                     .dir_angle_rad = kUpAngle,
                                     .cone_half_angle_rad = 0.85F,
                                     .gravity = -0.12F,
                                     .drag = 1.5F,
                                 }),
        gates);
}

bool DispatchOutcomeCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                        int plevel, int battle_modern_fx_level, const Gates& gates) noexcept
{
    switch (ev.cue)
    {
    case FeedbackCueID::LevelUp:
        DispatchLevelUpCue(target, plevel, gates);
        return true;
    case FeedbackCueID::Preemptive:
        DispatchPillarAndGlimmer(target, 0xFFF6C8U, 0x7CE8FFU, 1U,
                                 static_cast<std::size_t>(plevel) + 3U, 0.34F, 0.62F, gates);
        return true;
    case FeedbackCueID::Victory:
        DispatchPillarAndGlimmer(target, 0xFFF4B8U, 0xFFD060U, 0U,
                                 static_cast<std::size_t>(plevel) + 3U, 0.0F, 0.56F, gates);
        return true;
    case FeedbackCueID::Heartbeat:
        DispatchHeartbeatCue(ev, target, plevel, gates);
        return true;
    case FeedbackCueID::PartyKO:
        DispatchPartyKoCue(target, gates);
        return true;
    case FeedbackCueID::EnemyDefeat:
        DispatchEnemyDefeatCue(ev, target, plevel, battle_modern_fx_level, gates);
        return true;
    case FeedbackCueID::DragonShift:
    case FeedbackCueID::DragonRevert:
        HandleDragonShiftBurst(ev, target, plevel, battle_modern_fx_level, gates);
        return true;
    case FeedbackCueID::BossRoar:
        if (battle_modern_fx_level > 0)
        {
            platform::VisualMotifDesc motif{};
            motif.anchor = target;
            AttachWave(motif, target, 0.80F * LevelScale(battle_modern_fx_level), 72.0F, 0xFFB870U,
                       true, 0.36F);
            (void)platform::DispatchVisualMotif(motif, gates);
        }
        return true;
    case FeedbackCueID::StatusInflict:
    case FeedbackCueID::PoisonTick:
        HandleStatusEvent(ev, target, plevel, gates);
        return true;
    case FeedbackCueID::StatusRecover:
        DispatchProfileBurst(LookupAbilityVisualProfile(75U), target, origin, std::min(plevel, 1),
                             false, false, 0, gates);
        return true;
    default:
        return false;
    }
}

float ResolveAuraAlphaMul(int status_aura_level) noexcept
{
    if (status_aura_level <= 1)
    {
        return 0.78F;
    }
    if (status_aura_level == 2)
    {
        return 1.0F;
    }
    return 1.18F;
}

void EmitDragonFormAura(const BattleCombatantVisual& c, const NormPos& pos, std::uint8_t idx,
                        int status_aura_level, std::uint64_t tick, bool exp_ribbons,
                        float alpha_mul, const Gates& aura_gates) noexcept
{
    const std::uint8_t form_id =
        (c.aura_flags & SceneAuraWeretiger) != 0U
            ? 25U
            : static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    const auto& form = LookupDragonFormVisualProfile(form_id);
    const std::uint32_t cadence = std::max<std::uint32_t>(
        32U, form.cadence_ticks / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * 19U)) % cadence) != 0U)
    {
        return;
    }
    const bool alt = ((tick / cadence) & 1U) != 0U;
    EmitOneSustainedMote(pos, alt ? form.secondary_kind : form.primary_kind, form.start_rgb,
                         form.end_rgb, form.gravity, 0.055F, 0.92F, 0.46F * alpha_mul,
                         form.emissive);
    if (exp_ribbons)
    {
        DispatchPillarAndGlimmer(pos, form.start_rgb, form.end_rgb, 1U, 1U, 0.26F * alpha_mul,
                                 std::max(0.32F, form.emissive), aura_gates);
    }
}

void EmitStanceFocusAura(std::uint8_t hint, const NormPos& pos, std::uint8_t idx,
                         int status_aura_level, std::uint64_t tick, float alpha_mul,
                         const Gates& aura_gates) noexcept
{
    const std::uint32_t cadence =
        std::max<std::uint32_t>(36U, 80U / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * 17U)) % cadence) != 0U)
    {
        return;
    }
    if (hint == 11U)
    {
        DispatchPillarAndGlimmer(pos, 0xFFF8C8U, 0x6CE4FFU, 1U, 1U, 0.32F * alpha_mul, 0.56F,
                                 aura_gates);
        return;
    }
    EmitOneSustainedMote(pos, platform::ParticleKind::StarGlimmer, 0xC4F4FFU, 0xFFE28AU, -0.14F,
                         0.055F, 0.68F, 0.44F * alpha_mul, 0.32F);
}

void EmitCombatantAura(const BattleCombatantVisual& c, std::uint8_t idx, int status_aura_level,
                       std::uint64_t tick, bool exp_ribbons, float alpha_mul,
                       const Gates& aura_gates) noexcept
{
    if ((c.aura_flags & SceneAuraActive) == 0U)
    {
        return;
    }
    const NormPos pos = ToNormPos(c.screen_x, static_cast<std::int16_t>(c.screen_y - 14));
    if ((c.aura_flags & (SceneAuraDragonForm | SceneAuraWeretiger)) != 0U)
    {
        EmitDragonFormAura(c, pos, idx, status_aura_level, tick, exp_ribbons, alpha_mul,
                           aura_gates);
        return;
    }
    const auto hint = static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    if ((c.aura_flags & SceneAuraStanceFocus) != 0U && hint >= 10U)
    {
        EmitStanceFocusAura(hint, pos, idx, status_aura_level, tick, alpha_mul, aura_gates);
        return;
    }
    bool found = false;
    const SustainedStatusKind sk = PickPrimaryAilmentOrAura(c, found);
    if (!found)
    {
        return;
    }
    const auto& prof = LookupSustainedStatusProfile(sk);
    const std::uint32_t cadence = std::max<std::uint32_t>(
        40U, prof.cadence_ticks / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * 23U)) % cadence) == 0U)
    {
        EmitOneSustainedMote(pos, prof.kind, prof.start_rgb, prof.end_rgb, prof.gravity, prof.speed,
                             prof.life_sec, prof.alpha_scale * alpha_mul, prof.emissive);
    }
}

// NOLINTEND(readability-magic-numbers)
} // namespace

void DispatchVisualFeedbackEvent(const FeedbackEvent& ev, int combat_particles_level,
                                 int battle_modern_fx_level,
                                 int experimental_spell_aura_mode) noexcept
{
    if (platform::IsWeatherVanillaDisabled() ||
        (combat_particles_level <= 0 && battle_modern_fx_level <= 0))
    {
        return;
    }
    const Gates gates{
        .allow_particles = combat_particles_level > 0,
        .allow_impulses = combat_particles_level > 0 || battle_modern_fx_level > 0,
        .allow_waves = battle_modern_fx_level > 0,
    };
    const NormPos target = ToNormPos(ev.screen_x, ev.screen_y);
    const NormPos origin = ToNormPos(ev.origin_x, ev.origin_y);
    const int plevel = std::max(0, combat_particles_level);
    if (DispatchCombatCue(ev, target, origin, plevel, battle_modern_fx_level,
                          experimental_spell_aura_mode, gates))
    {
        return;
    }
    if (DispatchOutcomeCue(ev, target, origin, plevel, battle_modern_fx_level, gates))
    {
        return;
    }
    HandleFieldOrMinigame(ev, target, plevel, gates);
}

void EmitSustainedBattleAuras(const FieldEnvironment& field, int status_aura_level,
                              std::uint64_t tick, int experimental_spell_aura_mode) noexcept
{
    if (status_aura_level <= 0 || platform::IsWeatherVanillaDisabled() ||
        field.region == SceneMap || field.combatant_count == 0U)
    {
        return;
    }
    const bool exp_ribbons = experimental_spell_aura_mode >= 2;
    const float alpha_mul = ResolveAuraAlphaMul(status_aura_level);
    const std::uint8_t count =
        std::min<std::uint8_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    const Gates aura_gates{.allow_particles = true, .allow_impulses = false, .allow_waves = false};
    for (std::uint8_t i = 0U; i < count; ++i)
    {
        EmitCombatantAura(field.combatants[i], i, status_aura_level, tick, exp_ribbons, alpha_mul,
                          aura_gates);
    }
}

} // namespace runtime
