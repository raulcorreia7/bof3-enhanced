#pragma once

#include "engine/scaling/config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

namespace scaling
{
[[nodiscard]] inline double EvalEffectiveGrowthLevel(double lvl) noexcept
{
    return DefaultScalingConfig().EffectiveGrowthLevel(lvl);
}

[[nodiscard]] std::int64_t SafeScale(std::int64_t value, double factor, std::int64_t min_floor,
                                     std::int64_t max_ceiling) noexcept;
[[nodiscard]] double EvalLevelRatio(int target_level, int base_level, double exponent,
                                    const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] constexpr double EvalHyperbolicCap(double raw, double max_cap, double half_k) noexcept
{
    return (raw <= 0.0 || max_cap <= 0.0 || half_k <= 0.0) ? 0.0 : max_cap * (raw / (raw + half_k));
}

[[nodiscard]] double EvalHyperbolicBonus(double stat, double max_bonus_pct, double half_k,
                                         std::int32_t slider_pct = kPercent) noexcept;
[[nodiscard]] std::int64_t EvalOpposedRatio(double atk, double def, std::int32_t slider_pct,
                                            std::int64_t min_pct, std::int64_t max_pct) noexcept;

struct WorldTierProfile
{
    int tier = kWorldTierNeutral;
    int enemy_level_bias = 0;
    double hp_mult = 1.0;
    double ap_mult = 1.0;
    double core_mult = 1.0;
    double def_mult = 1.0;
    double agi_mult = 1.0;
    double ability_mult = 1.0;
    double exp_mult = 1.0;
    double zenny_mult = 1.0;
    int pack_delta = 0;
    int rate_bonus_pct = 0;
    double party_offense_mult = 1.0;
    double party_defense_mult = 1.0;
    double party_heal_mult = 1.0;
    std::int32_t party_growth_bonus_pct = 0;
    double party_buff_bonus_pct = 0.0;
    std::int32_t party_crit_bonus_pct = 0;
    double party_agi_mult = 1.0;
    double party_ap_cost_mult = 1.0;
};

[[nodiscard]] WorldTierProfile EvalWorldTierProfile(int raw_tier, int party_avg_level = 1,
                                                    int max_level = kMaxLevelRetail,
                                                    const ScalingConfig* config = nullptr) noexcept;
[[nodiscard]] double EvalEnemyReferenceStat(EnemyStatKind kind, int level,
                                            const ScalingConfig* config = nullptr) noexcept;
[[nodiscard]] double EvalEnemyStatLevelMult(std::int64_t value, EnemyStatKind kind, int base_level,
                                            int effective_level, EnemyEncounterTier eff_tier,
                                            const ScalingConfig* config = nullptr) noexcept;
[[nodiscard]] std::int64_t ScalePlayerLevelUpGain(std::int64_t gain, ScaleCurve curve,
                                                  int world_tier = kWorldTierNeutral,
                                                  const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] constexpr int
EffectivePartyEdgeForCurve(ScaleCurve curve, std::int32_t setting_pct,
                           const ScalingConfig* config = nullptr) noexcept
{
    if (setting_pct <= 0)
    {
        return 0;
    }
    if consteval
    {
        return (config != nullptr ? config->Curve(curve) : GetScaleCurveProfile(curve))
            .party_edge_pct;
    }
    return (config != nullptr ? *config : ActiveScalingConfig()).Curve(curve).party_edge_pct;
}

[[nodiscard]] int AreaPresetOffset(int mode, bool& matched) noexcept;
[[nodiscard]] int AreaPresetOffset(int mode) noexcept;
[[nodiscard]] int EvalWorldTierLevelBias(int raw_tier, int party_avg_level = 1) noexcept;
[[nodiscard]] int EvalDragonTrialTargetLevel(int base_level, int party_avg_level,
                                             int world_tier) noexcept;
// Outlier-safe party level aggregation for retail and modded party sizes (>= 1).
[[nodiscard]] int EvalEffectivePartyLevel(std::span<const int> member_levels) noexcept;

struct DifficultyScalingState
{
    int mode = kDifficultyModeOff;
    int world_tier = kWorldTierNeutral;
    int director = kDirectorOff;
    int monster_level_scaling = kAreaScalingOff;
    int monster_level_offset = kAreaScalingOffsetDefault;
    int monster_level_target = 0;

    [[nodiscard]] constexpr bool IsActive() const noexcept { return mode != kDifficultyModeOff; }

    [[nodiscard]] constexpr bool IsDragonTrial() const noexcept
    {
        return mode == kDifficultyModeDragonTrial;
    }

    [[nodiscard]] constexpr bool IsEnemyLevel() const noexcept
    {
        return mode == kDifficultyModeEnemyLevel;
    }
};

[[nodiscard]] DifficultyScalingState
NormalizeDifficultyScalingState(DifficultyScalingState s) noexcept;
[[nodiscard]] DifficultyScalingState TransitionDifficultyMode(DifficultyScalingState s,
                                                              int next_mode) noexcept;
[[nodiscard]] DifficultyScalingState TransitionDragonTrialTier(DifficultyScalingState s,
                                                               int tier) noexcept;
[[nodiscard]] DifficultyScalingState TransitionDragonTrialDirector(DifficultyScalingState s,
                                                                   int director) noexcept;
[[nodiscard]] DifficultyScalingState TransitionEnemyLevelPreset(DifficultyScalingState s,
                                                                int preset) noexcept;
[[nodiscard]] DifficultyScalingState TransitionEnemyLevelOffset(DifficultyScalingState s,
                                                                int offset) noexcept;
[[nodiscard]] DifficultyScalingState TransitionEnemyLevelTarget(DifficultyScalingState s,
                                                                int target) noexcept;
[[nodiscard]] int AreaScalingDelta(int scaling_mode, int level_offset, int level_target,
                                   int party_avg_level) noexcept;
[[nodiscard]] std::array<std::uint8_t, kEncounterSlotCount>
ApplySpawnChanceDelta(int delta) noexcept;
[[nodiscard]] std::array<std::uint8_t, kEncounterSlotCount>
ComputeEncounterSpawnChances(int scaling_mode, int level_offset, int level_target,
                             int party_avg_level, int world_tier = kWorldTierNeutral,
                             int enemy_pack_scaling = kEnemyPackOff) noexcept;
[[nodiscard]] int ComputeScalingReinforcementCount(int scaling_mode, int level_offset,
                                                   int level_target, int party_avg_level,
                                                   int world_tier = kWorldTierNeutral,
                                                   int enemy_pack_scaling = kEnemyPackOff) noexcept;
[[nodiscard]] int RollDynamicReinforcementCount(int scaling_mode, int level_offset,
                                                int level_target, int party_avg_level,
                                                int world_tier, int enemy_pack_scaling,
                                                std::uint64_t battle_seed) noexcept;
[[nodiscard]] int FieldRegenPresetPercent(int mode, bool& matched) noexcept;

[[nodiscard]] constexpr int FieldRegenModeForPercent(int percent) noexcept
{
    for (const ModeValue& entry : kFieldStepRegenPresets)
    {
        if (entry.value == percent)
        {
            return entry.mode;
        }
    }
    return kFieldStepRegenCustom;
}

[[nodiscard]] int EffectiveFieldRegenPercent(int mode, int custom_percent) noexcept;

// Overflow-safe pure scaling primitives.
[[nodiscard]] std::int64_t SoftCap(std::int64_t raw, std::int64_t soft_cap,
                                   std::int32_t post_cap_efficiency_pct = 50,
                                   std::int32_t full = kPercent) noexcept;
[[nodiscard]] std::int64_t MultiplyCapped(std::int64_t value, std::int64_t multiplier,
                                          std::int64_t ceiling) noexcept;
[[nodiscard]] std::int64_t ScalePercentRound(std::int64_t value, std::int64_t percent,
                                             std::int64_t ceiling) noexcept;
[[nodiscard]] std::int64_t ScalePercentRoundPositive(std::int64_t value, std::int64_t percent,
                                                     std::int64_t ceiling) noexcept;
[[nodiscard]] std::int32_t PartyEdgePercent(std::int32_t setting_pct) noexcept;
[[nodiscard]] std::int64_t ApplyPartyFactor(std::int64_t sym_val, std::int64_t factor) noexcept;
[[nodiscard]] std::int64_t ApplyPartyEdge(std::int64_t sym_pct, bool is_party,
                                          std::int32_t setting_pct) noexcept;
[[nodiscard]] std::int64_t ApplyPartyDrainEdge(std::int64_t sym_val, bool is_party,
                                               std::int32_t setting_pct) noexcept;

// C1-smooth bounded stat curve: SoftCap on Off/Classic, linear + log-tail on scaled curves.
[[nodiscard]] std::int64_t EvalEffectiveStat(std::int64_t raw, std::int64_t soft_cap,
                                             ScaleCurve curve,
                                             const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int32_t EvalComebackBonusPct(std::int64_t hp, std::int64_t max_hp, bool is_party,
                                                ScaleCurve curve,
                                                const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t EvalTrueHit2RN(std::int64_t pct) noexcept;
[[nodiscard]] std::int64_t EvalTrueHitAboveHalf(std::int64_t pct) noexcept;

enum class HitChanceMode : std::uint8_t
{
    PhysicalOnEnemy = 0,
    EvadeOnParty = 1,
    Revive = 2,
    StatusOrAbility = 3,
    StatChangeDelta = 4,
};

struct HitChanceRequest
{
    std::int64_t raw_accuracy = kPercent;
    std::int64_t atk_agi = 0;
    std::int64_t def_agi = 0;
    std::int64_t def_evasion = 0;
    std::int32_t atk_level = 0;
    std::int32_t def_level = 0;
    bool is_party_attacker = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    ScaleCurve curve = ScaleCurve::Balanced;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t EvalPhysicalHitChancePct(const HitChanceRequest& req) noexcept;

struct EvadeChanceRequest
{
    std::int64_t raw_evasion = 0;
    std::int64_t atk_agi = 0;
    std::int64_t def_agi = 0;
    std::int64_t atk_accuracy = kPercent;
    bool is_party_defender = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    ScaleCurve curve = ScaleCurve::Balanced;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t EvalPhysicalEvadeChancePct(const EvadeChanceRequest& req) noexcept;

struct ReviveHitRequest
{
    std::int64_t raw_hit_pct = kReviveClassicHitPct;
    bool is_party_target = true;
    bool modern_rng = false;
    bool lucky_rng = false;
    bool scaling_active = false;
    ScaleCurve curve = ScaleCurve::Balanced;
};

[[nodiscard]] constexpr std::int64_t EvalReviveHitChancePct(const ReviveHitRequest& req) noexcept
{
    if (req.is_party_target && (req.modern_rng || req.lucky_rng || req.scaling_active))
    {
        return kPercent;
    }
    return std::clamp<std::int64_t>(req.raw_hit_pct, 0, kPercent);
}

struct StatusHitRequest
{
    std::int64_t base_hit_pct = kPercent;
    std::int64_t atk_int = 0;
    std::int64_t def_int = 0;
    std::int64_t resistance_pct = kPercent;
    bool same_side_helpful = false;
    bool is_party_caster = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    ScaleCurve curve = ScaleCurve::Balanced;
    int world_tier = kWorldTierNeutral;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t EvalStatusAbilityHitChancePct(const StatusHitRequest& req) noexcept;

struct StatChangeScaleRequest
{
    std::int64_t delta = 0;
    std::int64_t atk_int = 0;
    std::int64_t def_int = 0;
    bool is_party_caster = false;
    bool is_boss_target = false;
    bool scaling_active = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    ScaleCurve curve = ScaleCurve::Balanced;
    int world_tier = kWorldTierNeutral;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t EvalStatChangeDelta(const StatChangeScaleRequest& req) noexcept;

[[nodiscard]] constexpr double EvalRationalMitigation(double stat, double k_scale) noexcept
{
    if (stat <= 0.0 || k_scale <= 0.0)
    {
        return 0.0;
    }
    return stat / (stat + k_scale);
}

[[nodiscard]] constexpr bool ShouldRouteToHealScaling(OutcomeKind outcome) noexcept
{
    return ScalingSystem::ShouldRouteToHeal(outcome);
}

[[nodiscard]] constexpr std::int32_t
ResolvePartyEdgePct(ScaleCurve curve, std::int32_t setting_pct, std::int32_t extra_edge_pct = 0,
                    std::int32_t comeback_pct = 0, const ScalingConfig* config = nullptr) noexcept
{
    if (setting_pct <= 0)
    {
        return 0;
    }
    const std::int32_t total = EffectivePartyEdgeForCurve(curve, setting_pct, config) +
                               std::max<std::int32_t>(0, extra_edge_pct) +
                               std::max<std::int32_t>(0, comeback_pct);
    return std::min(total, kPartyEdgeHardCapPct);
}

[[nodiscard]] constexpr std::int32_t
ResolvePartyEdgePct(const ScalingContext& ctx, std::int32_t setting_pct,
                    const ScalingConfig* config = nullptr) noexcept
{
    return ResolvePartyEdgePct(ctx.curve, setting_pct, ctx.extra_edge_pct, ctx.comeback_pct,
                               config);
}

[[nodiscard]] std::int64_t
EvalBoundedStatBonusDelta(std::int64_t raw_stat, std::int64_t soft_cap, double max_bonus_pct,
                          double half_k, std::int32_t setting_pct, ScaleCurve curve,
                          const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t
EvalBoundedStatBonusPct(std::int64_t raw_stat, std::int64_t soft_cap, double max_bonus_pct,
                        double half_k, std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                        std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                        const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t ScalePowerLaw(std::int64_t value, std::int64_t target_level,
                                         std::int64_t base_level, double exponent,
                                         std::int64_t floor_val, std::int64_t ceiling,
                                         const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t ApplyLearnRatePercent(std::int64_t denom, std::int32_t pct) noexcept;
[[nodiscard]] std::int64_t ApplyEscapeRatePercent(std::int64_t value, std::int32_t pct) noexcept;
[[nodiscard]] std::int64_t ApplyStealRatePercent(std::int64_t value, std::int32_t pct) noexcept;
[[nodiscard]] std::uint64_t StepFixedPointPool(std::uint64_t& acc, std::uint64_t step_fp,
                                               std::uint64_t scale, std::uint64_t current,
                                               std::uint64_t max_val, bool healing,
                                               std::uint64_t drain_floor) noexcept;

[[nodiscard]] constexpr double EnemyStatExponentForTier(EnemyStatKind kind,
                                                        EnemyEncounterTier tier) noexcept
{
    return DefaultScalingConfig().StatExponent(kind, tier);
}

[[nodiscard]] constexpr double
BossDragonTrialStatMult(int tier, bool is_boss, EnemyStatKind kind,
                        int boss_scaling_mode = kBossScalingTiered) noexcept
{
    return DefaultScalingConfig().BossDtStatMult(tier, is_boss, kind, boss_scaling_mode);
}

[[nodiscard]] constexpr std::int64_t EnemyStatCap(EnemyStatKind kind) noexcept
{
    if (kind == EnemyStatKind::Hp)
    {
        return kEnemyHpCap;
    }
    if (kind == EnemyStatKind::Ap)
    {
        return kEnemyApCap;
    }
    return kBattleStatCap;
}

[[nodiscard]] std::int64_t
ScaleEnemyAbilityPower(std::int64_t value, int base_level, int effective_level, int curve, int cap,
                       bool is_boss = false, EnemyEncounterTier tier = EnemyEncounterTier::Normal,
                       int boss_scaling_mode = kBossScalingTiered,
                       const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t EvalAbilityStatAxis(const CombatStatBlock& stats,
                                               AbilityStatAxis axis) noexcept;
[[nodiscard]] std::int64_t EvalCompositeStat(const CombatStatBlock& stats, AbilityStatAxis primary,
                                             AbilityStatAxis secondary) noexcept;

[[nodiscard]] std::int64_t EvalOpposedFactorPct(std::int64_t atk_stat, std::int64_t def_stat,
                                                std::int32_t scaling_pct, ScaleCurve curve,
                                                const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t EvalTriageUrgencyPct(std::int64_t hp, std::int64_t max_hp) noexcept;

[[nodiscard]] constexpr std::int64_t EvalEncounterDifficultyPct(int /*level_delta*/,
                                                                int extra_pack_count) noexcept
{
    if (extra_pack_count <= 0)
    {
        return kPercent;
    }
    const std::int64_t pack_bonus = std::min<std::int64_t>(
        kDifficultyMaxPct - kPercent,
        static_cast<std::int64_t>(extra_pack_count) * kDifficultyPackStepPct);
    return kPercent + pack_bonus;
}

[[nodiscard]] std::int64_t ScaleEquipRegen(std::int64_t value, std::int64_t max_hp,
                                           std::int32_t field_regen_pct,
                                           ScaleCurve curve = ScaleCurve::Balanced,
                                           int world_tier = kWorldTierNeutral,
                                           const ScalingConfig* config = nullptr) noexcept;

// 1. Enemy stats (HP/AP/Power/Defense/Agility/Intelligence).
struct EnemyStatScaleRequest
{
    std::int64_t value = 0;
    EnemyStatKind kind = EnemyStatKind::Hp;
    int base_level = 0;
    int effective_level = 0;
    int world_tier = kWorldTierNeutral;
    ScaleCurve curve = ScaleCurve::Off;
    bool at_sentinel = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    int enemy_type = -1;
    int encounter_id = -1;
    EnemyFamily family = EnemyFamily::None;
    const ScalingConfig* config = nullptr;
    EnemyScalingOverride enemy_override{};
};

[[nodiscard]] constexpr int ResolvePartyAvgLevelForWorldTier(int party_avg_level,
                                                             int effective_level) noexcept
{
    if (party_avg_level > 0)
    {
        return party_avg_level;
    }
    return effective_level > 0 ? effective_level : 1;
}

[[nodiscard]] std::int64_t ScaleEnemyStat(const EnemyStatScaleRequest& req) noexcept;

// 2. Ability damage & drains across all 15 semantic categories.
enum class AbilityScaleCategory : std::uint8_t
{
    PhysicalAttack,
    HybridPhysical,
    MagicAttack,
    Dragon,
    Breath,
    DrainHp,
    DrainAp,
    Heal,
    Revive,
    PercentHp,
    InstantDeath,
    Status,
    StatChange,
    Cleanse,
    Utility,
};

struct AbilityScaleRequest
{
    std::int64_t value = 0;
    AbilityScaleCategory category = AbilityScaleCategory::Utility;
    CombatStatBlock attacker{};
    CombatStatBlock defender{};
    AbilityStatAxis primary_axis = AbilityStatAxis::None;
    AbilityStatAxis secondary_axis = AbilityStatAxis::None;
    std::int32_t magic_int_scaling = 0;
    std::int32_t skill_pwr_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    ScaleCurve curve = ScaleCurve::Off;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    int enemy_type = -1;
    int encounter_id = -1;
    EnemyFamily family = EnemyFamily::None;
    const ScalingConfig* config = nullptr;
    EnemyScalingOverride enemy_override{};
};

[[nodiscard]] std::int64_t ScaleAbilityDamage(const AbilityScaleRequest& req) noexcept;

// 3. Healing & revive amounts (sign-preserving for Heal vs undead and negative pool deltas).
struct HealScaleRequest
{
    std::int64_t value = 0;
    std::int64_t caster_int = 0;
    std::int64_t target_hp = 0;
    std::int64_t target_max_hp = 0;
    std::int32_t healing_int_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    ScaleCurve curve = ScaleCurve::Off;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    bool allow_triage = true;
    int enemy_type = -1;
    int encounter_id = -1;
    EnemyFamily family = EnemyFamily::None;
    const ScalingConfig* config = nullptr;
    EnemyScalingOverride enemy_override{};
};

[[nodiscard]] std::int64_t ScaleHealAmount(const HealScaleRequest& req) noexcept;

// 4. Combat items (offensive attack items, HP healing items, AP restore items).
enum class ItemEffectKind : std::uint8_t
{
    Damage,
    HealHp,
    RestoreAp,
};

enum class ItemUseSource : std::uint8_t
{
    Consumable = 0,
    WeaponEffect = 1,
    ArmorEffect = 2,
    AccessoryEffect = 3,
};

struct ItemScaleRequest
{
    std::int64_t value = 0;
    ItemEffectKind kind = ItemEffectKind::Damage;
    ItemUseSource source = ItemUseSource::Consumable;
    std::int64_t user_int = 0;
    std::int64_t user_pwr = 0;
    std::int64_t defender_int = 0;
    std::int64_t target_hp = 0;
    std::int64_t target_max_pool = 0;
    std::int32_t magic_int_scaling = 0;
    std::int32_t healing_int_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    ScaleCurve curve = ScaleCurve::Off;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t ScaleItemEffect(const ItemScaleRequest& req) noexcept;

struct SpellCritRequest
{
    std::int32_t base_pct = 0;
    std::int64_t caster_int = 0;
    std::int64_t target_int = 0;
    std::int32_t caster_phys_crit = 0;
    bool is_party = false;
    ScaleCurve curve = ScaleCurve::Off;
    std::int32_t rng_bonus_pct = 0;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int32_t EvalSpellCritChancePct(const SpellCritRequest& req) noexcept;

struct PhysicalCritRequest
{
    std::int64_t raw_chance = 0;
    std::int64_t atk_agi = 0;
    std::int64_t def_agi = 0;
    std::int32_t crit_agi_scaling = 0;
    bool is_party = false;
    bool is_reprisal = false;
    ScaleCurve curve = ScaleCurve::Off;
    int world_tier = kWorldTierNeutral;
    std::int32_t rng_bonus_pct = 0;
    int party_avg_level = 1;
    int max_level = kMaxLevelRetail;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int32_t EvalPhysicalCritChancePct(const PhysicalCritRequest& req) noexcept;

[[nodiscard]] std::int64_t
ApplySpellCritDamage(std::int64_t damage, std::int64_t cap = kDamageCapUncapped,
                     std::int64_t crit_dmg_pct = kSpellCritDamagePercent) noexcept;

// 5. Regeneration & attrition (turn regen, field step regen, equipment regen).
enum class RegenKind : std::uint8_t
{
    Equipment,
    PoolStep,
};

struct RegenScaleRequest
{
    RegenKind kind = RegenKind::Equipment;
    std::int64_t value = 0;
    std::int64_t max_pool = 0;
    std::int32_t percent = 0;
    std::uint64_t current = 0U;
    std::uint64_t step_fp = 0U;
    std::uint64_t fp_scale = kFixedPointScale;
    bool healing = true;
    std::uint64_t drain_floor = 0U;
    std::uint64_t* accumulator = nullptr;
    ScaleCurve curve = ScaleCurve::Balanced;
    int world_tier = kWorldTierNeutral;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::int64_t ScaleRegenStep(const RegenScaleRequest& req) noexcept;

struct TurnRegenRequest
{
    std::int64_t raw_stat = 0;
    std::int32_t battle_regen_percent = 0;
    bool is_party = true;
    bool is_hp = true;
    bool healing = true;
    bool is_boss = false;
    bool is_peco = false;
    ScaleCurve curve = ScaleCurve::Off;
    int world_tier = kWorldTierNeutral;
    std::int64_t formation_mult_pct = kPercent;
    const ScalingConfig* config = nullptr;
};

[[nodiscard]] std::uint64_t EvalTurnRegenRateBp(const TurnRegenRequest& req) noexcept;
[[nodiscard]] std::int64_t EvalTurnRegenPerRound(std::int64_t max_val,
                                                 const TurnRegenRequest& req) noexcept;

// 6. Field hazards (floor/trap damage, softened slightly for party).
struct HazardScaleRequest
{
    std::int64_t value = 0;
    std::int64_t max_hp = 0;
    bool enemy_scaling_active = false;
    bool is_party = true;
    std::int32_t edge_setting_pct = 0;
};

[[nodiscard]] std::int64_t ScaleHazardDamage(const HazardScaleRequest& req) noexcept;

// 7. Rewards (enemy EXP/Zenny, party EXP share, Zenny payout, item count).
enum class RewardKind : std::uint8_t
{
    EnemyExp,
    EnemyZenny,
    ExpShare,
    ZennyPayout,
    ItemCount,
};

struct RewardScaleRequest
{
    RewardKind kind = RewardKind::ExpShare;
    std::int64_t value = 0;
    std::int32_t factor = kPercent;
    int base_level = 0;
    int effective_level = 0;
    int world_tier = kWorldTierNeutral;
    ScaleCurve curve = ScaleCurve::Off;
    std::int32_t extra_edge_pct = 0;
    std::int64_t ceiling = kSafeRewardCeiling;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    int enemy_type = -1;
    int encounter_id = -1;
    EnemyFamily family = EnemyFamily::None;
    const ScalingConfig* config = nullptr;
    EnemyScalingOverride enemy_override{};
};

[[nodiscard]] std::int64_t ScaleReward(const RewardScaleRequest& req) noexcept;

// 8. Economy prices (shop buy/sell, inn cost, AP cost, dragon AP cost).
enum class EconomyKind : std::uint8_t
{
    ShopBuy,
    ShopSell,
    InnCost,
    ApCost,
    DragonApCost,
};

struct EconomyScaleRequest
{
    EconomyKind kind = EconomyKind::ShopBuy;
    std::int64_t value = 0;
    std::int32_t percent = kPercent;
    std::int64_t ceiling = kSafeRewardCeiling;
    double curve_mult = 1.0;
};

[[nodiscard]] std::int64_t ScaleEconomyPrice(const EconomyScaleRequest& req) noexcept;

// 9. Adventure & minigame rates (casino payout, fairy build power, fishing bite chance, etc.).
enum class AdventureKind : std::uint8_t
{
    CasinoPayout,
    FairyBuildPower,
    FishingBiteChance,
    DropChance,
    StealChance,
    LearnChance,
    EscapeChance,
};

struct AdventureScaleRequest
{
    AdventureKind kind = AdventureKind::CasinoPayout;
    std::int64_t value = 0;
    std::int32_t factor = 1;
    std::int64_t ceiling = kSafeRewardCeiling;
};

[[nodiscard]] std::int64_t ScaleAdventureRate(const AdventureScaleRequest& req) noexcept;

[[nodiscard]] std::uint32_t EvalPostTableExp(int row_index, int vanilla_rows, std::uint64_t base,
                                             std::uint64_t step, std::uint64_t ceiling,
                                             ScaleCurve curve,
                                             const ScalingConfig* config = nullptr) noexcept;

// Composable probability and bad-luck protection (PRD / BLP) primitives.
[[nodiscard]] std::int32_t EvalPityThreshold(std::int32_t base_chance, std::int32_t ceiling,
                                             std::int32_t misses, std::int32_t step,
                                             std::int32_t max_misses) noexcept;
[[nodiscard]] std::int64_t EvalLearnDenomSchedule(std::int64_t denom, int attempts,
                                                  int guarantee_attempts, std::int64_t start,
                                                  int max_shift) noexcept;
[[nodiscard]] std::int64_t EvalLearnDenomSmooth(std::int64_t denom, int attempts) noexcept;
[[nodiscard]] std::int64_t EvalLearnDenomPity(std::int64_t denom, int attempts) noexcept;
[[nodiscard]] std::int64_t EvalLearnDenomFast(std::int64_t denom, int attempts) noexcept;

// Exact x2 fixed-point octave-bracket harmonic Bresenham cadence across g_RouteSpeedScale[1..5].
[[nodiscard]] int SelectHarmonicSpeedIndex(int base_idx, int speed_pct, int& accum, int min_idx = 1,
                                           int max_idx = 5) noexcept;

[[nodiscard]] std::int64_t ComposeScaleMultipliers(std::int64_t base, std::int64_t mult_pct_a,
                                                   std::int64_t mult_pct_b,
                                                   std::int64_t cap = kDamageCapUncapped) noexcept;

[[nodiscard]] constexpr std::int64_t EvalRetailDamageVariance(std::int64_t damage,
                                                              std::uint32_t roll_index) noexcept
{
    const std::int64_t factor =
        kRetailDamageVariance[static_cast<std::size_t>(roll_index) & kRetailDamageVarianceMask];
    return (damage * factor) / kPercent;
}

[[nodiscard]] std::int64_t
EvalRetailPhysicalDamage(std::int64_t attacker_pwr, std::int64_t defender_def,
                         std::uint32_t roll_index = kRetailNeutralVarianceIndex,
                         int element_mod_pct = kPercent, bool low_bit_bonus = false) noexcept;

[[nodiscard]] std::int64_t
EvalRetailMagicDamage(std::int64_t base_value, std::int64_t attacker_int, std::int64_t defender_int,
                      std::uint32_t roll_index = kRetailNeutralVarianceIndex,
                      int element_mod_pct = kPercent) noexcept;

[[nodiscard]] std::int32_t EvalFormationBonusDelta(int formation, int slot, FormationBonusKind kind,
                                                   std::int32_t syn) noexcept;

[[nodiscard]] std::int64_t
EvalFormationCurveBonusPct(int formation, int slot, bool is_party, FormationBonusKind kind,
                           ScaleCurve curve, const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t
ScaleElementResistanceRate(std::int64_t rate, std::uint16_t element_mask, bool is_party_target,
                           bool is_boss_target, ScaleCurve curve,
                           const ScalingConfig* config = nullptr) noexcept;

[[nodiscard]] std::int64_t
EvalElementalPropertyScalePct(std::int64_t element_dmg_mod, bool is_party_attacker,
                              bool is_undead_target, bool is_dragon_action, ScaleCurve curve,
                              const ScalingConfig* config = nullptr) noexcept;

} // namespace scaling
