#include "runtime/scaling_math.h"

#include "api/runtime/scaling_constants.h"
#include "api/runtime/scaling_system.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace runtime::detail
{
namespace
{
constexpr std::int64_t kStatCapDivisor = 4;
constexpr double kConsumableFloor = 0.25;

[[nodiscard]] constexpr double EvalPercentMult(std::int64_t pct) noexcept
{
    return static_cast<double>(pct) / static_cast<double>(kPercent);
}

[[nodiscard]] bool HasLevelChanged(bool skip_level, int base_level, int effective_level) noexcept
{
    return !skip_level && base_level > 0 && effective_level > 0 && effective_level != base_level;
}

[[nodiscard]] bool IsBossScaledTarget(bool is_boss, EnemyEncounterTier eff_tier,
                                      EnemyEncounterTier raw_tier) noexcept
{
    return IsBossEncounterTier(eff_tier) ||
           (is_boss && raw_tier != EnemyEncounterTier::ScriptedEvent);
}

[[nodiscard]] double EnemyCurveStatMult(const ScaleCurveProfile& profile,
                                        EnemyStatKind kind) noexcept
{
    if (kind == EnemyStatKind::Hp)
    {
        return profile.enemy_stat_mult * profile.enemy_hp_mult;
    }
    if (kind == EnemyStatKind::Defense)
    {
        return (1.0 + (kDefenseMultDamp * (profile.enemy_stat_mult - 1.0))) *
               profile.enemy_def_mult;
    }
    return profile.enemy_stat_mult;
}

[[nodiscard]] bool WantsBossPressure(bool is_boss, bool level_changed, int world_tier,
                                     EnemyStatKind kind) noexcept
{
    return is_boss && (level_changed || world_tier > kWorldTierNeutral) &&
           (kind == EnemyStatKind::Hp || kind == EnemyStatKind::Power ||
            kind == EnemyStatKind::Intelligence);
}

[[nodiscard]] double EvalDragonTrialProgression(int tier, int party_avg_level,
                                                int max_level) noexcept
{
    if (tier <= kWorldTierNeutral || party_avg_level <= kMaxLevelRetail ||
        max_level <= kMaxLevelRetail)
    {
        return 1.0;
    }
    const double t_frac =
        static_cast<double>(std::min(tier, kWorldTierMax)) / static_cast<double>(kWorldTierMax);
    const auto over = static_cast<double>(party_avg_level - kMaxLevelRetail);
    return 1.0 + (kPostGameLogCoeff * std::log(1.0 + (over / kPostGameLogKnee)) * t_frac);
}

[[nodiscard]] double WorldTierEnemyMult(int world_tier, int party_avg_level, int effective_level,
                                        int max_level, bool is_boss, int boss_scaling_mode,
                                        EnemyStatKind kind, bool for_ability = false) noexcept
{
    if (world_tier == kWorldTierNeutral)
    {
        return 1.0;
    }
    const WorldTierProfile p = EvalWorldTierProfile(
        world_tier, ResolvePartyAvgLevelForWorldTier(party_avg_level, effective_level), max_level);
    if (for_ability)
    {
        return p.ability_mult;
    }
    double base = p.core_mult;
    switch (kind)
    {
    case EnemyStatKind::Hp:
        base = p.hp_mult;
        break;
    case EnemyStatKind::Ap:
        base = p.ap_mult;
        break;
    case EnemyStatKind::Defense:
        base = p.def_mult;
        break;
    case EnemyStatKind::Agility:
        base = p.agi_mult;
        break;
    case EnemyStatKind::Power:
    case EnemyStatKind::Intelligence:
    default:
        break;
    }
    return base * BossDragonTrialStatMult(world_tier, is_boss, kind, boss_scaling_mode);
}

[[nodiscard]] std::int64_t EvalPhysicalDefenderStat(const CombatStatBlock& def) noexcept
{
    return def.defense <= 0 ? 0 : (def.defense + (def.agility / kBreathDefAgiOrLvlWeight));
}

[[nodiscard]] std::int64_t EvalBreathDefenderStat(const CombatStatBlock& def) noexcept
{
    if (def.max_hp <= 0 && def.level <= 0)
    {
        return 0;
    }
    return (def.max_hp / 2) + (def.level * kBreathDefAgiOrLvlWeight);
}

[[nodiscard]] double EvalEnemyAbilityLevelMult(int base_level, int effective_level, bool is_boss,
                                               EnemyEncounterTier tier,
                                               int boss_scaling_mode) noexcept
{
    if (base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return 1.0;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(tier, is_boss, boss_scaling_mode, skip_level);
    return skip_level ? 1.0
                      : EvalLevelRatio(effective_level, base_level,
                                       GetEnemyTierExponents(eff_tier).ability);
}

[[nodiscard]] double EvalAbilityOpposedMult(std::int64_t atk_stat, std::int64_t def_stat,
                                            std::int32_t scaling_pct, ScaleCurve curve,
                                            std::int64_t max_upward_pct = 0) noexcept
{
    std::int64_t pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    if (max_upward_pct > 0)
    {
        pct = std::min(pct, max_upward_pct);
    }
    return EvalPercentMult(pct);
}

[[nodiscard]] double EvalPartyAbilityStatMult(const AbilityScaleRequest& req, std::int64_t atk_stat,
                                              std::int64_t soft_cap, double cap_pct, double half_k,
                                              std::int32_t pct) noexcept
{
    return EvalPercentMult(EvalBoundedStatBonusPct(atk_stat, soft_cap, cap_pct, half_k, pct, true,
                                                   req.curve, req.extra_edge_pct,
                                                   req.comeback_pct));
}

struct AbilityPlanRatios
{
    double stat_mult = 1.0;
    double opposed_mult = 1.0;
};

[[nodiscard]] AbilityPlanRatios EvalPartyPhysRatios(const AbilityScaleRequest& req,
                                                    const ScaleCurveProfile& profile) noexcept
{
    const std::int64_t atk =
        req.category == AbilityScaleCategory::PhysicalAttack
            ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
            : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
    return {
        .stat_mult = EvalPartyAbilityStatMult(req, atk, kSkillStatSoftCap, profile.skill_cap_pct,
                                              kSkillPwrHalfK, req.skill_pwr_scaling),
        .opposed_mult = EvalAbilityOpposedMult(atk, EvalPhysicalDefenderStat(req.defender),
                                               req.skill_pwr_scaling, req.curve),
    };
}

[[nodiscard]] AbilityPlanRatios EvalPartyBreathRatios(const AbilityScaleRequest& req,
                                                      const ScaleCurveProfile& profile) noexcept
{
    const std::int32_t setting =
        req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
    double stat_mult = 1.0;
    if (req.attacker.max_hp > 0 && setting != 0)
    {
        stat_mult = EvalPartyAbilityStatMult(req, req.attacker.max_hp, kBreathHpSoftCap,
                                             profile.breath_cap_pct, kBreathHpHalfK, setting);
    }
    return {
        .stat_mult = stat_mult,
        .opposed_mult = EvalAbilityOpposedMult(
            req.attacker.max_hp, EvalBreathDefenderStat(req.defender), setting, req.curve),
    };
}

[[nodiscard]] AbilityPlanRatios EvalPartyDrainHpRatios(const AbilityScaleRequest& req,
                                                       const ScaleCurveProfile& profile) noexcept
{
    const bool phys = req.primary_axis == AbilityStatAxis::Power;
    const std::int64_t atk = phys ? req.attacker.power : req.attacker.intelligence;
    const std::int64_t def =
        phys ? EvalPhysicalDefenderStat(req.defender) : req.defender.intelligence;
    const std::int32_t pct = phys ? req.skill_pwr_scaling : req.magic_int_scaling;
    return {
        .stat_mult = EvalPartyAbilityStatMult(req, atk, phys ? kSkillStatSoftCap : kMagicIntSoftCap,
                                              phys ? profile.skill_cap_pct : profile.magic_cap_pct,
                                              phys ? kSkillPwrHalfK : kMagicIntHalfK, pct),
        .opposed_mult = EvalAbilityOpposedMult(atk, def, pct, req.curve),
    };
}

[[nodiscard]] ScalingPlan BuildPartyAbilityPlan(const AbilityScaleRequest& req,
                                                ScalingPlan plan) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    AbilityPlanRatios ratios{};
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
        ratios.stat_mult =
            EvalPartyAbilityStatMult(req, req.attacker.intelligence, kMagicIntSoftCap,
                                     profile.magic_cap_pct, kMagicIntHalfK, req.magic_int_scaling);
        ratios.opposed_mult = EvalAbilityOpposedMult(
            req.attacker.intelligence, req.defender.intelligence, req.magic_int_scaling, req.curve);
        break;
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
        ratios = EvalPartyPhysRatios(req, profile);
        break;
    case AbilityScaleCategory::Breath:
        ratios = EvalPartyBreathRatios(req, profile);
        break;
    case AbilityScaleCategory::DrainHp:
        ratios = EvalPartyDrainHpRatios(req, profile);
        break;
    case AbilityScaleCategory::DrainAp:
        ratios.stat_mult = EvalPartyAbilityStatMult(
            req, req.attacker.intelligence, kMagicIntSoftCap,
            profile.magic_cap_pct * kDrainApCapScale, kMagicIntHalfK, req.magic_int_scaling);
        ratios.opposed_mult = EvalAbilityOpposedMult(
            req.attacker.intelligence, req.defender.intelligence, req.magic_int_scaling, req.curve);
        break;
    case AbilityScaleCategory::PercentHp:
        if (req.curve != ScaleCurve::Off &&
            (req.magic_int_scaling != 0 || req.skill_pwr_scaling != 0))
        {
            ratios.stat_mult = EvalPercentMult(kPercent + profile.percent_hp_bonus_pct);
        }
        break;
    default:
        break;
    }
    if (req.world_tier > kWorldTierNeutral)
    {
        const WorldTierProfile wt = EvalWorldTierProfile(
            req.world_tier, ResolvePartyAvgLevelForWorldTier(req.party_avg_level, 1),
            req.max_level);
        ratios.stat_mult *= wt.party_offense_mult;
    }
    if (ratios.stat_mult != 1.0)
    {
        plan = plan.WithStatAxis(ratios.stat_mult);
    }
    if (ratios.opposed_mult != 1.0)
    {
        plan = plan.WithCurveEdge(ratios.opposed_mult);
    }
    return plan;
}

[[nodiscard]] ScalingPlan BuildEnemyAbilityPlan(const AbilityScaleRequest& req,
                                                ScalingPlan plan) noexcept
{
    double ratio = 1.0;
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
    case AbilityScaleCategory::DrainAp:
    {
        const double lvl_mult =
            EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                      req.tier, req.boss_scaling_mode);
        const double wt_mult =
            WorldTierEnemyMult(req.world_tier, req.party_avg_level, req.enemy_effective_level,
                               req.max_level, req.is_boss || IsBossEncounterTier(req.tier),
                               req.boss_scaling_mode, EnemyStatKind::Power, true);
        ratio = lvl_mult * wt_mult *
                EvalAbilityOpposedMult(req.attacker.intelligence, req.defender.intelligence,
                                       req.magic_int_scaling, req.curve, kEnemyMagicOpposedMaxPct);
        break;
    }
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
    {
        const std::int64_t atk =
            req.category == AbilityScaleCategory::PhysicalAttack
                ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
                : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
        ratio =
            EvalAbilityOpposedMult(atk, EvalPhysicalDefenderStat(req.defender),
                                   req.skill_pwr_scaling, req.curve, kEnemyPhysicalOpposedMaxPct);
        break;
    }
    case AbilityScaleCategory::Breath:
    {
        const std::int32_t setting =
            req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
        ratio = EvalAbilityOpposedMult(req.attacker.max_hp, EvalBreathDefenderStat(req.defender),
                                       setting, req.curve, kEnemyMagicOpposedMaxPct);
        break;
    }
    case AbilityScaleCategory::DrainHp:
    default:
        break;
    }
    if (req.world_tier > kWorldTierNeutral)
    {
        const WorldTierProfile wt = EvalWorldTierProfile(
            req.world_tier,
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.enemy_effective_level),
            req.max_level);
        if (wt.party_defense_mult > 0.0)
        {
            ratio /= wt.party_defense_mult;
        }
    }
    return ratio != 1.0 ? plan.WithStatAxis(ratio) : plan;
}

[[nodiscard]] constexpr bool IsEquipmentItemSource(ItemUseSource source) noexcept
{
    return source == ItemUseSource::WeaponEffect || source == ItemUseSource::ArmorEffect ||
           source == ItemUseSource::AccessoryEffect;
}

[[nodiscard]] double EvalConsumablePoolMult(const ItemScaleRequest& req,
                                            const ScaleCurveProfile& profile) noexcept
{
    const std::int64_t ref_pool =
        req.kind == ItemEffectKind::RestoreAp ? kRetailPoolRefAp : kRetailPoolRefHp;
    double mult = 1.0;
    if (ref_pool > 0 && req.target_max_pool > ref_pool)
    {
        mult *= std::sqrt(static_cast<double>(req.target_max_pool) / static_cast<double>(ref_pool));
    }
    if (req.healing_int_scaling != 0)
    {
        mult *= EvalPercentMult(EvalBoundedStatBonusPct(
            req.user_int, kHealIntSoftCap, profile.heal_cap_pct,
            kHealIntHalfK * kConsumableIntScaleFactor, req.healing_int_scaling, false, req.curve));
    }
    return mult;
}

[[nodiscard]] ScalingPlan BuildConsumableItemPlan(const ItemScaleRequest& req,
                                                  ScalingPlan plan) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double combined_delta = EvalConsumablePoolMult(req, profile) - 1.0;
    const double wt_heal = EvalWorldTierProfile(req.world_tier).party_heal_mult;
    if (!req.is_party || req.healing_int_scaling == 0)
    {
        const double non_party_mult = std::max(kConsumableFloor, 1.0 + combined_delta);
        if (non_party_mult != 1.0)
        {
            plan = plan.WithStatAxis(non_party_mult);
        }
        if (req.is_party && wt_heal != 1.0)
        {
            plan = plan.WithCurveEdge(wt_heal);
        }
        return plan;
    }
    const double src_mult =
        IsEquipmentItemSource(req.source) ? profile.weapon_effect_mult : profile.item_effect_mult;
    const std::int32_t edge = ResolvePartyEdgePct(req.curve, req.healing_int_scaling,
                                                  req.extra_edge_pct, req.comeback_pct);
    const double edge_frac = edge > 0 ? EvalPercentMult(edge) : 0.0;
    const double stat_mult =
        std::max(kConsumableFloor, 1.0 + combined_delta + edge_frac + (src_mult - 1.0));
    plan = wt_heal != 1.0 ? plan.WithCurveEdge(wt_heal) : plan;
    if (req.kind == ItemEffectKind::HealHp)
    {
        const double triage_mult =
            EvalPercentMult(EvalTriageUrgencyPct(req.target_hp, req.target_max_pool));
        plan = triage_mult != 1.0 ? plan.WithTriage(triage_mult) : plan;
    }
    return stat_mult != 1.0 ? plan.WithStatAxis(stat_mult) : plan;
}

[[nodiscard]] OutcomeKind ResolveItemOutcomeKind(const ItemScaleRequest& req,
                                                 bool absorbed_element) noexcept
{
    if (absorbed_element)
    {
        return OutcomeKind::AbsorbedElement;
    }
    if (req.kind == ItemEffectKind::HealHp)
    {
        return OutcomeKind::Heal;
    }
    if (req.kind == ItemEffectKind::RestoreAp)
    {
        return OutcomeKind::RestoreAp;
    }
    return OutcomeKind::Damage;
}

[[nodiscard]] std::int64_t ResolveRewardCeiling(const RewardScaleRequest& req) noexcept
{
    if (req.kind == RewardKind::EnemyExp)
    {
        return kEnemyExpCap;
    }
    if (req.kind == RewardKind::EnemyZenny)
    {
        return kEnemyZennyCap;
    }
    return req.ceiling;
}

[[nodiscard]] ScalingPlan BuildEnemyHealPlan(const HealScaleRequest& req, ScalingPlan plan) noexcept
{
    const double lvl_mult =
        EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                  req.tier, req.boss_scaling_mode);
    const double wt_mult =
        WorldTierEnemyMult(req.world_tier, req.party_avg_level, req.enemy_effective_level,
                           req.max_level, req.is_boss || IsBossEncounterTier(req.tier),
                           req.boss_scaling_mode, EnemyStatKind::Power, true);
    const double ratio = lvl_mult * wt_mult;
    return ratio != 1.0 ? plan.WithStatAxis(ratio) : plan;
}

[[nodiscard]] ScalingPlan BuildPartyHealPlan(const HealScaleRequest& req, bool restore_ap,
                                             ScalingPlan plan) noexcept
{
    if (req.healing_int_scaling == 0 && req.world_tier <= kWorldTierNeutral)
    {
        return plan;
    }
    const double bonus_mult =
        req.healing_int_scaling != 0
            ? EvalPercentMult(EvalBoundedStatBonusPct(
                  req.caster_int, kHealIntSoftCap, GetScaleCurveProfile(req.curve).heal_cap_pct,
                  kHealIntHalfK, req.healing_int_scaling, true, req.curve, req.extra_edge_pct,
                  req.comeback_pct))
            : 1.0;
    const double wt_heal =
        EvalWorldTierProfile(req.world_tier, req.party_avg_level).party_heal_mult;
    plan = bonus_mult != 1.0 ? plan.WithStatAxis(bonus_mult) : plan;
    plan = wt_heal != 1.0 ? plan.WithCurveEdge(wt_heal) : plan;
    if (req.value > 0 && !restore_ap && req.allow_triage && req.healing_int_scaling != 0)
    {
        const double triage_mult =
            EvalPercentMult(EvalTriageUrgencyPct(req.target_hp, req.target_max_hp));
        plan = triage_mult != 1.0 ? plan.WithTriage(triage_mult) : plan;
    }
    return plan;
}

[[nodiscard]] ScalingPlan BuildDamageItemPlan(const ItemScaleRequest& req,
                                              ScalingPlan plan) noexcept
{
    if (req.value < 0)
    {
        return plan;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double src_mult =
        IsEquipmentItemSource(req.source) ? profile.weapon_effect_mult : profile.item_effect_mult;
    const std::int64_t atk_stat = req.source == ItemUseSource::WeaponEffect
                                      ? std::max(req.user_int, req.user_pwr / 2)
                                      : req.user_int;
    double stat_mult = EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level,
                                                 req.is_boss, req.tier, req.boss_scaling_mode);
    if (req.magic_int_scaling != 0)
    {
        stat_mult *= EvalPercentMult(EvalBoundedStatBonusPct(
            atk_stat, kMagicIntSoftCap, profile.magic_cap_pct, kMagicIntHalfK,
            req.magic_int_scaling, req.is_party, req.curve, req.extra_edge_pct, req.comeback_pct));
        if (req.is_party)
        {
            stat_mult *= src_mult;
        }
    }
    if (req.world_tier > kWorldTierNeutral)
    {
        const WorldTierProfile wt = EvalWorldTierProfile(
            req.world_tier,
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.enemy_effective_level),
            req.max_level);
        stat_mult *= req.is_party ? wt.party_offense_mult
                                  : (wt.ability_mult / std::max(0.1, wt.party_defense_mult));
    }
    const double opposed_mult =
        EvalAbilityOpposedMult(atk_stat, req.defender_int, req.magic_int_scaling, req.curve);
    plan = stat_mult != 1.0 ? plan.WithStatAxis(stat_mult) : plan;
    return opposed_mult != 1.0 ? plan.WithCurveEdge(opposed_mult) : plan;
}

[[nodiscard]] double EvalEnemyRewardBaseMult(const RewardScaleRequest& req, bool is_exp,
                                             bool level_changed) noexcept
{
    double base_mult = GetScaleCurveProfile(req.curve).enemy_reward_mult;
    if (level_changed)
    {
        base_mult *= EvalLevelRatio(req.effective_level, req.base_level,
                                    is_exp ? kEnemyExpExponent : kEnemyZennyExponent);
        if (req.effective_level > req.base_level)
        {
            const std::int32_t reward_edge =
                std::min(kPartyEdgeMaxPct + std::max<std::int32_t>(0, req.extra_edge_pct),
                         kPartyEdgeHardCapPct);
            base_mult *= EvalPercentMult(kPercent + reward_edge);
        }
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        const WorldTierProfile p = EvalWorldTierProfile(
            req.world_tier,
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level),
            req.max_level);
        base_mult *= is_exp ? p.exp_mult : p.zenny_mult;
    }
    return base_mult;
}

[[nodiscard]] ScalingPlan BuildEnemyRewardPlan(const RewardScaleRequest& req,
                                               ScalingPlan plan) noexcept
{
    if (req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return plan;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_exp = req.kind == RewardKind::EnemyExp;
    const bool is_boss = IsBossScaledTarget(req.is_boss, eff_tier, req.tier);
    const bool level_changed = HasLevelChanged(skip_level, req.base_level, req.effective_level);
    if (!level_changed && req.world_tier == kWorldTierNeutral)
    {
        return plan;
    }
    const double base_mult = EvalEnemyRewardBaseMult(req, is_exp, level_changed);
    plan = base_mult != 1.0 ? plan.WithBaseTier(base_mult) : plan;
    const bool apply_boss_bonus = is_boss && req.boss_scaling_mode == kBossScalingTiered &&
                                  (level_changed || req.world_tier > kWorldTierNeutral);
    return apply_boss_bonus
               ? plan.WithDifficultyBonus(EvalPercentMult(kPercent + kBossRewardBonusPct))
               : plan;
}
} // namespace

// 1. SafeScale: single overflow/NaN/Inf-safe multiply-round-clamp primitive.
std::int64_t SafeScale(std::int64_t value, double factor, std::int64_t min_floor,
                       std::int64_t max_ceiling) noexcept
{
    if (value <= 0)
    {
        return value;
    }
    if (std::isnan(factor) || factor <= 0.0)
    {
        return std::clamp<std::int64_t>(0, min_floor, max_ceiling);
    }
    if (!std::isfinite(factor))
    {
        return max_ceiling;
    }
    const double scaled = static_cast<double>(value) * factor;
    if (!std::isfinite(scaled) || scaled >= static_cast<double>(max_ceiling))
    {
        return max_ceiling;
    }
    if (scaled <= static_cast<double>(min_floor))
    {
        return min_floor;
    }
    return std::clamp<std::int64_t>(static_cast<std::int64_t>(std::llround(scaled)), min_floor,
                                    max_ceiling);
}

// 2. EvalLevelRatio: single compressed level-scaling ratio primitive.
double EvalLevelRatio(int target_level, int base_level, double exponent) noexcept
{
    if (target_level <= 0 || base_level <= 0 || target_level == base_level)
    {
        return 1.0;
    }
    const double ratio = EvalEffectiveGrowthLevel(static_cast<double>(target_level)) /
                         EvalEffectiveGrowthLevel(static_cast<double>(base_level));
    const double factor = std::pow(ratio, exponent);
    return (std::isfinite(factor) && factor > 0.0) ? factor : 1.0;
}

// 3. EvalHyperbolicBonus: single smooth bounded S / (S + K) bonus primitive.
double EvalHyperbolicBonus(double stat, double max_bonus_pct, double half_k,
                           std::int32_t slider_pct) noexcept
{
    if (stat <= 0.0 || max_bonus_pct <= 0.0 || half_k <= 0.0 || slider_pct == 0 ||
        !std::isfinite(stat))
    {
        return 0.0;
    }
    const double mag =
        std::min(std::abs(static_cast<double>(slider_pct)) / static_cast<double>(kPercent),
                 kMaxSettingFactorForHyperbolic);
    return EvalHyperbolicCap(stat, max_bonus_pct, half_k) * mag;
}

// 4. EvalOpposedRatio: single symmetric anchored ((atk + A) / (def + A))^w primitive.
std::int64_t EvalOpposedRatio(double atk, double def, std::int32_t slider_pct, std::int64_t min_pct,
                              std::int64_t max_pct) noexcept
{
    if (slider_pct == 0 || atk <= 0.0 || def <= 0.0 || !std::isfinite(atk) || !std::isfinite(def))
    {
        return kPercent;
    }
    const auto anchor = static_cast<double>(kOpposedAnchor);
    const double ratio = (atk + anchor) / (def + anchor);
    const double mag =
        std::min(1.0, std::abs(static_cast<double>(slider_pct)) / kOpposedStrengthDivisor);
    const double weighted = std::pow(ratio, slider_pct > 0 ? mag : -mag);
    if (!std::isfinite(weighted) || weighted <= 0.0)
    {
        return kPercent;
    }
    return ScalingSystem::ClampResult(std::llround(weighted * static_cast<double>(kPercent)),
                                      min_pct, max_pct);
}

// 5. EvalWorldTierProfile: single closed-form base^t struct governing both enemies and party.
WorldTierProfile EvalWorldTierProfile(int raw_tier, int party_avg_level, int max_level) noexcept
{
    const int t = std::clamp(raw_tier, kWorldTierMin, kWorldTierMax);
    if (t == kWorldTierNeutral)
    {
        return WorldTierProfile{};
    }
    const auto e = static_cast<double>(t);
    const double pressure = EvalDragonTrialProgression(t, party_avg_level, max_level);
    const double sqrt_pressure = std::sqrt(pressure);
    const auto growth_bonus = static_cast<std::int32_t>(std::llround(
        (std::pow(kWorldTierPartyGrowthBase, e) - 1.0) * static_cast<double>(kPercent)));
    const auto crit_bonus =
        static_cast<std::int32_t>(std::llround(kWorldTierPartyCritPctPerTier * e));
    return WorldTierProfile{
        .tier = t,
        .enemy_level_bias = EvalWorldTierLevelBias(t, party_avg_level),
        .hp_mult = std::pow(kWorldTierPosHpBase, e) * pressure,
        .ap_mult = std::pow(kWorldTierPosApBase, e) * sqrt_pressure,
        .core_mult = std::pow(kWorldTierPosCoreBase, e) * sqrt_pressure,
        .def_mult = std::pow(kWorldTierPosDefBase, e),
        .agi_mult = std::pow(kWorldTierPosAgiBase, e),
        .ability_mult = std::pow(kWorldTierPosAbilityBase, e) * sqrt_pressure,
        .exp_mult = std::pow(kWorldTierPosExpBase, e),
        .zenny_mult = std::pow(kWorldTierPosZennyBase, e),
        .pack_delta = t / kWorldTierPosPackDivisor,
        .rate_bonus_pct = t * kWorldTierPosRateBonusPerTier,
        .party_offense_mult = std::pow(kWorldTierPartyOffenseBase, e),
        .party_defense_mult = std::pow(kWorldTierPartyDefenseBase, e),
        .party_heal_mult = std::pow(kWorldTierPartyHealBase, e),
        .party_growth_bonus_pct = growth_bonus,
        .party_buff_bonus_pct = kWorldTierPartyBuffPctPerTier * e,
        .party_crit_bonus_pct = crit_bonus,
        .party_agi_mult = std::pow(kWorldTierPartyAgiBase, e),
        .party_ap_cost_mult = std::pow(kWorldTierPartyApCostBase, e),
    };
}

std::int64_t ScalePlayerLevelUpGain(std::int64_t gain, ScaleCurve curve, int world_tier) noexcept
{
    if (gain <= 0)
    {
        return gain;
    }
    const std::int32_t dt_bonus = EvalWorldTierProfile(world_tier).party_growth_bonus_pct;
    const std::int32_t pct = GetScaleCurveProfile(curve).player_growth_pct + dt_bonus;
    if (pct <= kPercent)
    {
        return gain;
    }
    return SafeScale(gain, EvalPercentMult(pct), gain,
                     std::numeric_limits<std::int64_t>::max() / kStatCapDivisor);
}

std::int64_t EvalEffectiveStat(std::int64_t raw, std::int64_t soft_cap, ScaleCurve curve) noexcept
{
    if (raw <= 0)
    {
        return 0;
    }
    if (curve == ScaleCurve::Off)
    {
        return SoftCap(raw, soft_cap);
    }
    if (soft_cap <= 0 || raw <= soft_cap)
    {
        return raw;
    }
    const double cap = static_cast<double>(soft_cap);
    const double tail_k = GetScaleCurveProfile(curve).stat_tail_k;
    const double curved =
        cap * (1.0 + (tail_k * std::log(1.0 + ((static_cast<double>(raw) - cap) / cap))));
    constexpr std::int64_t kMaxSafeStat =
        std::numeric_limits<std::int64_t>::max() / kStatCapDivisor;
    if (!std::isfinite(curved) || curved >= static_cast<double>(kMaxSafeStat))
    {
        return kMaxSafeStat;
    }
    return std::max<std::int64_t>(soft_cap, std::llround(curved));
}

std::int32_t EvalComebackBonusPct(std::int64_t hp, std::int64_t max_hp, bool is_party,
                                  ScaleCurve curve) noexcept
{
    if (!is_party || max_hp <= 0 || hp <= 0 || hp * kComebackHpThresholdDivisor > max_hp)
    {
        return 0;
    }
    const std::int32_t peak = GetScaleCurveProfile(curve).comeback_peak_pct;
    if (peak <= 0)
    {
        return 0;
    }
    const double deficit = 1.0 - ((4.0 * static_cast<double>(hp)) / static_cast<double>(max_hp));
    return static_cast<std::int32_t>(std::llround(static_cast<double>(peak) * deficit * deficit));
}

std::int64_t EvalPhysicalHitChancePct(const HitChanceRequest& req) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t base = std::clamp<std::int64_t>(req.raw_accuracy, 1, kPercent);
    const double agi_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_agi)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_agi)) +
                           kHitEvadeAgiAnchor;
    const std::int64_t agi_delta =
        std::llround(kHitAgiScale * profile.stat_leverage_mult *
                     static_cast<double>(req.atk_agi - req.def_agi) / agi_sum);
    const std::int64_t lvl_delta =
        (req.atk_level > 0 && req.def_level > 0)
            ? std::clamp<std::int64_t>((req.atk_level - req.def_level) / kHitLevelStepDivisor,
                                       -kHitLevelDeltaLimit, kHitLevelDeltaLimit)
            : 0;
    const std::int64_t def_eva_pen = std::min<std::int64_t>(
        kHitEvasionPenaltyCap, std::max<std::int64_t>(0, req.def_evasion) / 2);
    std::int64_t bonus = 0;
    if (req.is_party_attacker)
    {
        bonus = profile.hit_evade_bias_pct +
                (req.lucky_rng ? kHitLuckyBonusPct : (req.modern_rng ? kHitSmoothBonusPct : 0));
    }
    const std::int64_t raw = std::clamp<std::int64_t>(
        base + agi_delta + lvl_delta - def_eva_pen + bonus, kHitMinPct, kPercent);
    return (req.is_party_attacker && (req.modern_rng || req.lucky_rng)) ? EvalTrueHitAboveHalf(raw)
                                                                        : raw;
}

std::int64_t EvalPhysicalEvadeChancePct(const EvadeChanceRequest& req) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t base = std::clamp<std::int64_t>(req.raw_evasion, 0, kPercent);
    const double agi_sum = static_cast<double>(std::max<std::int64_t>(0, req.def_agi)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.atk_agi)) +
                           kHitEvadeAgiAnchor;
    const std::int64_t agi_delta =
        std::llround(kEvadeAgiScale * profile.stat_leverage_mult *
                     static_cast<double>(req.def_agi - req.atk_agi) / agi_sum);
    const std::int64_t acc_gap = (req.atk_accuracy > 0 && req.atk_accuracy < kPercent)
                                     ? ((kPercent - req.atk_accuracy) / 2)
                                     : 0;
    std::int64_t bonus = 0;
    if (req.is_party_defender)
    {
        bonus = profile.hit_evade_bias_pct +
                (req.lucky_rng ? kEvadeLuckyBonusPct : (req.modern_rng ? kEvadeSmoothBonusPct : 0));
    }
    const std::int64_t floor_eva = base > 0 ? std::max<std::int64_t>(1, base / 2) : 0;
    return std::clamp<std::int64_t>(base + agi_delta + acc_gap + bonus, floor_eva, kEvadeMaxPct);
}

std::int64_t EvalStatusAbilityHitChancePct(const StatusHitRequest& req) noexcept
{
    if (req.same_side_helpful)
    {
        return kPercent;
    }
    if (req.resistance_pct <= 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double res_factor =
        EvalPercentMult(std::clamp<std::int64_t>(req.resistance_pct, 0, kPercent));
    const double base =
        static_cast<double>(std::clamp<std::int64_t>(req.base_hit_pct, 0, kPercent)) * res_factor;
    const double int_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_int)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_int)) +
                           static_cast<double>(kStatusIntAnchor);
    const double int_delta = static_cast<double>(kStatusIntDeltaScale) *
                             profile.stat_leverage_mult *
                             static_cast<double>(req.atk_int - req.def_int) / int_sum;
    double bonus = 0.0;
    if (req.is_party_caster)
    {
        bonus = static_cast<double>(
            profile.status_hit_bias_pct +
            (req.lucky_rng ? kStatusLuckyBonusPct : (req.modern_rng ? kStatusSmoothBonusPct : 0)));
    }
    std::int64_t pct = std::clamp<std::int64_t>(std::llround(base + int_delta + bonus),
                                                kStatusMinPct, kStatusMaxPct);
    if (req.is_party_caster && (req.modern_rng || req.lucky_rng))
    {
        pct = std::clamp<std::int64_t>(EvalTrueHitAboveHalf(pct), kStatusMinPct, kStatusMaxPct);
    }
    return pct;
}

std::int64_t EvalStatChangeDelta(const StatChangeScaleRequest& req) noexcept
{
    if (req.delta == 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double dt_buff_bonus = EvalWorldTierProfile(req.world_tier).party_buff_bonus_pct;
    if (req.delta > 0)
    {
        if (!req.scaling_active ||
            (!req.is_party_caster && req.tier == EnemyEncounterTier::ScriptedEvent))
        {
            return std::min<std::int64_t>(req.delta, kBuffStepCapPct);
        }
        const double bonus_pct =
            EvalHyperbolicCap(static_cast<double>(std::max<std::int64_t>(0, req.atk_int)),
                              profile.buff_max_bonus_pct + dt_buff_bonus, kBuffScaleIntHalfK);
        const std::int64_t max_step = std::min<std::int64_t>(kBuffStepCapPct, (req.delta * 3) / 2);
        return SafeScale(req.delta, 1.0 + (bonus_pct / static_cast<double>(kPercent)), req.delta,
                         std::max<std::int64_t>(req.delta, max_step));
    }
    const std::int64_t cap_neg = req.is_boss_target ? kDebuffCapBoss : kDebuffCapNormal;
    if (!req.scaling_active)
    {
        return std::max<std::int64_t>(req.delta, cap_neg);
    }
    const double int_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_int)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_int)) +
                           kDebuffIntAnchor;
    const double ratio = static_cast<double>(req.atk_int - req.def_int) / int_sum;
    const double factor = std::max(0.5, 1.0 + (profile.debuff_ratio_scale * ratio));
    const double boss_base = req.is_boss_target ? kBossDebuffBaseFactor : 1.0;
    const std::int64_t mag = SafeScale(-req.delta, boss_base * factor, 1, -cap_neg);
    return std::clamp<std::int64_t>(-mag, cap_neg, -1);
}

std::int64_t EvalBoundedStatBonusDelta(std::int64_t raw_stat, std::int64_t soft_cap,
                                       double max_bonus_pct, double half_k,
                                       std::int32_t setting_pct, ScaleCurve curve) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return 0;
    }
    const auto eff = static_cast<double>(EvalEffectiveStat(raw_stat, soft_cap, curve));
    return std::llround(EvalHyperbolicBonus(eff, max_bonus_pct, half_k, setting_pct));
}

std::int64_t EvalBoundedStatBonusPct(std::int64_t raw_stat, std::int64_t soft_cap,
                                     double max_bonus_pct, double half_k, std::int32_t setting_pct,
                                     bool is_party, ScaleCurve curve, std::int32_t extra_edge_pct,
                                     std::int32_t comeback_pct) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return kPercent;
    }
    const std::int64_t delta =
        EvalBoundedStatBonusDelta(raw_stat, soft_cap, max_bonus_pct, half_k, setting_pct, curve);
    const std::int64_t sym_pct =
        setting_pct > 0 ? (kPercent + delta) : std::max<std::int64_t>(kPercent - delta, 10);
    if (!is_party)
    {
        return sym_pct;
    }
    const std::int32_t edge = ResolvePartyEdgePct(curve, setting_pct, extra_edge_pct, comeback_pct);
    return edge > 0 ? (sym_pct + edge) : sym_pct;
}

std::int64_t ScalePowerLaw(std::int64_t value, std::int64_t target_level, std::int64_t base_level,
                           double exponent, std::int64_t floor_val, std::int64_t ceiling) noexcept
{
    if (value <= 0 || target_level <= 0 || base_level <= 0)
    {
        return value;
    }
    const double ratio = EvalEffectiveGrowthLevel(static_cast<double>(target_level)) /
                         EvalEffectiveGrowthLevel(static_cast<double>(base_level));
    const double factor = std::pow(ratio, exponent);
    if (!std::isfinite(factor))
    {
        return factor > 0.0 ? ceiling : floor_val;
    }
    return SafeScale(value, factor, floor_val, ceiling);
}

std::int64_t ScaleEnemyAbilityPower(std::int64_t value, int base_level, int effective_level,
                                    int /*curve*/, int cap, bool is_boss, EnemyEncounterTier tier,
                                    int boss_scaling_mode) noexcept
{
    if (value <= 0 || base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return value;
    }
    const double mult =
        EvalEnemyAbilityLevelMult(base_level, effective_level, is_boss, tier, boss_scaling_mode);
    const std::int64_t ceiling = cap > 0 ? static_cast<std::int64_t>(cap) : kDamageCapUncapped;
    return SafeScale(value, mult, 1, ceiling);
}

std::int64_t EvalOpposedFactorPct(std::int64_t atk_stat, std::int64_t def_stat,
                                  std::int32_t scaling_pct, ScaleCurve curve) noexcept
{
    if (scaling_pct == 0 || atk_stat <= 0 || def_stat <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const auto eff_atk = static_cast<double>(EvalEffectiveStat(atk_stat, kMagicIntSoftCap, curve));
    const auto eff_def = static_cast<double>(EvalEffectiveStat(def_stat, kMagicIntSoftCap, curve));
    return EvalOpposedRatio(eff_atk, eff_def, scaling_pct, profile.opposed_min_pct,
                            profile.opposed_max_pct);
}

std::int64_t EvalTriageUrgencyPct(std::int64_t hp, std::int64_t max_hp) noexcept
{
    if (max_hp <= 0 || hp <= 0 || hp * 2 >= max_hp)
    {
        return kPercent;
    }
    const double deficit = 1.0 - ((2.0 * static_cast<double>(hp)) / static_cast<double>(max_hp));
    const std::int64_t bonus =
        std::llround(static_cast<double>(kTriageMaxBonusPct) * deficit * deficit);
    return kPercent + std::clamp<std::int64_t>(bonus, 0, kTriageMaxBonusPct);
}

std::int64_t ScaleEquipRegen(std::int64_t value, std::int64_t max_hp, std::int32_t field_regen_pct,
                             ScaleCurve curve, int world_tier) noexcept
{
    if (value <= 0 || (field_regen_pct <= 0 && max_hp <= kRetailPoolRefHp &&
                       curve == ScaleCurve::Off && world_tier <= kWorldTierNeutral))
    {
        return value;
    }
    double factor =
        GetScaleCurveProfile(curve).regen_mult * EvalWorldTierProfile(world_tier).party_heal_mult;
    if (max_hp > kEquipRegenRefHp)
    {
        factor *= std::sqrt(static_cast<double>(max_hp) / static_cast<double>(kEquipRegenRefHp));
    }
    if (field_regen_pct > 0)
    {
        factor *= 1.0 + EvalPercentMult(field_regen_pct);
    }
    return SafeScale(value, factor, 1, kEquipRegenMax);
}

std::int64_t ScaleEnemyStat(const EnemyStatScaleRequest& req) noexcept
{
    return (req.at_sentinel || req.value <= 0)
               ? req.value
               : ScalingSystem::ResolveOnce(ScalingSystem::BuildEnemyStatPlan(req));
}

std::int64_t ScaleAbilityDamage(const AbilityScaleRequest& req) noexcept
{
    return req.value <= 0 ? req.value
                          : ScalingSystem::ResolveOnce(ScalingSystem::BuildAbilityPlan(req));
}

std::int64_t ScaleHealAmount(const HealScaleRequest& req) noexcept
{
    return req.value == 0 ? 0 : ScalingSystem::ResolveOnce(ScalingSystem::BuildHealPlan(req));
}

std::int64_t ScaleItemEffect(const ItemScaleRequest& req) noexcept
{
    return req.value == 0 ? 0 : ScalingSystem::ResolveOnce(ScalingSystem::BuildItemPlan(req));
}

std::int32_t EvalSpellCritChancePct(const SpellCritRequest& req) noexcept
{
    if (req.base_pct <= 0)
    {
        return 0;
    }
    if (req.base_pct >= kPercent)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t eff_int = EvalEffectiveStat(req.caster_int, kMagicIntSoftCap, req.curve);
    const std::int64_t phys_share =
        std::max<std::int32_t>(0, req.caster_phys_crit) / kSpellCritPhysicalShareDivisor;
    constexpr std::int64_t kSpellCritOpposedDivisor = 4;
    constexpr std::int64_t kSpellCritOpposedMaxShift = 3;
    constexpr std::int32_t kSpellCritPartyBonusCap = 3;
    const std::int64_t opposed_pct =
        EvalOpposedFactorPct(req.caster_int, req.target_int, kPercent, req.curve);
    const std::int64_t opposed_shift =
        std::clamp<std::int64_t>((opposed_pct - kPercent) / kSpellCritOpposedDivisor,
                                 -kSpellCritOpposedMaxShift, kSpellCritOpposedMaxShift);
    std::int64_t chance = static_cast<std::int64_t>(req.base_pct) +
                          (eff_int / kSpellCritIntDivisor) + phys_share + opposed_shift;
    if (req.is_party)
    {
        chance += std::min<std::int32_t>(req.rng_bonus_pct + profile.spell_crit_bonus_pct,
                                         kSpellCritPartyBonusCap);
    }
    return static_cast<std::int32_t>(
        std::clamp<std::int64_t>(chance, 1, kSpellCritMaxNonGuaranteedPct));
}

std::int64_t ScaleHazardDamage(const HazardScaleRequest& req) noexcept
{
    if (req.value <= 0 || !req.enemy_scaling_active || req.max_hp <= kFloorDamageRefHp)
    {
        return req.value;
    }
    const double factor =
        std::sqrt(static_cast<double>(req.max_hp) / static_cast<double>(kFloorDamageRefHp));
    std::int64_t scaled = SafeScale(req.value, factor, 1, kFloorDamageMax);
    if (req.is_party && req.edge_setting_pct != 0)
    {
        scaled = ScalingSystem::ClampResult(ApplyPartyDrainEdge(scaled, true, req.edge_setting_pct),
                                            1, kFloorDamageMax);
    }
    return scaled;
}

std::int64_t ScaleReward(const RewardScaleRequest& req) noexcept
{
    if (req.value <= 0)
    {
        return req.value;
    }
    switch (req.kind)
    {
    case RewardKind::EnemyExp:
    case RewardKind::EnemyZenny:
        return ScalingSystem::ResolveOnce(ScalingSystem::BuildRewardPlan(req));
    case RewardKind::ExpShare:
        return ScalePercentRound(req.value, req.factor, req.ceiling);
    case RewardKind::ZennyPayout:
    case RewardKind::ItemCount:
    default:
        return MultiplyCapped(req.value, req.factor, req.ceiling);
    }
}

ScalingPlan ScalingSystem::BuildEconomyPlan(const EconomyScaleRequest& req) noexcept
{
    const std::int64_t ceiling =
        (req.kind == EconomyKind::ApCost || req.kind == EconomyKind::DragonApCost) ? kApCostCeiling
                                                                                   : req.ceiling;
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Economy,
        .is_party = true,
        .min_floor = 0,
        .max_ceiling = ceiling,
    };
    if (req.value <= 0)
    {
        return plan;
    }
    if (req.percent <= 0 || !std::isfinite(req.curve_mult) || req.curve_mult <= 0.0)
    {
        return plan.WithClamp(0, 0).WithBaseTier(0.0);
    }
    if (req.percent != kPercent)
    {
        plan = plan.WithStatAxis(EvalPercentMult(req.percent));
    }
    if (req.curve_mult != 1.0)
    {
        plan = plan.WithEconomyCurve(req.curve_mult);
    }
    return plan.WithClamp(1, ceiling);
}

std::int64_t ScaleEconomyPrice(const EconomyScaleRequest& req) noexcept
{
    return (req.value <= 0 || (req.percent == kPercent && req.curve_mult == 1.0))
               ? req.value
               : ScalingSystem::ResolveOnce(ScalingSystem::BuildEconomyPlan(req));
}

ScalingPlan ScalingSystem::BuildAbilityPlan(const AbilityScaleRequest& req,
                                            bool absorbed_element) noexcept
{
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = absorbed_element ? OutcomeKind::AbsorbedElement : OutcomeKind::Damage,
        .is_party = req.is_party,
        .enemy_stats_scaled = !req.is_party,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (absorbed_element || req.value <= 0 ||
        (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return plan;
    }
    return req.is_party ? BuildPartyAbilityPlan(req, plan) : BuildEnemyAbilityPlan(req, plan);
}

ScalingPlan ScalingSystem::BuildHealPlan(const HealScaleRequest& req, bool restore_ap) noexcept
{
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = restore_ap ? OutcomeKind::RestoreAp : OutcomeKind::Heal,
        .is_party = req.is_party,
        .enemy_stats_scaled = !req.is_party,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (req.value == 0 || (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return plan;
    }
    return req.is_party ? BuildPartyHealPlan(req, restore_ap, plan) : BuildEnemyHealPlan(req, plan);
}

ScalingPlan ScalingSystem::BuildItemPlan(const ItemScaleRequest& req,
                                         bool absorbed_element) noexcept
{
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = ResolveItemOutcomeKind(req, absorbed_element),
        .is_party = req.is_party,
        .enemy_stats_scaled = !req.is_party,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (absorbed_element || req.value == 0)
    {
        return plan;
    }
    return req.kind != ItemEffectKind::Damage ? BuildConsumableItemPlan(req, plan)
                                              : BuildDamageItemPlan(req, plan);
}

ScalingPlan ScalingSystem::BuildRewardPlan(const RewardScaleRequest& req) noexcept
{
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Reward,
        .is_party = true,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = ResolveRewardCeiling(req),
    };
    if (req.value <= 0)
    {
        return plan;
    }
    if (req.kind != RewardKind::EnemyExp && req.kind != RewardKind::EnemyZenny)
    {
        const double factor_mult = req.kind == RewardKind::ExpShare
                                       ? EvalPercentMult(req.factor)
                                       : static_cast<double>(req.factor);
        return factor_mult != 1.0 ? plan.WithBaseTier(factor_mult) : plan;
    }
    return BuildEnemyRewardPlan(req, plan);
}

ScalingPlan ScalingSystem::BuildEnemyStatPlan(const EnemyStatScaleRequest& req) noexcept
{
    const std::int64_t stat_cap = EnemyStatCap(req.kind);
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Stat,
        .is_party = false,
        .enemy_stats_scaled = false,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.at_sentinel ? std::max(stat_cap, req.value) : stat_cap,
    };
    if (req.at_sentinel || req.value <= 0 || req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return plan;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_boss = IsBossScaledTarget(req.is_boss, eff_tier, req.tier);
    const bool level_changed = HasLevelChanged(skip_level, req.base_level, req.effective_level);
    if (!level_changed && req.world_tier == kWorldTierNeutral)
    {
        return plan;
    }
    double base_mult = EnemyCurveStatMult(GetScaleCurveProfile(req.curve), req.kind);
    if (level_changed)
    {
        base_mult *= EvalLevelRatio(req.effective_level, req.base_level,
                                    EnemyStatExponentForTier(req.kind, eff_tier));
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        base_mult *= WorldTierEnemyMult(req.world_tier, req.party_avg_level, req.effective_level,
                                        req.max_level, is_boss, req.boss_scaling_mode, req.kind);
    }
    plan = base_mult != 1.0 ? plan.WithBaseTier(base_mult) : plan;
    if (WantsBossPressure(is_boss, level_changed, req.world_tier, req.kind))
    {
        const double pressure = GetScaleCurveProfile(req.curve).boss_pressure_mult;
        plan = pressure > 1.0 ? plan.WithBossPressure(pressure) : plan;
    }
    return plan;
}

std::uint32_t EvalPostTableExp(int row_index, int vanilla_rows, std::uint64_t base,
                               std::uint64_t step, std::uint64_t ceiling, ScaleCurve curve) noexcept
{
    const auto k = static_cast<std::uint64_t>(std::max(0, row_index - (vanilla_rows - 1)));
    const std::uint64_t max_u32 = std::min<std::uint64_t>(ceiling, UINT32_MAX);
    if (curve == ScaleCurve::Off)
    {
        if (step > 0U && k > (ceiling > base ? (ceiling - base) / step : 0U))
        {
            return static_cast<std::uint32_t>(max_u32);
        }
        return static_cast<std::uint32_t>(std::min<std::uint64_t>({base + (step * k), max_u32}));
    }
    const double exp = GetScaleCurveProfile(curve).post_table_exp;
    const double total = static_cast<double>(base) +
                         (static_cast<double>(step) * std::pow(static_cast<double>(k), exp));
    const double limit = static_cast<double>(max_u32);
    if (!std::isfinite(total) || total >= limit)
    {
        return static_cast<std::uint32_t>(max_u32);
    }
    return static_cast<std::uint32_t>(std::max(0.0, std::round(total)));
}

std::int64_t EvalElementalPropertyScalePct(std::int64_t element_dmg_mod, bool is_party_attacker,
                                           bool is_undead_target, bool is_dragon_action,
                                           ScaleCurve curve) noexcept
{
    constexpr std::int64_t kWeakBonusCapPct = 160;
    constexpr std::int64_t kUndeadHolyBonusPct = 8;
    constexpr std::int64_t kDragonSynergyPct = 6;
    if (!is_party_attacker || curve == ScaleCurve::Off || element_dmg_mod <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    std::int64_t mult_pct = kPercent;
    if (element_dmg_mod > kPercent && profile.weakness_mult > 1.0)
    {
        mult_pct = SafeScale(kPercent, profile.weakness_mult, kPercent, kWeakBonusCapPct);
    }
    else if (element_dmg_mod < kPercent && profile.resistance_pen_pct > 0)
    {
        mult_pct += profile.resistance_pen_pct;
    }
    if (is_undead_target && profile.weakness_mult > 1.0)
    {
        mult_pct += kUndeadHolyBonusPct;
    }
    if (is_dragon_action && profile.formation_synergy_pct > 0)
    {
        mult_pct += kDragonSynergyPct;
    }
    return mult_pct;
}

} // namespace runtime::detail
