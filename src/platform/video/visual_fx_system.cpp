#include "platform/video/visual_fx_system.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <numbers>

namespace platform
{
namespace
{

constexpr float kBaseW = 320.0F;
constexpr float kBaseH = 240.0F;
constexpr float kUpAngle = -std::numbers::pi_v<float> * 0.5F;
constexpr float kIntensitySubtle = 0.72F;
constexpr float kIntensityBalanced = 1.0F;
constexpr float kIntensityStrong = 1.28F;
constexpr float kMaxCustomImpulsePeak = 0.36F;
constexpr float kMaxPresetImpulseScale = 1.35F;
constexpr std::uint16_t kStatusPoisonedBit = 1U << 7U;

std::atomic<bool> s_flash_reduction{false};
std::atomic<int> s_combat_particles{0};
std::atomic<int> s_spell_particles{0};
std::atomic<int> s_status_aura_fx{0};
std::atomic<int> s_battle_modern_fx{0};
std::atomic<int> s_character_micro_fx{0};
std::atomic<int> s_yoshikawa_style{0};
std::atomic<int> s_exp_spell_aura_mode{0};
std::atomic<int> s_visual_viewport_w{320};

std::mutex s_impact_pulses_mutex;
std::array<ActiveBattleImpactPulse, 4> s_impact_pulses{};

const char* LightImpulsePresetName(LightImpulsePreset preset) noexcept
{
    switch (preset)
    {
    case LightImpulsePreset::Fire:
        return "fire";
    case LightImpulsePreset::Thunder:
        return "thunder";
    case LightImpulsePreset::Frost:
        return "frost";
    case LightImpulsePreset::Holy:
        return "holy";
    case LightImpulsePreset::Earth:
        return "earth";
    case LightImpulsePreset::Dragon:
        return "dragon";
    case LightImpulsePreset::Wind:
        return "wind";
    case LightImpulsePreset::Heal:
        return "heal";
    case LightImpulsePreset::Custom:
        break;
    }
    return nullptr;
}

std::size_t EmitCascade(const VisualMotifDesc& motif) noexcept
{
    std::size_t emitted = 0U;
    if (motif.beam_count > 0U)
    {
        emitted += EmitParticles({
            .kind = ParticleKind::LightBeam,
            .layer = ParticleLayer::EffectFront,
            .count = motif.beam_count,
            .origin_x = motif.anchor.norm_x,
            .origin_y = motif.anchor.norm_y,
            .spread_x = 0.032F,
            .spread_y = 0.016F,
            .speed = 0.10F,
            .size = motif.beam_size,
            .life_sec = 0.72F,
            .emissive = motif.cascade_emissive,
            .color_rgb = motif.cascade_pigment.start_rgb,
            .end_color_rgb = motif.cascade_pigment.end_rgb,
            .alpha_scale = motif.beam_alpha,
            .dir_angle_rad = kUpAngle,
            .cone_half_angle_rad = 0.18F,
            .gravity = -0.16F,
            .drag = 1.4F,
            .world_anchored = motif.cascade_world_anchored,
        });
    }
    if (motif.glimmer_count > 0U)
    {
        emitted += EmitParticles({
            .kind = ParticleKind::StarGlimmer,
            .layer = ParticleLayer::EffectFront,
            .count = motif.glimmer_count,
            .origin_x = motif.anchor.norm_x,
            .origin_y = motif.anchor.norm_y,
            .spread_x = 0.044F,
            .spread_y = 0.034F,
            .speed = 0.20F,
            .size = motif.glimmer_size,
            .life_sec = 0.58F,
            .emissive = motif.cascade_emissive * 0.90F,
            .color_rgb = motif.cascade_pigment.start_rgb,
            .end_color_rgb = motif.cascade_pigment.end_rgb,
            .alpha_scale = 0.76F,
            .dir_angle_rad = kUpAngle,
            .cone_half_angle_rad = 0.95F,
            .gravity = -0.18F,
            .drag = 2.2F,
            .world_anchored = motif.cascade_world_anchored,
        });
    }
    return emitted;
}

std::uint32_t DispatchMotifImpulse(const VisualMotifDesc& motif) noexcept
{
    if (motif.luminance == VisualLuminanceTier::NonLuminous)
    {
        return 0U;
    }
    if (motif.use_preset_impulse && motif.preset_impulse_scale > 0.01F)
    {
        const float clamped_scale = std::min(motif.preset_impulse_scale, kMaxPresetImpulseScale);
        if (const char* name = LightImpulsePresetName(motif.impulse_preset); name != nullptr)
        {
            return TriggerRenderLightImpulsePreset(name, motif.anchor.screen_x,
                                                   motif.anchor.screen_y, LightSpace::Screen,
                                                   clamped_scale);
        }
        return TriggerRenderLightImpulse(RenderLightImpulse{
            .space = LightSpace::Screen,
            .x = motif.anchor.screen_x,
            .y = motif.anchor.screen_y,
            .radius = 42.0F,
            .peak_intensity = std::min(0.16F * clamped_scale, kMaxCustomImpulsePeak),
            .color_rgb = motif.custom_impulse_rgb,
            .duration_sec = 0.22F,
            .attack_sec = 0.025F,
            .decay_power = 2.0F,
        });
    }
    if (motif.custom_impulse_peak > 0.01F)
    {
        return TriggerRenderLightImpulse(RenderLightImpulse{
            .space = LightSpace::Screen,
            .x = motif.anchor.screen_x,
            .y = motif.anchor.screen_y,
            .radius = std::max(28.0F, motif.custom_impulse_radius),
            .peak_intensity = std::min(motif.custom_impulse_peak, kMaxCustomImpulsePeak),
            .color_rgb = motif.custom_impulse_rgb,
            .duration_sec = motif.custom_impulse_duration_sec,
            .attack_sec = 0.025F,
            .decay_power = 2.0F,
        });
    }
    return 0U;
}

} // namespace

void SetVisualFxFlashReduction(bool enabled) noexcept
{
    s_flash_reduction.store(enabled, std::memory_order_relaxed);
}

void SyncVisualFxFieldControls(const FieldEffects& effects) noexcept
{
    s_combat_particles.store(effects.combat_particles, std::memory_order_relaxed);
    s_spell_particles.store(effects.spell_particles, std::memory_order_relaxed);
    s_status_aura_fx.store(effects.status_aura_fx, std::memory_order_relaxed);
}

void SyncVisualFxLightControls(const LightControls& controls) noexcept
{
    s_battle_modern_fx.store(controls.battle_modern_fx, std::memory_order_relaxed);
    s_character_micro_fx.store(controls.character_micro_fx, std::memory_order_relaxed);
    s_yoshikawa_style.store(controls.yoshikawa_style, std::memory_order_relaxed);
    s_exp_spell_aura_mode.store(controls.experimental_spell_aura_mode, std::memory_order_relaxed);
}

void SetActiveVisualViewportWidth(int width) noexcept
{
    s_visual_viewport_w.store(std::max(320, width), std::memory_order_relaxed);
}

int ActiveVisualViewportWidth() noexcept
{
    return s_visual_viewport_w.load(std::memory_order_relaxed);
}

void TriggerBattleImpactPulse(const BattleImpactPulse& pulse) noexcept
{
    if (IsWeatherVanillaDisabled() || pulse.intensity <= 0.001F || pulse.duration_sec <= 0.01F)
    {
        return;
    }
    const std::scoped_lock lock(s_impact_pulses_mutex);
    std::size_t target = s_impact_pulses.size();
    float max_prog = -1.0F;
    std::size_t evict = 0U;
    for (std::size_t i = 0U; i < s_impact_pulses.size(); ++i)
    {
        if (!s_impact_pulses[i].active)
        {
            target = i;
            break;
        }
        const float prog =
            s_impact_pulses[i].elapsed_sec / std::max(0.001F, s_impact_pulses[i].duration_sec);
        if (prog > max_prog)
        {
            max_prog = prog;
            evict = i;
        }
    }
    if (target >= s_impact_pulses.size())
    {
        target = evict;
    }
    s_impact_pulses[target] = {
        .screen_x = pulse.screen_x,
        .screen_y = pulse.screen_y,
        .intensity = std::clamp(pulse.intensity, 0.0F, 1.25F),
        .radius = std::clamp(pulse.radius, 12.0F, 160.0F),
        .elapsed_sec = 0.0F,
        .duration_sec = std::clamp(pulse.duration_sec, 0.05F, 2.0F),
        .color_rgb = pulse.color_rgb & 0xFFFFFFU,
        .shockwave = pulse.shockwave,
        .active = true,
    };
}

void ClearBattleImpactPulses() noexcept
{
    const std::scoped_lock lock(s_impact_pulses_mutex);
    s_impact_pulses = {};
}

void StepBattleImpactPulses(float dt_sec) noexcept
{
    const std::scoped_lock lock(s_impact_pulses_mutex);
    for (auto& pulse : s_impact_pulses)
    {
        if (!pulse.active)
        {
            continue;
        }
        pulse.elapsed_sec += dt_sec;
        if (pulse.elapsed_sec >= pulse.duration_sec)
        {
            pulse = {};
        }
    }
}

bool QueryPeakBattleImpactPulse(ActiveBattleImpactPulse& out) noexcept
{
    const std::scoped_lock lock(s_impact_pulses_mutex);
    bool found = false;
    for (const auto& pulse : s_impact_pulses)
    {
        if (pulse.active && (!found || pulse.intensity > out.intensity))
        {
            out = pulse;
            found = true;
        }
    }
    return found;
}

VisualFxPolicy ResolveActiveVisualFxPolicy() noexcept
{
    return {
        .vanilla_disabled = IsWeatherVanillaDisabled(),
        .flash_reduction = s_flash_reduction.load(std::memory_order_relaxed),
        .combat_particles = s_combat_particles.load(std::memory_order_relaxed),
        .spell_particles = s_spell_particles.load(std::memory_order_relaxed),
        .status_aura_fx = s_status_aura_fx.load(std::memory_order_relaxed),
        .battle_modern_fx = s_battle_modern_fx.load(std::memory_order_relaxed),
        .character_micro_fx = s_character_micro_fx.load(std::memory_order_relaxed),
        .yoshikawa_style = s_yoshikawa_style.load(std::memory_order_relaxed),
        .experimental_spell_aura_mode = s_exp_spell_aura_mode.load(std::memory_order_relaxed),
    };
}

ElementalVisualSignature ResolveElementalSignature(std::uint16_t retail_element_mask) noexcept
{
    if ((retail_element_mask & (1U << 0U)) != 0U)
    {
        return {1.0F,
                ParticleKind::FlameCinder,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Fire,
                {0xFFE07AU, 0xE83C18U},
                -0.28F,
                2.2F,
                0.28F,
                0.85F};
    }
    if ((retail_element_mask & (1U << 1U)) != 0U)
    {
        return {2.0F,
                ParticleKind::FrostShard,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Frost,
                {0xDCF8FFU, 0x389CF0U},
                0.42F,
                2.2F,
                0.28F,
                0.85F};
    }
    if ((retail_element_mask & (1U << 2U)) != 0U)
    {
        return {3.0F,
                ParticleKind::ArcaneSpark,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Thunder,
                {0xFFF2A8U, 0x4C8AFFU},
                0.04F,
                2.2F,
                0.28F,
                0.85F};
    }
    if ((retail_element_mask & (1U << 4U)) != 0U)
    {
        return {4.0F,
                ParticleKind::LeafPetal,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Wind,
                {0xCEFFB8U, 0x58C088U},
                -0.12F,
                2.2F,
                0.28F,
                0.80F};
    }
    if ((retail_element_mask & (1U << 5U)) != 0U)
    {
        return {6.0F,
                ParticleKind::HolyMote,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Holy,
                {0xFFF8D0U, 0x7CF4B8U},
                -0.22F,
                2.2F,
                0.28F,
                0.85F};
    }
    if ((retail_element_mask & (1U << 3U)) != 0U)
    {
        return {5.0F,
                ParticleKind::DesertSand,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Earth,
                {0xECC47CU, 0x9C6834U},
                0.46F,
                2.2F,
                0.28F,
                0.78F};
    }
    if ((retail_element_mask & ((1U << 6U) | (1U << 7U) | (1U << 8U))) != 0U)
    {
        return {3.0F,
                ParticleKind::ChrysmSparkle,
                ParticleKind::StarGlimmer,
                LightImpulsePreset::Custom,
                {0xDCB8FFU, 0x6268E8U},
                -0.14F,
                2.2F,
                0.28F,
                0.85F};
    }
    return {0.0F,
            ParticleKind::HolyMote,
            ParticleKind::LightBeam,
            LightImpulsePreset::Holy,
            {0xFFF4C8U, 0x8CE8FFU},
            -0.20F,
            2.2F,
            0.28F,
            0.85F};
}

CombatantAuraSignature
ResolveCombatantAuraSignature(const BattleCombatantVisual& combatant) noexcept
{
    if ((combatant.aura_flags & SceneAuraActive) == 0U)
    {
        return {};
    }
    const auto hint =
        static_cast<std::uint8_t>(combatant.form_or_stat_hint & SceneCombatantHintMask);
    if ((combatant.aura_flags & SceneAuraDragonForm) != 0U)
    {
        return {5, 3.0F, 1.0F, ResolveDragonFormPigment(hint), true};
    }
    if ((combatant.aura_flags & SceneAuraWeretiger) != 0U)
    {
        return {5, 3.0F, 1.0F, ResolveDragonFormPigment(25U), true};
    }
    if ((combatant.aura_flags & SceneAuraWardBarrier) != 0U)
    {
        return {4, 2.0F, 1.0F, {0x8CE4FFU, 0x5C98E8U}, true};
    }
    if ((combatant.aura_flags & SceneAuraStanceFocus) != 0U)
    {
        const bool learning = hint == 11U;
        const bool exam_or_learn = hint >= 10U;
        return {3, 1.5F, learning ? 1.0F : 0.72F,
                exam_or_learn ? PigmentPair{0x7CEBFFU, 0x6280E8U}
                              : PigmentPair{0xFFE694U, 0xF08C34U},
                true};
    }
    if ((combatant.aura_flags & SceneAuraStatBuff) != 0U)
    {
        return {2, 1.0F, 0.45F, ResolveStatBuffPigment(hint), true};
    }
    if ((combatant.status_flags & kStatusPoisonedBit) != 0U)
    {
        return {1, 1.0F, 0.0F, {0x9BC44EU, 0x4E6828U}, true};
    }
    if ((combatant.aura_flags & (SceneAuraVulnCurse | SceneAuraStatDebuff)) != 0U)
    {
        return {1, 1.0F, 0.0F, {0x9480B8U, 0x463864U}, true};
    }
    return {};
}

float VisualIntensityScale(int level) noexcept
{
    if (level <= 0)
    {
        return 0.0F;
    }
    if (level == 1)
    {
        return kIntensitySubtle;
    }
    return level == 2 ? kIntensityBalanced : kIntensityStrong;
}

VisualViewportCoord MapScreenToVisualCoord(float screen_x, float screen_y) noexcept
{
    const float logical_w = static_cast<float>(std::max(320, ActiveVisualViewportWidth()));
    const float margin = 0.5F * (logical_w - kBaseW);
    return {
        .norm_x = std::clamp((screen_x + margin) / logical_w, 0.04F, 0.96F),
        .norm_y = std::clamp(screen_y / kBaseH, 0.06F, 0.94F),
        .screen_x = screen_x,
        .screen_y = screen_y,
    };
}

VisualViewportCoord MapOptionalScreenToVisualCoord(std::int16_t raw_x, std::int16_t raw_y,
                                                   std::int16_t unset_sentinel, float fallback_x,
                                                   float fallback_y) noexcept
{
    const float sx = (raw_x == unset_sentinel) ? fallback_x : static_cast<float>(raw_x);
    const float sy = (raw_y == unset_sentinel) ? fallback_y : static_cast<float>(raw_y);
    return MapScreenToVisualCoord(sx, sy);
}

float ComputeVisualTrajectoryAngle(const VisualViewportCoord& from, const VisualViewportCoord& to,
                                   float fallback_rad) noexcept
{
    const float dx = to.screen_x - from.screen_x;
    const float dy = to.screen_y - from.screen_y;
    if ((dx * dx) + (dy * dy) < 4.0F)
    {
        return fallback_rad;
    }
    return std::atan2(dy, dx);
}

VisualMotifDesc MakeBurstMotif(const VisualViewportCoord& anchor,
                               const ParticleEmitParams& primary) noexcept
{
    VisualMotifDesc motif{};
    motif.emit_primary = true;
    motif.anchor = anchor;
    motif.primary = primary;
    return motif;
}

VisualMotifDesc MakePillarAndGlimmerMotif(const VisualViewportCoord& anchor, PigmentPair pigment,
                                          std::size_t beam_count, std::size_t glimmer_count,
                                          float beam_alpha, float emissive,
                                          bool world_anchored) noexcept
{
    return {
        .anchor = anchor,
        .cascade_pigment = pigment,
        .beam_count = beam_count,
        .glimmer_count = glimmer_count,
        .beam_alpha = beam_alpha,
        .beam_size = 0.95F,
        .glimmer_size = 0.80F,
        .cascade_emissive = emissive,
        .cascade_world_anchored = world_anchored,
    };
}

VisualMotifDesc MakeSustainedMoteMotif(const VisualViewportCoord& anchor, ParticleKind kind,
                                       PigmentPair pigment, float gravity, float speed,
                                       float life_sec, float alpha_scale, float emissive) noexcept
{
    return MakeBurstMotif(anchor, {
                                      .kind = kind,
                                      .layer = ParticleLayer::Effect,
                                      .count = 1U,
                                      .origin_x = anchor.norm_x,
                                      .origin_y = anchor.norm_y,
                                      .spread_x = 0.032F,
                                      .spread_y = 0.028F,
                                      .speed = speed,
                                      .size = 0.62F,
                                      .life_sec = life_sec,
                                      .emissive = emissive,
                                      .color_rgb = pigment.start_rgb,
                                      .end_color_rgb = pigment.end_rgb,
                                      .alpha_scale = alpha_scale,
                                      .dir_angle_rad = kUpAngle,
                                      .cone_half_angle_rad = std::numbers::pi_v<float>,
                                      .gravity = gravity,
                                      .drag = 1.6F,
                                  });
}

VisualMotifDesc MakeActiveSpellStreamMotif(const VisualViewportCoord& anchor,
                                           std::uint16_t retail_element_mask, int level,
                                           bool spell_active) noexcept
{
    const ElementalVisualSignature sig = ResolveElementalSignature(retail_element_mask);
    VisualMotifDesc motif =
        MakeBurstMotif(anchor, {
                                   .kind = sig.primary_kind,
                                   .layer = ParticleLayer::Effect,
                                   .count = static_cast<std::size_t>(std::max(0, level)) * 2U,
                                   .origin_x = anchor.norm_x,
                                   .origin_y = anchor.norm_y,
                                   .spread_x = 0.14F,
                                   .spread_y = 0.10F,
                                   .speed = sig.speed,
                                   .size = 0.92F,
                                   .life_sec = 0.68F,
                                   .emissive = sig.emissive,
                                   .color_rgb = sig.pigment.start_rgb,
                                   .end_color_rgb = sig.pigment.end_rgb,
                                   .alpha_scale = 0.84F,
                                   .gravity = sig.gravity,
                                   .drag = sig.drag,
                               });
    if (spell_active)
    {
        const bool non_elem_beam = (retail_element_mask == 0U);
        motif.emit_secondary = true;
        motif.secondary = {
            .kind = sig.accent_kind,
            .layer = ParticleLayer::EffectFront,
            .count = static_cast<std::size_t>(std::max(1, level)),
            .origin_x = anchor.norm_x,
            .origin_y = anchor.norm_y,
            .spread_x = non_elem_beam ? 0.06F : 0.12F,
            .spread_y = non_elem_beam ? 0.03F : 0.08F,
            .speed = 0.16F,
            .size = non_elem_beam ? 0.92F : 0.78F,
            .life_sec = non_elem_beam ? 0.66F : 0.52F,
            .emissive = 0.74F,
            .color_rgb = sig.pigment.start_rgb,
            .end_color_rgb = sig.pigment.end_rgb,
            .alpha_scale = non_elem_beam ? 0.36F : 0.70F,
            .gravity = -0.14F,
            .drag = 2.4F,
        };
    }
    return motif;
}

VisualMotifDesc MakeMicroPresenceMotif(const VisualViewportCoord& anchor, ParticleKind kind,
                                       std::size_t count, float spread_x, float spread_y,
                                       float speed, float size, float life_sec, float emissive,
                                       std::uint32_t color_rgb) noexcept
{
    return MakeBurstMotif(anchor, {
                                      .kind = kind,
                                      .layer = ParticleLayer::Effect,
                                      .count = count,
                                      .origin_x = anchor.norm_x,
                                      .origin_y = anchor.norm_y,
                                      .spread_x = spread_x,
                                      .spread_y = spread_y,
                                      .speed = speed,
                                      .size = size,
                                      .life_sec = life_sec,
                                      .emissive = emissive,
                                      .color_rgb = color_rgb,
                                      .alpha_scale = 0.62F,
                                      .gravity = -0.10F,
                                      .drag = 1.6F,
                                  });
}

VisualDispatchResult DispatchVisualMotif(const VisualMotifDesc& motif,
                                         VisualDispatchGates gates) noexcept
{
    const VisualFxPolicy policy = ResolveActiveVisualFxPolicy();
    if (policy.vanilla_disabled)
    {
        return {};
    }
    VisualDispatchResult res{};
    if (gates.allow_particles)
    {
        if (motif.emit_primary && motif.primary.count > 0U)
        {
            res.emitted_particles += EmitParticles(motif.primary);
        }
        if (motif.emit_secondary && motif.secondary.count > 0U)
        {
            res.emitted_particles += EmitParticles(motif.secondary);
        }
    }
    if (policy.flash_reduction)
    {
        return res;
    }
    if (gates.allow_particles)
    {
        res.emitted_particles += EmitCascade(motif);
    }
    if (gates.allow_impulses)
    {
        res.impulse_id = DispatchMotifImpulse(motif);
    }
    if (gates.allow_waves && motif.trigger_wave && motif.wave.intensity > 0.001F)
    {
        TriggerBattleImpactPulse(motif.wave);
        res.wave_triggered = true;
    }
    return res;
}

VisualDispatchResult DispatchVisualMotif(const VisualMotifDesc& motif, bool flash_muted) noexcept
{
    if (flash_muted)
    {
        const VisualFxPolicy policy = ResolveActiveVisualFxPolicy();
        if (policy.vanilla_disabled)
        {
            return {};
        }
        VisualDispatchResult res{};
        if (motif.emit_primary && motif.primary.count > 0U)
        {
            res.emitted_particles += EmitParticles(motif.primary);
        }
        if (motif.emit_secondary && motif.secondary.count > 0U)
        {
            res.emitted_particles += EmitParticles(motif.secondary);
        }
        return res;
    }
    return DispatchVisualMotif(motif, VisualDispatchGates{
                                          .allow_particles = true,
                                          .allow_impulses = true,
                                          .allow_waves = true,
                                      });
}

} // namespace platform
