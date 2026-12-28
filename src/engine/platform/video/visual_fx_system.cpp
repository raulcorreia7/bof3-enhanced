#include "engine/platform/video/visual_fx_system.h"

#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <numbers>

namespace platform::gfx
{
namespace
{

constexpr float kBaseW = 320.0F;
constexpr float kBaseH = 240.0F;
constexpr int kMinViewportWidth = 320;
constexpr float kHalf = 0.5F;
constexpr float kUpAngle = -std::numbers::pi_v<float> * kHalf;
constexpr float kIntensitySubtle = 0.72F;
constexpr float kIntensityBalanced = 1.0F;
constexpr float kIntensityStrong = 1.28F;
constexpr float kMaxCustomImpulsePeak = 0.24F;
constexpr float kMaxPresetImpulseScale = 1.35F;
constexpr std::uint16_t kStatusPoisonedBit = 1U << 7U;

// Screen to normalized viewport mapping.
constexpr float kNormXMin = 0.04F;
constexpr float kNormXMax = 0.96F;
constexpr float kNormYMin = 0.06F;
constexpr float kNormYMax = 0.94F;
constexpr float kMinTrajectoryDistSq = 4.0F;

// Impact pulse slots and clamps.
constexpr std::size_t kImpactPulseSlotCount = 4U;
constexpr std::uint32_t kRgbMask = 0xFFFFFFU;
constexpr float kMinPulseIntensity = 0.001F;
constexpr float kMinPulseDurationSec = 0.01F;
constexpr float kPulseProgressDivisorFloor = 0.001F;
constexpr float kPulseIntensityMax = 0.55F;
constexpr float kPulseRadiusMin = 12.0F;
constexpr float kPulseRadiusMax = 160.0F;
constexpr float kPulseDurationMinSec = 0.05F;
constexpr float kPulseDurationMaxSec = 2.0F;

// Light impulse tuning.
constexpr float kMinPresetImpulseScale = 0.01F;
constexpr float kMinCustomImpulsePeak = 0.01F;
constexpr float kFallbackImpulseRadius = 42.0F;
constexpr float kFallbackImpulsePeakBase = 0.16F;
constexpr float kFallbackImpulseDurationSec = 0.22F;
constexpr float kImpulseAttackSec = 0.028F;
constexpr float kImpulseDecayPower = 2.0F;
constexpr float kMinCustomImpulseRadius = 28.0F;

// Cascade (beam and glimmer) tuning.
struct CascadeLayerTuning
{
    ParticleKind kind;
    float spread_x;
    float spread_y;
    float speed;
    float life_sec;
    float cone_half_angle_rad;
    float gravity;
    float drag;
};

constexpr CascadeLayerTuning kBeamTuning{
    ParticleKind::LightBeam, 0.032F, 0.016F, 0.12F, 0.34F, 0.18F, -0.16F, 1.8F};
constexpr CascadeLayerTuning kGlimmerTuning{
    ParticleKind::StarGlimmer, 0.044F, 0.034F, 0.22F, 0.28F, 0.95F, -0.18F, 2.8F};
constexpr float kGlimmerEmissiveScale = 0.90F;
constexpr float kGlimmerAlpha = 0.76F;
constexpr float kPillarBeamSize = 0.95F;
constexpr float kPillarGlimmerSize = 0.80F;

// Sustained mote and micro presence tuning.
constexpr float kMoteSpreadX = 0.032F;
constexpr float kMoteSpreadY = 0.028F;
constexpr float kMoteSize = 0.62F;
constexpr float kPresenceDrag = 1.6F;
constexpr float kPresenceAlpha = 0.62F;
constexpr float kPresenceGravity = -0.10F;

// Active spell stream tuning.
struct StreamAccentTuning
{
    float spread_x;
    float spread_y;
    float size;
    float life_sec;
    float alpha_scale;
};

constexpr StreamAccentTuning kBeamAccentTuning{0.06F, 0.03F, 0.92F, 0.30F, 0.34F};
constexpr StreamAccentTuning kElementalAccentTuning{0.08F, 0.055F, 0.60F, 0.26F, 0.60F};
constexpr float kStreamSpreadX = 0.085F;
constexpr float kStreamSpreadY = 0.065F;
constexpr float kStreamSize = 0.68F;
constexpr float kStreamLifeSec = 0.32F;
constexpr float kStreamAlpha = 0.68F;
constexpr float kAccentSpeed = 0.16F;
constexpr float kAccentEmissive = 0.74F;
constexpr float kAccentGravity = -0.14F;
constexpr float kAccentDrag = 2.4F;

// Elemental signatures.
constexpr float kElementDrag = 2.2F;
constexpr float kElementSpeed = 0.28F;
constexpr float kElementEmissive = 0.85F;

constexpr std::uint16_t kElementFireBit = 1U << 0U;
constexpr std::uint16_t kElementFrostBit = 1U << 1U;
constexpr std::uint16_t kElementThunderBit = 1U << 2U;
constexpr std::uint16_t kElementEarthBit = 1U << 3U;
constexpr std::uint16_t kElementWindBit = 1U << 4U;
constexpr std::uint16_t kElementHolyBit = 1U << 5U;
constexpr std::uint16_t kElementChrysmBits = (1U << 6U) | (1U << 7U) | (1U << 8U);

struct ElementRule
{
    std::uint16_t mask;
    ElementalVisualSignature signature;
};

constexpr ElementalVisualSignature MakeElementalSignature(float shader_hint, ParticleKind primary,
                                                          ParticleKind accent,
                                                          LightImpulsePreset preset,
                                                          PigmentPair pigment, float gravity,
                                                          float emissive) noexcept
{
    return {shader_hint, primary,      accent,        preset,  pigment,
            gravity,     kElementDrag, kElementSpeed, emissive};
}

constexpr float kHintFire = 1.0F;
constexpr float kHintFrost = 2.0F;
constexpr float kHintThunder = 3.0F;
constexpr float kHintWind = 4.0F;
constexpr float kHintEarth = 5.0F;
constexpr float kHintHoly = 6.0F;
constexpr float kHintChrysm = 3.0F;
constexpr float kHintNone = 0.0F;

constexpr std::array<ElementRule, 7> kElementRules = {{
    {kElementFireBit, MakeElementalSignature(kHintFire, ParticleKind::FlameCinder,
                                             ParticleKind::StarGlimmer, LightImpulsePreset::Fire,
                                             {0xFFE07AU, 0xE83C18U}, -0.28F, kElementEmissive)},
    {kElementFrostBit, MakeElementalSignature(kHintFrost, ParticleKind::FrostShard,
                                              ParticleKind::StarGlimmer, LightImpulsePreset::Frost,
                                              {0xDCF8FFU, 0x389CF0U}, 0.42F, kElementEmissive)},
    {kElementThunderBit,
     MakeElementalSignature(kHintThunder, ParticleKind::ArcaneSpark, ParticleKind::StarGlimmer,
                            LightImpulsePreset::Thunder, {0xFFF2A8U, 0x4C8AFFU}, 0.04F,
                            kElementEmissive)},
    {kElementWindBit,
     MakeElementalSignature(kHintWind, ParticleKind::LeafPetal, ParticleKind::StarGlimmer,
                            LightImpulsePreset::Wind, {0xCEFFB8U, 0x58C088U}, -0.12F, 0.80F)},
    {kElementHolyBit, MakeElementalSignature(kHintHoly, ParticleKind::HolyMote,
                                             ParticleKind::StarGlimmer, LightImpulsePreset::Holy,
                                             {0xFFF8D0U, 0x7CF4B8U}, -0.22F, kElementEmissive)},
    {kElementEarthBit,
     MakeElementalSignature(kHintEarth, ParticleKind::DesertSand, ParticleKind::StarGlimmer,
                            LightImpulsePreset::Earth, {0xECC47CU, 0x9C6834U}, 0.46F, 0.78F)},
    {kElementChrysmBits,
     MakeElementalSignature(kHintChrysm, ParticleKind::ChrysmSparkle, ParticleKind::StarGlimmer,
                            LightImpulsePreset::Custom, {0xDCB8FFU, 0x6268E8U}, -0.14F,
                            kElementEmissive)},
}};

constexpr ElementalVisualSignature kNeutralElementalSignature = MakeElementalSignature(
    kHintNone, ParticleKind::HolyMote, ParticleKind::LightBeam, LightImpulsePreset::Holy,
    {0xFFF4C8U, 0x8CE8FFU}, -0.20F, kElementEmissive);

// Combatant aura signatures.
struct AuraTier
{
    int priority;
    float shader_kind;
    float beam_strength;
};

constexpr AuraTier kDragonAuraTier{5, 3.0F, 1.0F};
constexpr AuraTier kWardAuraTier{4, 2.0F, 1.0F};
constexpr AuraTier kStanceAuraTier{3, 1.5F, 1.0F};
constexpr AuraTier kStatBuffAuraTier{2, 1.0F, 0.45F};
constexpr AuraTier kAilmentAuraTier{1, 1.0F, 0.0F};
constexpr float kStanceIdleBeamStrength = 0.72F;
constexpr std::uint8_t kWeretigerFormId = 25U;
constexpr std::uint8_t kStanceExamHint = 10U;
constexpr std::uint8_t kStanceLearningHint = 11U;
constexpr PigmentPair kWardPigment{0x8CE4FFU, 0x5C98E8U};
constexpr PigmentPair kStanceExamPigment{0x7CEBFFU, 0x6280E8U};
constexpr PigmentPair kStanceDefaultPigment{0xFFE694U, 0xF08C34U};
constexpr PigmentPair kPoisonPigment{0x9BC44EU, 0x4E6828U};
constexpr PigmentPair kCursePigment{0x9480B8U, 0x463864U};

CombatantAuraSignature MakeAura(const AuraTier& tier, float beam_strength,
                                PigmentPair pigment) noexcept
{
    return {tier.priority, tier.shader_kind, beam_strength, pigment, true};
}

std::atomic<bool> s_flash_reduction{false};
std::atomic<bool> s_diorama_details{false};
std::atomic<int> s_combat_particles{0};
std::atomic<int> s_spell_particles{0};
std::atomic<int> s_status_aura_fx{0};
std::atomic<int> s_battle_modern_fx{0};
std::atomic<int> s_exp_spell_aura_mode{0};
std::atomic<int> s_visual_viewport_w{kMinViewportWidth};

std::mutex s_impact_pulses_mutex;
std::array<ActiveBattleImpactPulse, kImpactPulseSlotCount> s_impact_pulses{};
std::atomic<std::size_t> s_active_impact_pulse_count{0U};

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

std::size_t EmitCascadeLayer(const VisualMotifDesc& motif, const CascadeLayerTuning& tuning,
                             std::size_t count, float size, float emissive,
                             float alpha_scale) noexcept
{
    return EmitParticles({
        .kind = tuning.kind,
        .layer = ParticleLayer::EffectFront,
        .count = count,
        .origin_x = motif.anchor.norm_x,
        .origin_y = motif.anchor.norm_y,
        .spread_x = tuning.spread_x,
        .spread_y = tuning.spread_y,
        .speed = tuning.speed,
        .size = size,
        .life_sec = tuning.life_sec,
        .emissive = emissive,
        .color_rgb = motif.cascade_pigment.start_rgb,
        .end_color_rgb = motif.cascade_pigment.end_rgb,
        .alpha_scale = alpha_scale,
        .dir_angle_rad = kUpAngle,
        .cone_half_angle_rad = tuning.cone_half_angle_rad,
        .gravity = tuning.gravity,
        .drag = tuning.drag,
        .world_anchored = motif.cascade_world_anchored,
        .animated_lifetime = motif.cascade_animated_lifetime,
    });
}

std::size_t EmitCascade(const VisualMotifDesc& motif) noexcept
{
    std::size_t emitted = 0U;
    if (motif.beam_count > 0U)
    {
        emitted += EmitCascadeLayer(motif, kBeamTuning, motif.beam_count, motif.beam_size,
                                    motif.cascade_emissive, motif.beam_alpha);
    }
    if (motif.glimmer_count > 0U)
    {
        emitted += EmitCascadeLayer(motif, kGlimmerTuning, motif.glimmer_count, motif.glimmer_size,
                                    motif.cascade_emissive * kGlimmerEmissiveScale, kGlimmerAlpha);
    }
    return emitted;
}

std::size_t EmitMotifPrimaryAndSecondary(const VisualMotifDesc& motif) noexcept
{
    std::size_t emitted = 0U;
    if (motif.emit_primary && motif.primary.count > 0U)
    {
        emitted += EmitParticles(motif.primary);
    }
    if (motif.emit_secondary && motif.secondary.count > 0U)
    {
        emitted += EmitParticles(motif.secondary);
    }
    return emitted;
}

std::uint32_t DispatchMotifImpulse(const VisualMotifDesc& motif) noexcept
{
    if (motif.luminance == VisualLuminanceTier::NonLuminous)
    {
        return 0U;
    }
    if (motif.use_preset_impulse && motif.preset_impulse_scale > kMinPresetImpulseScale)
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
            .radius = kFallbackImpulseRadius,
            .peak_intensity =
                std::min(kFallbackImpulsePeakBase * clamped_scale, kMaxCustomImpulsePeak),
            .color_rgb = motif.custom_impulse_rgb,
            .duration_sec = kFallbackImpulseDurationSec,
            .attack_sec = kImpulseAttackSec,
            .decay_power = kImpulseDecayPower,
        });
    }
    if (motif.custom_impulse_peak > kMinCustomImpulsePeak)
    {
        return TriggerRenderLightImpulse(RenderLightImpulse{
            .space = LightSpace::Screen,
            .x = motif.anchor.screen_x,
            .y = motif.anchor.screen_y,
            .radius = std::max(kMinCustomImpulseRadius, motif.custom_impulse_radius),
            .peak_intensity = std::min(motif.custom_impulse_peak, kMaxCustomImpulsePeak),
            .color_rgb = motif.custom_impulse_rgb,
            .duration_sec = motif.custom_impulse_duration_sec,
            .attack_sec = kImpulseAttackSec,
            .decay_power = kImpulseDecayPower,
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
    s_diorama_details.store(controls.diorama_details, std::memory_order_relaxed);
    s_battle_modern_fx.store(controls.battle_modern_fx, std::memory_order_relaxed);
    s_exp_spell_aura_mode.store(controls.experimental_spell_aura_mode, std::memory_order_relaxed);
}

void SetActiveVisualViewportWidth(int width) noexcept
{
    s_visual_viewport_w.store(std::max(kMinViewportWidth, width), std::memory_order_relaxed);
}

int ActiveVisualViewportWidth() noexcept
{
    return s_visual_viewport_w.load(std::memory_order_relaxed);
}

namespace
{
thread_local int s_impact_lock_depth = 0;

class ImpactLockGuard final
{
public:
    explicit ImpactLockGuard(std::mutex& m) noexcept : m_mutex(m), m_owned(s_impact_lock_depth == 0)
    {
        if (m_owned)
        {
            m_mutex.lock();
        }
        ++s_impact_lock_depth;
    }

    ~ImpactLockGuard() noexcept
    {
        --s_impact_lock_depth;
        if (m_owned)
        {
            m_mutex.unlock();
        }
    }

    ImpactLockGuard(const ImpactLockGuard&) = delete;
    ImpactLockGuard& operator=(const ImpactLockGuard&) = delete;

private:
    std::mutex& m_mutex;
    bool m_owned = false;
};
} // namespace

ScopedVisualFxLock::ScopedVisualFxLock() noexcept
{
    if (s_impact_lock_depth == 0)
    {
        s_impact_pulses_mutex.lock();
    }
    ++s_impact_lock_depth;
}

ScopedVisualFxLock::~ScopedVisualFxLock() noexcept
{
    --s_impact_lock_depth;
    if (s_impact_lock_depth == 0)
    {
        s_impact_pulses_mutex.unlock();
    }
}

void TriggerBattleImpactPulse(const BattleImpactPulse& pulse) noexcept
{
    if (IsWeatherVanillaDisabled() || pulse.intensity <= kMinPulseIntensity ||
        pulse.duration_sec <= kMinPulseDurationSec)
    {
        return;
    }
    const ImpactLockGuard lock(s_impact_pulses_mutex);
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
        const float prog = s_impact_pulses[i].elapsed_sec /
                           std::max(kPulseProgressDivisorFloor, s_impact_pulses[i].duration_sec);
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
    else
    {
        s_active_impact_pulse_count.fetch_add(1U, std::memory_order_release);
    }
    s_impact_pulses[target] = {
        .screen_x = pulse.screen_x,
        .screen_y = pulse.screen_y,
        .intensity = std::clamp(pulse.intensity, 0.0F, kPulseIntensityMax),
        .radius = std::clamp(pulse.radius, kPulseRadiusMin, kPulseRadiusMax),
        .elapsed_sec = 0.0F,
        .duration_sec = std::clamp(pulse.duration_sec, kPulseDurationMinSec, kPulseDurationMaxSec),
        .color_rgb = pulse.color_rgb & kRgbMask,
        .shockwave = pulse.shockwave,
        .active = true,
    };
}

void ClearBattleImpactPulses() noexcept
{
    if (s_active_impact_pulse_count.load(std::memory_order_acquire) == 0U)
    {
        return;
    }
    const ImpactLockGuard lock(s_impact_pulses_mutex);
    s_impact_pulses = {};
    s_active_impact_pulse_count.store(0U, std::memory_order_release);
}

void StepBattleImpactPulses(float dt_sec) noexcept
{
    if (s_active_impact_pulse_count.load(std::memory_order_acquire) == 0U)
    {
        return;
    }
    const ImpactLockGuard lock(s_impact_pulses_mutex);
    std::size_t active = 0U;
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
        else
        {
            ++active;
        }
    }
    s_active_impact_pulse_count.store(active, std::memory_order_release);
}

bool QueryPeakBattleImpactPulse(ActiveBattleImpactPulse& out) noexcept
{
    if (s_active_impact_pulse_count.load(std::memory_order_acquire) == 0U)
    {
        return false;
    }
    const ImpactLockGuard lock(s_impact_pulses_mutex);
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
        .diorama_details = s_diorama_details.load(std::memory_order_relaxed),
        .combat_particles = s_combat_particles.load(std::memory_order_relaxed),
        .spell_particles = s_spell_particles.load(std::memory_order_relaxed),
        .status_aura_fx = s_status_aura_fx.load(std::memory_order_relaxed),
        .battle_modern_fx = s_battle_modern_fx.load(std::memory_order_relaxed),
        .experimental_spell_aura_mode = s_exp_spell_aura_mode.load(std::memory_order_relaxed),
    };
}

ElementalVisualSignature ResolveElementalSignature(std::uint16_t retail_element_mask) noexcept
{
    for (const ElementRule& rule : kElementRules)
    {
        if ((retail_element_mask & rule.mask) != 0U)
        {
            return rule.signature;
        }
    }
    return kNeutralElementalSignature;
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
        return MakeAura(kDragonAuraTier, kDragonAuraTier.beam_strength,
                        ResolveDragonFormPigment(hint));
    }
    if ((combatant.aura_flags & SceneAuraWeretiger) != 0U)
    {
        return MakeAura(kDragonAuraTier, kDragonAuraTier.beam_strength,
                        ResolveDragonFormPigment(kWeretigerFormId));
    }
    if ((combatant.aura_flags & SceneAuraWardBarrier) != 0U)
    {
        return MakeAura(kWardAuraTier, kWardAuraTier.beam_strength, kWardPigment);
    }
    if ((combatant.aura_flags & SceneAuraStanceFocus) != 0U)
    {
        const bool learning = hint == kStanceLearningHint;
        const bool exam_or_learn = hint >= kStanceExamHint;
        return MakeAura(kStanceAuraTier,
                        learning ? kStanceAuraTier.beam_strength : kStanceIdleBeamStrength,
                        exam_or_learn ? kStanceExamPigment : kStanceDefaultPigment);
    }
    if ((combatant.aura_flags & SceneAuraStatBuff) != 0U)
    {
        return MakeAura(kStatBuffAuraTier, kStatBuffAuraTier.beam_strength,
                        ResolveStatBuffPigment(hint));
    }
    if ((combatant.status_flags & kStatusPoisonedBit) != 0U)
    {
        return MakeAura(kAilmentAuraTier, kAilmentAuraTier.beam_strength, kPoisonPigment);
    }
    if ((combatant.aura_flags & (SceneAuraVulnFire | SceneAuraVulnCurse | SceneAuraStatDebuff)) !=
        0U)
    {
        return MakeAura(kAilmentAuraTier, kAilmentAuraTier.beam_strength, kCursePigment);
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
    constexpr float kCullMarginNorm = 0.06F;
    const float logical_w =
        static_cast<float>(std::max(kMinViewportWidth, ActiveVisualViewportWidth()));
    const float margin = kHalf * (logical_w - kBaseW);
    const float raw_x = (screen_x + margin) / logical_w;
    const float raw_y = screen_y / kBaseH;
    const bool in_view = raw_x >= -kCullMarginNorm && raw_x <= (1.0F + kCullMarginNorm) &&
                         raw_y >= -kCullMarginNorm && raw_y <= (1.0F + kCullMarginNorm);
    return {
        .norm_x = raw_x,
        .norm_y = raw_y,
        .screen_x = screen_x,
        .screen_y = screen_y,
        .in_view = in_view,
    };
}

VisualViewportCoord MapOptionalScreenToVisualCoord(std::int16_t raw_x, std::int16_t raw_y,
                                                   std::int16_t unset_sentinel, float fallback_x,
                                                   float fallback_y) noexcept
{
    if (raw_x == unset_sentinel || raw_y == unset_sentinel)
    {
        const float logical_w =
            static_cast<float>(std::max(kMinViewportWidth, ActiveVisualViewportWidth()));
        const float margin = kHalf * (logical_w - kBaseW);
        return {
            .norm_x = std::clamp((fallback_x + margin) / logical_w, kNormXMin, kNormXMax),
            .norm_y = std::clamp(fallback_y / kBaseH, kNormYMin, kNormYMax),
            .screen_x = fallback_x,
            .screen_y = fallback_y,
            .in_view = true,
        };
    }
    return MapScreenToVisualCoord(static_cast<float>(raw_x), static_cast<float>(raw_y));
}

float ComputeVisualTrajectoryAngle(const VisualViewportCoord& from, const VisualViewportCoord& to,
                                   float fallback_rad) noexcept
{
    const float dx = to.screen_x - from.screen_x;
    const float dy = to.screen_y - from.screen_y;
    if ((dx * dx) + (dy * dy) < kMinTrajectoryDistSq)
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
        .beam_size = kPillarBeamSize,
        .glimmer_size = kPillarGlimmerSize,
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
                                      .spread_x = kMoteSpreadX,
                                      .spread_y = kMoteSpreadY,
                                      .speed = speed,
                                      .size = kMoteSize,
                                      .life_sec = life_sec,
                                      .emissive = emissive,
                                      .color_rgb = pigment.start_rgb,
                                      .end_color_rgb = pigment.end_rgb,
                                      .alpha_scale = alpha_scale,
                                      .dir_angle_rad = kUpAngle,
                                      .cone_half_angle_rad = std::numbers::pi_v<float>,
                                      .gravity = gravity,
                                      .drag = kPresenceDrag,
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
                                   .spread_x = kStreamSpreadX,
                                   .spread_y = kStreamSpreadY,
                                   .speed = sig.speed,
                                   .size = kStreamSize,
                                   .life_sec = kStreamLifeSec,
                                   .emissive = sig.emissive,
                                   .color_rgb = sig.pigment.start_rgb,
                                   .end_color_rgb = sig.pigment.end_rgb,
                                   .alpha_scale = kStreamAlpha,
                                   .gravity = sig.gravity,
                                   .drag = sig.drag,
                               });
    if (spell_active)
    {
        const StreamAccentTuning& accent =
            (retail_element_mask == 0U) ? kBeamAccentTuning : kElementalAccentTuning;
        motif.emit_secondary = true;
        motif.secondary = {
            .kind = sig.accent_kind,
            .layer = ParticleLayer::EffectFront,
            .count = static_cast<std::size_t>(std::max(1, level)),
            .origin_x = anchor.norm_x,
            .origin_y = anchor.norm_y,
            .spread_x = accent.spread_x,
            .spread_y = accent.spread_y,
            .speed = kAccentSpeed,
            .size = accent.size,
            .life_sec = accent.life_sec,
            .emissive = kAccentEmissive,
            .color_rgb = sig.pigment.start_rgb,
            .end_color_rgb = sig.pigment.end_rgb,
            .alpha_scale = accent.alpha_scale,
            .gravity = kAccentGravity,
            .drag = kAccentDrag,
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
                                      .alpha_scale = kPresenceAlpha,
                                      .gravity = kPresenceGravity,
                                      .drag = kPresenceDrag,
                                  });
}

VisualDispatchResult DispatchVisualMotif(const VisualMotifDesc& motif,
                                         VisualDispatchGates gates) noexcept
{
    const VisualFxPolicy policy = ResolveActiveVisualFxPolicy();
    if (policy.vanilla_disabled || !motif.anchor.in_view)
    {
        return {};
    }
    VisualDispatchResult res{};
    if (gates.allow_particles)
    {
        res.emitted_particles += EmitMotifPrimaryAndSecondary(motif);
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
    if (gates.allow_waves && motif.trigger_wave && motif.wave.intensity > kMinPulseIntensity)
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
        if (ResolveActiveVisualFxPolicy().vanilla_disabled)
        {
            return {};
        }
        VisualDispatchResult res{};
        res.emitted_particles += EmitMotifPrimaryAndSecondary(motif);
        return res;
    }
    return DispatchVisualMotif(motif, VisualDispatchGates{
                                          .allow_particles = true,
                                          .allow_impulses = true,
                                          .allow_waves = true,
                                      });
}

} // namespace platform::gfx
