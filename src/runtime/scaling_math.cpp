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

[[nodiscard]] std::int64_t
ApplyEnemyWorldTierStat(std::int64_t value, const EnemyStatScaleRequest& req, bool is_boss) noexcept
{
    const int resolved_party_lvl =
        ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
    const double mult =
        WorldTierStatMult(EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level),
                          req.kind) *
        BossDragonTrialStatMult(req.world_tier, is_boss, req.kind, req.boss_scaling_mode);
    return EvalCurveFactor(value, mult, EnemyStatCap(req.kind));
}

[[nodiscard]] double EvalEnemyWorldTierStatMult(const EnemyStatScaleRequest& req,
                                                bool is_boss) noexcept
{
    const int resolved_party_lvl =
        ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
    return WorldTierStatMult(
               EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level), req.kind) *
           BossDragonTrialStatMult(req.world_tier, is_boss, req.kind, req.boss_scaling_mode);
}

[[nodiscard]] std::int64_t ScaleMagicOrDragonAbility(const AbilityScaleRequest& req,
                                                     const ScaleCurveProfile& profile) noexcept
{
    if (!req.is_party)
    {
        return ApplyEnemyOpposedModifier(ScaleEnemyBaseAbility(req), req.attacker.intelligence,
                                         req.defender.intelligence, req.magic_int_scaling,
                                         req.curve, req.cap, kEnemyMagicOpposedMaxPct);
    }
    return ScalePartyAbilityByStat(req, req.attacker.intelligence, req.defender.intelligence,
                                   kMagicIntSoftCap, profile.magic_cap_pct, kMagicIntHalfK,
                                   req.magic_int_scaling);
}

[[nodiscard]] std::int64_t ScalePhysicalOrHybridAbility(const AbilityScaleRequest& req,
                                                        const ScaleCurveProfile& profile) noexcept
{
    const std::int64_t atk =
        req.category == AbilityScaleCategory::PhysicalAttack
            ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
            : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
    const std::int64_t def = EvalPhysicalDefenderStat(req.defender);
    if (!req.is_party)
    {
        return ApplyEnemyOpposedModifier(req.value, atk, def, req.skill_pwr_scaling, req.curve,
                                         req.cap, kEnemyPhysicalOpposedMaxPct);
    }
    return ScalePartyAbilityByStat(req, atk, def, kSkillStatSoftCap, profile.skill_cap_pct,
                                   kSkillPwrHalfK, req.skill_pwr_scaling);
}

[[nodiscard]] std::int64_t ScaleBreathAbility(const AbilityScaleRequest& req) noexcept
{
    const std::int32_t setting =
        req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
    if (req.is_party)
    {
        const std::int64_t base = ScaleBreathValue(
            req.value, req.attacker.max_hp, req.skill_pwr_scaling, req.magic_int_scaling, true,
            req.curve, req.extra_edge_pct, req.comeback_pct, req.cap, req.overdrive_scaling);
        return ApplyOpposedModifier(base, req.attacker.max_hp, EvalBreathDefenderStat(req.defender),
                                    setting, req.curve, req.cap);
    }
    return ApplyEnemyOpposedModifier(req.value, req.attacker.max_hp,
                                     EvalBreathDefenderStat(req.defender), setting, req.curve,
                                     req.cap, kEnemyMagicOpposedMaxPct);
}

[[nodiscard]] std::int64_t ScaleDrainHpAbility(const AbilityScaleRequest& req,
                                               const ScaleCurveProfile& profile) noexcept
{
    if (!req.is_party)
    {
        return req.value;
    }
    const bool phys = req.primary_axis == AbilityStatAxis::Power;
    const std::int64_t atk = phys ? req.attacker.power : req.attacker.intelligence;
    const std::int64_t def =
        phys ? EvalPhysicalDefenderStat(req.defender) : req.defender.intelligence;
    const std::int32_t pct = phys ? req.skill_pwr_scaling : req.magic_int_scaling;
    return ScalePartyAbilityByStat(req, atk, def, phys ? kSkillStatSoftCap : kMagicIntSoftCap,
                                   phys ? profile.skill_cap_pct : profile.magic_cap_pct,
                                   phys ? kSkillPwrHalfK : kMagicIntHalfK, pct);
}

[[nodiscard]] std::int64_t ScaleDrainApAbility(const AbilityScaleRequest& req,
                                               const ScaleCurveProfile& profile) noexcept
{
    if (!req.is_party)
    {
        return ApplyEnemyOpposedModifier(ScaleEnemyBaseAbility(req), req.attacker.intelligence,
                                         req.defender.intelligence, req.magic_int_scaling,
                                         req.curve, req.cap, kEnemyMagicOpposedMaxPct);
    }
    return ScalePartyAbilityByStat(req, req.attacker.intelligence, req.defender.intelligence,
                                   kMagicIntSoftCap, profile.magic_cap_pct * kDrainApCapScale,
                                   kMagicIntHalfK, req.magic_int_scaling);
}

[[nodiscard]] std::int64_t ScalePercentHpAbility(const AbilityScaleRequest& req,
                                                 const ScaleCurveProfile& profile) noexcept
{
    const bool heroic = HeroicBoostActive(req.curve, req.overdrive_scaling);
    if (req.is_party && req.curve != ScaleCurve::Classic &&
        (req.magic_int_scaling != 0 || req.skill_pwr_scaling != 0 || heroic))
    {
        const std::int32_t bonus =
            profile.percent_hp_bonus_pct + (heroic ? kOverdriveComebackBonusPct : 0);
        return ScalePercentRoundPositive(req.value, kPercent + bonus, req.cap);
    }
    return req.value;
}

[[nodiscard]] std::int64_t ScaleEnemyHealAmount(std::int64_t amount,
                                                const HealScaleRequest& req) noexcept
{
    amount = ScaleEnemyAbilityPower(amount, req.enemy_base_level, req.enemy_effective_level,
                                    static_cast<int>(req.curve), static_cast<int>(req.cap),
                                    req.is_boss, req.tier, req.boss_scaling_mode);
    if (req.world_tier == kWorldTierNeutral)
    {
        return amount;
    }
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double mult = EvalEnemyDomainWorldTierMult(EnemyScalingDomain::HealOutput, req.world_tier,
                                                     req.party_avg_level, req.enemy_effective_level,
                                                     req.max_level, is_boss, req.boss_scaling_mode);
    return mult != 1.0 ? EvalCurveFactor(amount, mult, req.cap) : amount;
}

[[nodiscard]] std::int64_t ScalePartyHealAmount(std::int64_t amount,
                                                const HealScaleRequest& req) noexcept
{
    const std::int64_t bonus_pct = EvalBoundedStatBonusPct(
        req.caster_int, kHealIntSoftCap, GetScaleCurveProfile(req.curve).heal_cap_pct,
        kHealIntHalfK, req.healing_int_scaling, true, req.curve, req.extra_edge_pct,
        req.comeback_pct, req.overdrive_scaling);
    amount = ScalePercentRoundPositive(amount, bonus_pct, req.cap);
    const double dt_mult =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
    return dt_mult != 1.0 ? EvalCurveFactor(amount, dt_mult, req.cap) : amount;
}

[[nodiscard]] std::int64_t ScaleItemDamageEffect(const ItemScaleRequest& req,
                                                 double src_mult) noexcept
{
    if (req.value < 0)
    {
        return req.value;
    }
    const std::int64_t atk_stat = req.source == ItemUseSource::WeaponEffect
                                      ? std::max(req.user_int, req.user_pwr / 2)
                                      : req.user_int;
    const std::int64_t base = ScaleEnemyAbilityPower(
        req.value, req.enemy_base_level, req.enemy_effective_level, static_cast<int>(req.curve),
        static_cast<int>(req.cap), req.is_boss, req.tier, req.boss_scaling_mode);
    std::int64_t scaled = ApplyPlayerEdgeAndComeback(
        base, atk_stat, kMagicIntSoftCap, kMagicIntDivisor, req.magic_int_scaling, req.is_party,
        req.curve, req.extra_edge_pct, req.comeback_pct, req.cap, req.overdrive_scaling);
    if (req.is_party && req.magic_int_scaling != 0)
    {
        const double od_mult =
            HeroicBoostActive(req.curve, req.overdrive_scaling) ? kOverdriveBossPressureMult : 1.0;
        scaled = EvalCurveFactor(scaled, src_mult * od_mult, req.cap);
    }
    return ApplyOpposedModifier(scaled, atk_stat, req.defender_int, req.magic_int_scaling,
                                req.curve, req.cap);
}

[[nodiscard]] std::int64_t ScaleItemConsumableEffect(const ItemScaleRequest& req,
                                                     double src_mult) noexcept
{
    const bool negative = req.value < 0;
    const std::int64_t ref_pool =
        req.kind == ItemEffectKind::RestoreAp ? kRetailPoolRefAp : kRetailPoolRefHp;
    std::int64_t amount = ScaleConsumablePool(
        AbsDamageClamped(req.value, req.cap), req.user_int, req.target_max_pool, ref_pool,
        req.healing_int_scaling, static_cast<int>(req.curve), req.cap);
    if (req.is_party && req.healing_int_scaling != 0)
    {
        const double dt_mult =
            EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
        const std::int32_t edge =
            ResolvePartyEdgePct(req.curve, req.healing_int_scaling, req.overdrive_scaling,
                                req.extra_edge_pct, req.comeback_pct);
        if (edge > 0)
        {
            amount = ClampScaledResult(ApplyPartyFactor(amount, kPercent + edge), 1, req.cap);
        }
        amount = EvalCurveFactor(amount, src_mult * dt_mult, req.cap);
        if (req.kind == ItemEffectKind::HealHp)
        {
            const std::int64_t triage_pct =
                EvalTriageUrgencyPct(req.target_hp, req.target_max_pool);
            if (triage_pct != kPercent)
            {
                amount = ScalePercentRoundPositive(amount, triage_pct, req.cap);
            }
        }
    }
    return negative ? -amount : amount;
}

[[nodiscard]] std::int64_t ApplyEnemyRewardModifiers(std::int64_t out,
                                                     const RewardScaleRequest& req, bool is_exp,
                                                     bool is_boss, bool level_changed,
                                                     std::int64_t cap) noexcept
{
    if (req.world_tier != kWorldTierNeutral)
    {
        const int resolved_party_lvl =
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
        const WorldTierProfile p =
            EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level);
        out = EvalCurveFactor(out, is_exp ? p.exp_mult : p.zenny_mult, cap);
    }
    const double reward_mult = GetScaleCurveProfile(req.curve).enemy_reward_mult;
    out = reward_mult != 1.0 ? EvalCurveFactor(out, reward_mult, cap) : out;
    const bool apply_boss_bonus = is_boss && req.boss_scaling_mode == kBossScalingTiered &&
                                  (level_changed || req.world_tier > kWorldTierNeutral);
    return apply_boss_bonus ? ScalePercentRoundPositive(out, kPercent + kBossRewardBonusPct, cap)
                            : out;
}

[[nodiscard]] std::int64_t ScaleEnemyRewardValue(const RewardScaleRequest& req) noexcept
{
    if (req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return req.value;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_exp = req.kind == RewardKind::EnemyExp;
    const bool is_boss = IsBossScaledTarget(req.is_boss, eff_tier, req.tier);
    const bool level_changed = HasLevelChanged(skip_level, req.base_level, req.effective_level);
    if (!level_changed && req.world_tier == kWorldTierNeutral)
    {
        return req.value;
    }
    const std::int64_t cap = is_exp ? kEnemyExpCap : kEnemyZennyCap;
    std::int64_t out = req.value;
    if (level_changed)
    {
        const double exp = is_exp ? kEnemyExpExponent : kEnemyZennyExponent;
        out = ScaleRelativeLevel(out, req.effective_level, req.base_level, exp, req.curve, 1, cap);
        if (req.effective_level > req.base_level)
        {
            const std::int32_t reward_edge =
                std::min(kPartyEdgeMaxPct + std::max<std::int32_t>(0, req.extra_edge_pct),
                         kPartyEdgeHardCapPct);
            out = ClampScaledResult(ApplyPartyFactor(out, kPercent + reward_edge), 1, cap);
        }
    }
    return ApplyEnemyRewardModifiers(out, req, is_exp, is_boss, level_changed, cap);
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
} // namespace

double EvalDragonTrialProgression(int tier, int party_avg_level, int max_level) noexcept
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

WorldTierProfile EvalWorldTierProfile(int raw_tier, int party_avg_level, int max_level) noexcept
{
    const int t = std::clamp(raw_tier, kWorldTierMin, kWorldTierMax);
    if (t == kWorldTierNeutral)
    {
        return WorldTierProfile{};
    }
    if (t > 0)
    {
        const auto e = static_cast<double>(t);
        const double pressure = EvalDragonTrialProgression(t, party_avg_level, max_level);
        const double sqrt_pressure = std::sqrt(pressure);
        return WorldTierProfile{
            .tier = t,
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
        };
    }
    const auto u = static_cast<double>(-t);
    const double core = std::pow(kWorldTierNegCoreBase, u);
    const double rew = std::max(kWorldTierNegRewardFloor, std::pow(kWorldTierNegRewardBase, u));
    return WorldTierProfile{
        .tier = t,
        .hp_mult = std::pow(kWorldTierNegHpBase, u),
        .ap_mult = core,
        .core_mult = core,
        .def_mult = core,
        .agi_mult = std::pow(kWorldTierNegAgiBase, u),
        .ability_mult = core,
        .exp_mult = rew,
        .zenny_mult = rew,
        .pack_delta = -std::max(1, (-t + 1) / 2),
        .rate_bonus_pct = 0,
    };
}

DynamicDifficultyCoupling EvalDynamicDifficultyCoupling(int world_tier,
                                                        [[maybe_unused]] int party_avg_level,
                                                        ScaleCurve curve) noexcept
{
    if (world_tier <= kWorldTierNeutral)
    {
        return DynamicDifficultyCoupling{};
    }
    const int pos_dt = std::min(world_tier, kWorldTierMax);
    constexpr int kGrowthTierDivisor = 4;
    constexpr int kGrowthBonusCapPct = 4;
    constexpr double kHealItemPerTier = 0.015;
    constexpr double kHealItemMaxBonus = 0.24;
    constexpr double kBuffPerTierPct = 0.75;
    constexpr double kBuffMaxDtBonusPct = 12.0;
    constexpr double kRegenPerTier = 0.02;
    constexpr double kRegenMaxBonus = 0.20;
    const double curve_adj = curve == ScaleCurve::Classic ? 0.85 : 1.0;
    return DynamicDifficultyCoupling{
        .growth_bonus_pct = std::min(kGrowthBonusCapPct, pos_dt / kGrowthTierDivisor),
        .heal_item_mult =
            1.0 + (std::min(kHealItemMaxBonus, kHealItemPerTier * pos_dt) * curve_adj),
        .buff_dt_bonus_pct = std::min(kBuffMaxDtBonusPct, kBuffPerTierPct * pos_dt) * curve_adj,
        .regen_dt_mult = 1.0 + std::min(kRegenMaxBonus, kRegenPerTier * pos_dt),
    };
}

std::int64_t ScalePlayerLevelUpGain(std::int64_t gain, ScaleCurve curve, bool overdrive_scaling,
                                    int world_tier) noexcept
{
    if (gain <= 0)
    {
        return gain;
    }
    const bool heroic = HeroicBoostActive(curve, overdrive_scaling);
    const std::int32_t dt_bonus =
        EvalDynamicDifficultyCoupling(world_tier, 1, curve).growth_bonus_pct;
    if (curve == ScaleCurve::Classic && !heroic && dt_bonus == 0)
    {
        return gain;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const std::int32_t pct =
        profile.player_growth_pct + (heroic ? kOverdriveGrowthBonusPct : 0) + dt_bonus;
    if (pct <= kPercent)
    {
        return gain;
    }
    const std::int64_t scaled = std::llround(
        static_cast<double>(gain) * (static_cast<double>(pct) / static_cast<double>(kPercent)));
    return std::max<std::int64_t>(gain, scaled);
}

double EvalStageCurve(double x, const StageCurveSpec& spec) noexcept
{
    if (x <= 0.0 || !std::isfinite(x))
    {
        return 0.0;
    }
    const double k1 = spec.knee_early;
    const double k2 = spec.knee_late;
    if (k1 <= 0.0 || k2 <= k1 || x <= k1)
    {
        return x;
    }
    const double span = k2 - k1;
    if (x <= k2)
    {
        const double u = (x - k1) / span;
        return k1 + (span * (u + (spec.mid_boost * std::pow(u, spec.mid_exp))));
    }
    const double f2 = k1 + (span * (1.0 + spec.mid_boost));
    const double s2 = 1.0 + (spec.mid_boost * spec.mid_exp);
    const double v = (x - k2) / k2;
    const double late_exp = spec.late_exp > 0.0 ? spec.late_exp : 1.0;
    return f2 + ((s2 * k2 / late_exp) * (std::pow(1.0 + v, late_exp) - 1.0));
}

std::int64_t EvalEffectiveStat(std::int64_t raw, std::int64_t soft_cap, ScaleCurve curve) noexcept
{
    if (raw <= 0)
    {
        return 0;
    }
    if (curve == ScaleCurve::Classic)
    {
        return SoftCap(raw, soft_cap);
    }
    const double curved = EvalStageCurve(static_cast<double>(raw),
                                         StatCurveSpec(static_cast<double>(soft_cap), curve));
    if (!std::isfinite(curved) || curved <= 0.0)
    {
        return 0;
    }
    constexpr std::int64_t kMaxSafeStat =
        std::numeric_limits<std::int64_t>::max() / kStatCapDivisor;
    const auto cap = static_cast<double>(kMaxSafeStat);
    if (curved >= cap)
    {
        return kMaxSafeStat;
    }
    return std::llround(curved);
}

std::int32_t EvalComebackBonusPct(std::int64_t hp, std::int64_t max_hp, bool is_party,
                                  ScaleCurve curve, bool overdrive_scaling) noexcept
{
    if (!is_party || max_hp <= 0 || hp <= 0 || hp * kComebackHpThresholdDivisor > max_hp)
    {
        return 0;
    }
    const std::int32_t base_peak = GetScaleCurveProfile(curve).comeback_peak_pct;
    const std::int32_t peak =
        base_peak + (HeroicBoostActive(curve, overdrive_scaling) ? kOverdriveComebackBonusPct : 0);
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
    std::int64_t rng_bonus = 0;
    std::int64_t curve_bias = 0;
    if (req.is_party_attacker)
    {
        curve_bias = profile.hit_evade_bias_pct;
        if (req.lucky_rng)
        {
            rng_bonus = kHitLuckyBonusPct;
        }
        else if (req.modern_rng)
        {
            rng_bonus = kHitSmoothBonusPct;
        }
    }
    const std::int64_t raw = std::clamp<std::int64_t>(
        base + agi_delta + lvl_delta - def_eva_pen + rng_bonus + curve_bias, kHitMinPct, kPercent);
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
    std::int64_t rng_bonus = 0;
    std::int64_t curve_bias = 0;
    if (req.is_party_defender)
    {
        curve_bias = profile.hit_evade_bias_pct;
        if (req.lucky_rng)
        {
            rng_bonus = kEvadeLuckyBonusPct;
        }
        else if (req.modern_rng)
        {
            rng_bonus = kEvadeSmoothBonusPct;
        }
    }
    const std::int64_t od_bonus =
        (req.is_party_defender && HeroicBoostActive(req.curve, req.overdrive_scaling))
            ? kEvadeOverdriveBonusPct
            : 0;
    const std::int64_t floor_eva = base > 0 ? std::max<std::int64_t>(1, base / 2) : 0;
    return std::clamp<std::int64_t>(base + agi_delta + acc_gap + rng_bonus + od_bonus + curve_bias,
                                    floor_eva, kEvadeMaxPct);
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
        static_cast<double>(std::clamp<std::int64_t>(req.resistance_pct, 0, kPercent)) /
        static_cast<double>(kPercent);
    const double base =
        static_cast<double>(std::clamp<std::int64_t>(req.base_hit_pct, 0, kPercent)) * res_factor;
    const double int_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_int)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_int)) +
                           static_cast<double>(kStatusIntAnchor);
    const double int_delta = static_cast<double>(kStatusIntDeltaScale) *
                             profile.stat_leverage_mult *
                             static_cast<double>(req.atk_int - req.def_int) / int_sum;
    double rng_bonus = 0.0;
    double curve_bias = 0.0;
    if (req.is_party_caster)
    {
        curve_bias = static_cast<double>(profile.status_hit_bias_pct);
        if (req.lucky_rng)
        {
            rng_bonus = static_cast<double>(kStatusLuckyBonusPct);
        }
        else if (req.modern_rng)
        {
            rng_bonus = static_cast<double>(kStatusSmoothBonusPct);
        }
    }
    std::int64_t pct = std::llround(base + int_delta + rng_bonus + curve_bias);
    pct = std::clamp<std::int64_t>(pct, kStatusMinPct, kStatusMaxPct);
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
    const double dt_buff_bonus =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).buff_dt_bonus_pct;
    if (req.delta > 0)
    {
        if (!req.scaling_active ||
            (!req.is_party_caster && req.tier == EnemyEncounterTier::ScriptedEvent))
        {
            return std::min<std::int64_t>(req.delta, kBuffStepCapPct);
        }
        const double max_bonus =
            profile.buff_max_bonus_pct + dt_buff_bonus +
            (HeroicBoostActive(req.curve, req.overdrive_scaling) ? kBuffOverdriveBonusPct : 0.0);
        const double bonus_pct =
            EvalHyperbolicCap(static_cast<double>(std::max<std::int64_t>(0, req.atk_int)),
                              max_bonus, kBuffScaleIntHalfK);
        const std::int64_t max_step = std::min<std::int64_t>(kBuffStepCapPct, (req.delta * 3) / 2);
        const std::int64_t scaled =
            std::llround(static_cast<double>(req.delta) * (1.0 + (bonus_pct / 100.0)));
        return std::clamp<std::int64_t>(scaled, req.delta,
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
    const std::int64_t mag = std::max<std::int64_t>(
        1, std::llround(static_cast<double>(-req.delta) * boss_base * factor));
    return std::clamp<std::int64_t>(-mag, cap_neg, -1);
}

std::int64_t EvalBoundedStatBonusDelta(std::int64_t raw_stat, std::int64_t soft_cap,
                                       double max_bonus_pct, double half_k,
                                       std::int32_t setting_pct, ScaleCurve curve,
                                       bool overdrive_scaling) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return 0;
    }
    const auto eff = static_cast<double>(EvalEffectiveStat(raw_stat, soft_cap, curve));
    const double cap_pct =
        max_bonus_pct + (HeroicBoostActive(curve, overdrive_scaling) ? kOverdriveCapBonusPct : 0.0);
    const double mag_factor =
        std::min(std::abs(static_cast<double>(setting_pct)) / static_cast<double>(kPercent),
                 kMaxSettingFactorForHyperbolic);
    return std::llround(EvalHyperbolicCap(eff, cap_pct, half_k) * mag_factor);
}

std::int64_t EvalBoundedStatBonusPct(std::int64_t raw_stat, std::int64_t soft_cap,
                                     double max_bonus_pct, double half_k, std::int32_t setting_pct,
                                     bool is_party, ScaleCurve curve, std::int32_t extra_edge_pct,
                                     std::int32_t comeback_pct, bool overdrive_scaling) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return kPercent;
    }
    const std::int64_t delta = EvalBoundedStatBonusDelta(raw_stat, soft_cap, max_bonus_pct, half_k,
                                                         setting_pct, curve, overdrive_scaling);
    const std::int64_t sym_pct =
        setting_pct > 0 ? (kPercent + delta) : std::max<std::int64_t>(kPercent - delta, 10);
    if (!is_party)
    {
        return sym_pct;
    }
    const std::int32_t edge =
        ResolvePartyEdgePct(curve, setting_pct, overdrive_scaling, extra_edge_pct, comeback_pct);
    return edge > 0 ? (sym_pct + edge) : sym_pct;
}

std::int64_t ScaleCombatPercentWithCurve(std::int64_t raw_stat, std::int64_t soft_cap,
                                         std::int64_t divisor, std::int32_t setting_pct,
                                         bool is_party, ScaleCurve curve,
                                         std::int32_t extra_edge_pct, std::int32_t comeback_pct,
                                         std::int64_t min_sym_pct, bool overdrive_scaling) noexcept
{
    if (setting_pct == 0 || divisor <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const double cap_pct =
        divisor >= kSkillPwrDivisor ? profile.skill_cap_pct : profile.magic_cap_pct;
    const double half_k = divisor >= kSkillPwrDivisor ? kSkillPwrHalfK : kMagicIntHalfK;
    const std::int64_t bounded =
        EvalBoundedStatBonusPct(raw_stat, soft_cap, cap_pct, half_k, setting_pct, is_party, curve,
                                extra_edge_pct, comeback_pct, overdrive_scaling);
    return std::max<std::int64_t>(bounded, min_sym_pct);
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
    const double raw = static_cast<double>(value) * std::pow(ratio, exponent);
    if (!std::isfinite(raw))
    {
        return raw > 0.0 ? ceiling : floor_val;
    }
    if (raw >= static_cast<double>(ceiling))
    {
        return ceiling;
    }
    if (raw <= static_cast<double>(floor_val))
    {
        return floor_val;
    }
    return std::clamp<std::int64_t>(static_cast<std::int64_t>(std::llround(raw)), floor_val,
                                    ceiling);
}

std::int64_t ScaleRelativeLevel(std::int64_t value, std::int64_t target_level,
                                std::int64_t base_level, double exponent, ScaleCurve /*curve*/,
                                std::int64_t floor_val, std::int64_t ceiling) noexcept
{
    return ScalePowerLaw(value, target_level, base_level, exponent, floor_val, ceiling);
}

std::int64_t ScaleEnemyAbilityPower(std::int64_t value, int base_level, int effective_level,
                                    int curve, int cap, bool is_boss, EnemyEncounterTier tier,
                                    int boss_scaling_mode) noexcept
{
    if (value <= 0 || base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return value;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(tier, is_boss, boss_scaling_mode, skip_level);
    if (skip_level)
    {
        return value;
    }
    const auto scale_curve = static_cast<ScaleCurve>(std::clamp(curve, 0, kMaxScaleCurve));
    const std::int64_t ceiling = cap > 0 ? static_cast<std::int64_t>(cap) : kDamageCapUncapped;
    const double exp = GetEnemyTierExponents(eff_tier).ability;
    return ScaleRelativeLevel(value, effective_level, base_level, exp, scale_curve, 1, ceiling);
}

std::int64_t ApplyPlayerEdgeAndComeback(std::int64_t value, std::int64_t raw_stat,
                                        std::int64_t soft_cap, std::int64_t divisor,
                                        std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                                        std::int32_t extra_edge_pct, std::int32_t comeback_pct,
                                        std::int64_t ceiling, bool overdrive_scaling) noexcept
{
    if (value <= 0 || setting_pct == 0 || divisor <= 0)
    {
        return value;
    }
    const std::int64_t total_pct =
        ScaleCombatPercentWithCurve(raw_stat, soft_cap, divisor, setting_pct, is_party, curve,
                                    extra_edge_pct, comeback_pct, 1, overdrive_scaling);
    return ScalePercentRoundPositive(value, total_pct, ceiling);
}

std::int64_t EvalCurveFactor(std::int64_t amount, double factor, std::int64_t ceiling) noexcept
{
    if (amount <= 0 || !std::isfinite(factor) || factor <= 0.0)
    {
        return amount <= 0 ? amount : 0;
    }
    const double scaled = static_cast<double>(amount) * factor;
    if (!std::isfinite(scaled) || scaled >= static_cast<double>(ceiling))
    {
        return ceiling;
    }
    return ClampScaledResult(std::llround(scaled), 1, ceiling);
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
    const auto anchor = static_cast<double>(kOpposedAnchor);
    const double ratio = (eff_atk + anchor) / (eff_def + anchor);
    const double mag =
        std::min(1.0, std::abs(static_cast<double>(scaling_pct)) / kOpposedStrengthDivisor);
    const double sign = scaling_pct > 0 ? 1.0 : -1.0;
    const double weighted = std::pow(ratio, sign * mag);
    if (!std::isfinite(weighted) || weighted <= 0.0)
    {
        return kPercent;
    }
    return ClampScaledResult(std::llround(weighted * static_cast<double>(kPercent)),
                             profile.opposed_min_pct, profile.opposed_max_pct);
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

std::int64_t ApplyOpposedModifier(std::int64_t value, std::int64_t atk_stat, std::int64_t def_stat,
                                  std::int32_t scaling_pct, ScaleCurve curve,
                                  std::int64_t cap) noexcept
{
    const std::int64_t factor_pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    if (factor_pct == kPercent)
    {
        return value;
    }
    return ScalePercentRoundPositive(value, factor_pct, cap);
}

std::int64_t ScaleBreathValue(std::int64_t value, std::int64_t max_hp,
                              std::int32_t skill_pwr_scaling, std::int32_t magic_int_scaling,
                              bool is_party, ScaleCurve curve, std::int32_t extra_edge_pct,
                              std::int32_t comeback_pct, std::int64_t cap,
                              bool overdrive_scaling) noexcept
{
    if (value <= 0 || max_hp <= 0 || (skill_pwr_scaling == 0 && magic_int_scaling == 0))
    {
        return value;
    }
    const std::int32_t setting = skill_pwr_scaling != 0 ? skill_pwr_scaling : magic_int_scaling;
    const std::int64_t total_pct = EvalBoundedStatBonusPct(
        max_hp, kBreathHpSoftCap, GetScaleCurveProfile(curve).breath_cap_pct, kBreathHpHalfK,
        setting, is_party, curve, extra_edge_pct, comeback_pct, overdrive_scaling);
    return ScalePercentRoundPositive(value, total_pct, cap);
}

std::int64_t ScaleConsumablePool(std::int64_t amount, std::int64_t user_int,
                                 std::int64_t target_max_pool, std::int64_t retail_ref_max,
                                 std::int32_t healing_int_scaling, int curve,
                                 std::int64_t cap) noexcept
{
    if (amount <= 0)
    {
        return amount;
    }
    const bool over_retail = retail_ref_max > 0 && target_max_pool > retail_ref_max;
    if (healing_int_scaling == 0 && !over_retail)
    {
        return amount;
    }
    const std::int64_t ceiling = cap > 0 ? cap : kDamageCapUncapped;
    std::int64_t scaled = amount;
    if (over_retail)
    {
        const double ratio =
            static_cast<double>(target_max_pool) / static_cast<double>(retail_ref_max);
        scaled = EvalCurveFactor(amount, std::sqrt(ratio), ceiling);
    }
    if (healing_int_scaling != 0)
    {
        const auto scale_curve = static_cast<ScaleCurve>(std::clamp(curve, 0, kMaxScaleCurve));
        const double heal_cap = GetScaleCurveProfile(scale_curve).heal_cap_pct;
        const std::int64_t bonus_pct = EvalBoundedStatBonusPct(
            user_int, kHealIntSoftCap, heal_cap, kHealIntHalfK * kConsumableIntScaleFactor,
            healing_int_scaling, false, scale_curve, 0, 0, false);
        scaled = ScalePercentRoundPositive(scaled, bonus_pct, ceiling);
    }
    return ClampScaledResult(scaled, 1, ceiling);
}

std::int64_t ScaleEquipRegen(std::int64_t value, std::int64_t max_hp, std::int32_t field_regen_pct,
                             ScaleCurve curve, int world_tier) noexcept
{
    if (value <= 0 || (field_regen_pct <= 0 && max_hp <= kRetailPoolRefHp &&
                       curve == ScaleCurve::Classic && world_tier <= kWorldTierNeutral))
    {
        return value;
    }
    double factor = GetScaleCurveProfile(curve).regen_mult *
                    EvalDynamicDifficultyCoupling(world_tier, 1, curve).regen_dt_mult;
    if (max_hp > kEquipRegenRefHp)
    {
        factor *= std::sqrt(static_cast<double>(max_hp) / static_cast<double>(kEquipRegenRefHp));
    }
    if (field_regen_pct > 0)
    {
        factor *= 1.0 + (static_cast<double>(field_regen_pct) / static_cast<double>(kPercent));
    }
    return EvalCurveFactor(value, factor, kEquipRegenMax);
}

std::int64_t ScaleFloorDamage(std::int64_t value, std::int64_t max_hp,
                              bool enemy_scaling_active) noexcept
{
    if (value <= 0 || !enemy_scaling_active || max_hp <= kFloorDamageRefHp)
    {
        return value;
    }
    const double factor =
        std::sqrt(static_cast<double>(max_hp) / static_cast<double>(kFloorDamageRefHp));
    return EvalCurveFactor(value, factor, kFloorDamageMax);
}

double WorldTierStatMult(const WorldTierProfile& p, EnemyStatKind kind) noexcept
{
    switch (kind)
    {
    case EnemyStatKind::Hp:
        return p.hp_mult;
    case EnemyStatKind::Ap:
        return p.ap_mult;
    case EnemyStatKind::Defense:
        return p.def_mult;
    case EnemyStatKind::Agility:
        return p.agi_mult;
    case EnemyStatKind::Power:
    case EnemyStatKind::Intelligence:
    default:
        return p.core_mult;
    }
}

std::int64_t ScaleEnemyStat(const EnemyStatScaleRequest& req) noexcept
{
    if (req.at_sentinel || req.value <= 0 || req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return req.value;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_boss = IsBossScaledTarget(req.is_boss, eff_tier, req.tier);
    const bool level_changed = HasLevelChanged(skip_level, req.base_level, req.effective_level);
    const std::int64_t cap = EnemyStatCap(req.kind);
    std::int64_t out = req.value;
    if (level_changed)
    {
        out = ScaleRelativeLevel(out, req.effective_level, req.base_level,
                                 EnemyStatExponentForTier(req.kind, eff_tier), req.curve, 1, cap);
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        out = ApplyEnemyWorldTierStat(out, req, is_boss);
    }
    if (level_changed || req.world_tier != kWorldTierNeutral)
    {
        const double stat_mult = EnemyCurveStatMult(GetScaleCurveProfile(req.curve), req.kind);
        out = stat_mult != 1.0 ? EvalCurveFactor(out, stat_mult, cap) : out;
    }
    if (WantsBossPressure(is_boss, level_changed, req.world_tier, req.kind))
    {
        const double pressure = EffectiveBossPressureMult(req.curve, req.overdrive_scaling);
        out = pressure > 1.0 ? EvalCurveFactor(out, pressure, cap) : out;
    }
    return out;
}

std::int64_t EvalPhysicalDefenderStat(const CombatStatBlock& def) noexcept
{
    if (def.defense <= 0)
    {
        return 0;
    }
    return def.defense + (def.agility / kBreathDefAgiOrLvlWeight);
}

std::int64_t EvalBreathDefenderStat(const CombatStatBlock& def) noexcept
{
    if (def.max_hp <= 0 && def.level <= 0)
    {
        return 0;
    }
    return (def.max_hp / 2) + (def.level * kBreathDefAgiOrLvlWeight);
}

double EvalEnemyDomainWorldTierMult(EnemyScalingDomain domain, int world_tier, int party_avg_level,
                                    int enemy_effective_level, int max_level, bool is_boss,
                                    int boss_scaling_mode, EnemyStatKind stat_kind) noexcept
{
    if (world_tier == kWorldTierNeutral)
    {
        return 1.0;
    }
    const int resolved_party_lvl =
        ResolvePartyAvgLevelForWorldTier(party_avg_level, enemy_effective_level);
    const WorldTierProfile p = EvalWorldTierProfile(world_tier, resolved_party_lvl, max_level);
    switch (domain)
    {
    case EnemyScalingDomain::BaseStatHp:
        return p.hp_mult * BossDragonTrialMult(world_tier, is_boss, boss_scaling_mode);
    case EnemyScalingDomain::BaseStatCombat:
        return p.core_mult *
               BossDragonTrialStatMult(world_tier, is_boss, stat_kind, boss_scaling_mode);
    case EnemyScalingDomain::AbilityOutput:
    case EnemyScalingDomain::HealOutput:
        // Boss Dragon Trial stat bonus and curve boss pressure are already baked into enemy stats
        // via HOOK_ENEMY_STAT; do not re-multiply them on stat-derived ability/heal output.
        return p.ability_mult;
    case EnemyScalingDomain::Economy:
    case EnemyScalingDomain::Reward:
    default:
        return 1.0;
    }
}

std::int64_t ScaleEnemyBaseAbility(const AbilityScaleRequest& req) noexcept
{
    std::int64_t out = ScaleEnemyAbilityPower(
        req.value, req.enemy_base_level, req.enemy_effective_level, static_cast<int>(req.curve),
        static_cast<int>(req.cap), req.is_boss, req.tier, req.boss_scaling_mode);
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double mult = EvalEnemyDomainWorldTierMult(
        EnemyScalingDomain::AbilityOutput, req.world_tier, req.party_avg_level,
        req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
    if (mult != 1.0)
    {
        out = EvalCurveFactor(out, mult, req.cap);
    }
    return out;
}

std::int64_t ScalePartyAbilityByStat(const AbilityScaleRequest& req, std::int64_t atk_stat,
                                     std::int64_t def_stat, std::int64_t soft_cap, double cap_pct,
                                     double half_k, std::int32_t pct) noexcept
{
    const std::int64_t bonus_pct =
        EvalBoundedStatBonusPct(atk_stat, soft_cap, cap_pct, half_k, pct, true, req.curve,
                                req.extra_edge_pct, req.comeback_pct, req.overdrive_scaling);
    const std::int64_t base = ScalePercentRoundPositive(req.value, bonus_pct, req.cap);
    return ApplyOpposedModifier(base, atk_stat, def_stat, pct, req.curve, req.cap);
}

std::int64_t ApplyEnemyOpposedModifier(std::int64_t value, std::int64_t atk_stat,
                                       std::int64_t def_stat, std::int32_t scaling_pct,
                                       ScaleCurve curve, std::int64_t cap,
                                       std::int64_t max_upward_pct) noexcept
{
    const std::int64_t raw_pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    const std::int64_t clamped_pct = std::min(raw_pct, max_upward_pct);
    if (clamped_pct == kPercent)
    {
        return value;
    }
    return ScalePercentRoundPositive(value, clamped_pct, cap);
}

std::int64_t ScaleAbilityDamage(const AbilityScaleRequest& req) noexcept
{
    if (req.value <= 0 || (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return req.value;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
        return ScaleMagicOrDragonAbility(req, profile);
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
        return ScalePhysicalOrHybridAbility(req, profile);
    case AbilityScaleCategory::Breath:
        return ScaleBreathAbility(req);
    case AbilityScaleCategory::DrainHp:
        return ScaleDrainHpAbility(req, profile);
    case AbilityScaleCategory::DrainAp:
        return ScaleDrainApAbility(req, profile);
    case AbilityScaleCategory::PercentHp:
        return ScalePercentHpAbility(req, profile);
    default:
        return req.value;
    }
}

[[nodiscard]] bool ShouldScaleHealAmount(const HealScaleRequest& req) noexcept
{
    if (req.value == 0)
    {
        return false;
    }
    if (req.is_party)
    {
        return req.healing_int_scaling != 0;
    }
    if (req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return false;
    }
    return HasLevelChanged(false, req.enemy_base_level, req.enemy_effective_level) ||
           req.world_tier != kWorldTierNeutral;
}

[[nodiscard]] std::int64_t ScalePartyHealWithTriage(std::int64_t amount,
                                                    const HealScaleRequest& req) noexcept
{
    amount = ScalePartyHealAmount(amount, req);
    if (req.value > 0 && req.allow_triage)
    {
        const std::int64_t triage_pct = EvalTriageUrgencyPct(req.target_hp, req.target_max_hp);
        return triage_pct != kPercent ? ScalePercentRoundPositive(amount, triage_pct, req.cap)
                                      : amount;
    }
    return amount;
}

std::int64_t ScaleHealAmount(const HealScaleRequest& req) noexcept
{
    if (!ShouldScaleHealAmount(req))
    {
        return req.value;
    }
    const bool negative = req.value < 0;
    const std::int64_t raw = AbsDamageClamped(req.value, req.cap);
    const std::int64_t amount =
        req.is_party ? ScalePartyHealWithTriage(raw, req) : ScaleEnemyHealAmount(raw, req);
    return negative ? -amount : amount;
}

std::int64_t ScaleItemEffect(const ItemScaleRequest& req) noexcept
{
    if (req.value == 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    return req.kind == ItemEffectKind::Damage ? ScaleItemDamageEffect(req, src_mult)
                                              : ScaleItemConsumableEffect(req, src_mult);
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
        const std::int32_t party_bonus =
            req.rng_bonus_pct + profile.spell_crit_bonus_pct +
            (HeroicBoostActive(req.curve, req.overdrive_scaling) ? 1 : 0);
        chance += std::min<std::int32_t>(party_bonus, kSpellCritPartyBonusCap);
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
    std::int64_t scaled = ScaleFloorDamage(req.value, req.max_hp, req.enemy_scaling_active);
    if (req.is_party && req.edge_setting_pct != 0)
    {
        scaled = ClampScaledResult(ApplyPartyDrainEdge(scaled, true, req.edge_setting_pct), 1,
                                   kFloorDamageMax);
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
        return ScaleEnemyRewardValue(req);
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
        plan = plan.WithStatAxis(static_cast<double>(req.percent) / static_cast<double>(kPercent));
    }
    if (req.curve_mult != 1.0)
    {
        plan = plan.WithEconomyCurve(req.curve_mult);
    }
    return plan.WithClamp(1, ceiling);
}

std::int64_t ScaleEconomyPrice(const EconomyScaleRequest& req) noexcept
{
    if (req.value <= 0 || (req.percent == kPercent && req.curve_mult == 1.0))
    {
        return req.value;
    }
    return ScalingSystem::ResolveOnce(ScalingSystem::BuildEconomyPlan(req));
}

double EvalLevelRatioMult(int target_level, int base_level, double exponent) noexcept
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

double EvalEnemyAbilityLevelMult(int base_level, int effective_level, bool is_boss,
                                 EnemyEncounterTier tier, int boss_scaling_mode) noexcept
{
    if (base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return 1.0;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(tier, is_boss, boss_scaling_mode, skip_level);
    if (skip_level)
    {
        return 1.0;
    }
    return EvalLevelRatioMult(effective_level, base_level, GetEnemyTierExponents(eff_tier).ability);
}

double EvalEnemyBaseAbilityMult(const AbilityScaleRequest& req) noexcept
{
    const double lvl_mult =
        EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                  req.tier, req.boss_scaling_mode);
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double wt_mult = EvalEnemyDomainWorldTierMult(
        EnemyScalingDomain::AbilityOutput, req.world_tier, req.party_avg_level,
        req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
    return lvl_mult * wt_mult;
}

double EvalAbilityOpposedMult(std::int64_t atk_stat, std::int64_t def_stat,
                              std::int32_t scaling_pct, ScaleCurve curve,
                              std::int64_t max_upward_pct) noexcept
{
    std::int64_t pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    if (max_upward_pct > 0)
    {
        pct = std::min(pct, max_upward_pct);
    }
    return static_cast<double>(pct) / static_cast<double>(kPercent);
}

double EvalPercentMult(std::int64_t pct) noexcept
{
    return static_cast<double>(pct) / static_cast<double>(kPercent);
}

double EvalPartyAbilityStatMult(const AbilityScaleRequest& req, std::int64_t atk_stat,
                                std::int64_t soft_cap, double cap_pct, double half_k,
                                std::int32_t pct) noexcept
{
    return EvalPercentMult(EvalBoundedStatBonusPct(atk_stat, soft_cap, cap_pct, half_k, pct, true,
                                                   req.curve, req.extra_edge_pct, req.comeback_pct,
                                                   req.overdrive_scaling));
}

AbilityPlanRatios EvalPartyPhysRatios(const AbilityScaleRequest& req,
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

AbilityPlanRatios EvalPartyBreathRatios(const AbilityScaleRequest& req,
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

AbilityPlanRatios EvalPartyDrainHpRatios(const AbilityScaleRequest& req,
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

double EvalPartyPercentHpMult(const AbilityScaleRequest& req,
                              const ScaleCurveProfile& profile) noexcept
{
    const bool heroic = HeroicBoostActive(req.curve, req.overdrive_scaling);
    if (req.curve == ScaleCurve::Classic ||
        (req.magic_int_scaling == 0 && req.skill_pwr_scaling == 0 && !heroic))
    {
        return 1.0;
    }
    const std::int32_t bonus =
        profile.percent_hp_bonus_pct + (heroic ? kOverdriveComebackBonusPct : 0);
    return EvalPercentMult(kPercent + bonus);
}

ScalingPlan BuildPartyAbilityPlan(const AbilityScaleRequest& req, ScalingPlan plan) noexcept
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
        ratios.stat_mult = EvalPartyPercentHpMult(req, profile);
        break;
    default:
        break;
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

ScalingPlan BuildEnemyAbilityPlan(const AbilityScaleRequest& req, ScalingPlan plan) noexcept
{
    double ratio = 1.0;
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
    case AbilityScaleCategory::DrainAp:
        ratio = EvalEnemyBaseAbilityMult(req) *
                EvalAbilityOpposedMult(req.attacker.intelligence, req.defender.intelligence,
                                       req.magic_int_scaling, req.curve, kEnemyMagicOpposedMaxPct);
        break;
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
        ratio = 1.0;
        break;
    }
    if (ratio != 1.0)
    {
        plan = plan.WithStatAxis(ratio);
    }
    return plan;
}

ScalingPlan ScalingSystem::BuildAbilityPlan(const AbilityScaleRequest& req,
                                            bool absorbed_element) noexcept
{
    const bool enemy_stats_baked = !req.is_party;
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = absorbed_element ? OutcomeKind::AbsorbedElement : OutcomeKind::Damage,
        .is_party = req.is_party,
        .enemy_stats_scaled = enemy_stats_baked,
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

namespace
{
[[nodiscard]] ScalingPlan BuildEnemyHealPlan(const HealScaleRequest& req, ScalingPlan plan) noexcept
{
    const double lvl_mult =
        EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                  req.tier, req.boss_scaling_mode);
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double wt_mult = EvalEnemyDomainWorldTierMult(
        EnemyScalingDomain::HealOutput, req.world_tier, req.party_avg_level,
        req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
    const double ratio = lvl_mult * wt_mult;
    return ratio != 1.0 ? plan.WithStatAxis(ratio) : plan;
}

[[nodiscard]] ScalingPlan BuildPartyHealPlan(const HealScaleRequest& req, bool restore_ap,
                                             ScalingPlan plan) noexcept
{
    if (req.healing_int_scaling == 0)
    {
        return plan;
    }
    const double bonus_mult = EvalPercentMult(EvalBoundedStatBonusPct(
        req.caster_int, kHealIntSoftCap, GetScaleCurveProfile(req.curve).heal_cap_pct,
        kHealIntHalfK, req.healing_int_scaling, true, req.curve, req.extra_edge_pct,
        req.comeback_pct, req.overdrive_scaling));
    const double dt_mult =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
    plan = bonus_mult != 1.0 ? plan.WithStatAxis(bonus_mult) : plan;
    plan = dt_mult != 1.0 ? plan.WithCurveEdge(dt_mult) : plan;
    if (req.value > 0 && !restore_ap && req.allow_triage)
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
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    const std::int64_t atk_stat = req.source == ItemUseSource::WeaponEffect
                                      ? std::max(req.user_int, req.user_pwr / 2)
                                      : req.user_int;
    double stat_mult = EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level,
                                                 req.is_boss, req.tier, req.boss_scaling_mode);
    if (req.magic_int_scaling != 0)
    {
        stat_mult *= EvalPercentMult(ScaleCombatPercentWithCurve(
            atk_stat, kMagicIntSoftCap, kMagicIntDivisor, req.magic_int_scaling, req.is_party,
            req.curve, req.extra_edge_pct, req.comeback_pct, 1, req.overdrive_scaling));
        if (req.is_party)
        {
            const double od_mult = HeroicBoostActive(req.curve, req.overdrive_scaling)
                                       ? kOverdriveBossPressureMult
                                       : 1.0;
            stat_mult *= src_mult * od_mult;
        }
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
        base_mult *= EvalLevelRatioMult(req.effective_level, req.base_level,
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
        const int resolved_party_lvl =
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
        const WorldTierProfile p =
            EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level);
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

double EvalConsumablePoolMult(const ItemScaleRequest& req,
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
        mult *= EvalPercentMult(
            EvalBoundedStatBonusPct(req.user_int, kHealIntSoftCap, profile.heal_cap_pct,
                                    kHealIntHalfK * kConsumableIntScaleFactor,
                                    req.healing_int_scaling, false, req.curve, 0, 0, false));
    }
    return mult;
}

ScalingPlan BuildConsumableItemPlan(const ItemScaleRequest& req, ScalingPlan plan) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double combined_delta = EvalConsumablePoolMult(req, profile) - 1.0;
    if (!req.is_party || req.healing_int_scaling == 0)
    {
        const double non_party_mult = std::max(kConsumableFloor, 1.0 + combined_delta);
        return non_party_mult != 1.0 ? plan.WithStatAxis(non_party_mult) : plan;
    }
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    const std::int32_t edge =
        ResolvePartyEdgePct(req.curve, req.healing_int_scaling, req.overdrive_scaling,
                            req.extra_edge_pct, req.comeback_pct);
    const double edge_frac =
        edge > 0 ? (static_cast<double>(edge) / static_cast<double>(kPercent)) : 0.0;
    const double stat_mult =
        std::max(kConsumableFloor, 1.0 + combined_delta + edge_frac + (src_mult - 1.0));
    const double diff_mult =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
    plan = diff_mult != 1.0 ? plan.WithCurveEdge(diff_mult) : plan;
    if (req.kind == ItemEffectKind::HealHp)
    {
        const double triage_mult =
            EvalPercentMult(EvalTriageUrgencyPct(req.target_hp, req.target_max_pool));
        plan = triage_mult != 1.0 ? plan.WithTriage(triage_mult) : plan;
    }
    return stat_mult != 1.0 ? plan.WithStatAxis(stat_mult) : plan;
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
    if (req.kind != ItemEffectKind::Damage)
    {
        return BuildConsumableItemPlan(req, plan);
    }
    return BuildDamageItemPlan(req, plan);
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
        base_mult *= EvalLevelRatioMult(req.effective_level, req.base_level,
                                        EnemyStatExponentForTier(req.kind, eff_tier));
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        base_mult *= EvalEnemyWorldTierStatMult(req, is_boss);
    }
    plan = base_mult != 1.0 ? plan.WithBaseTier(base_mult) : plan;
    if (WantsBossPressure(is_boss, level_changed, req.world_tier, req.kind))
    {
        const double pressure = EffectiveBossPressureMult(req.curve, req.overdrive_scaling);
        plan = pressure > 1.0 ? plan.WithBossPressure(pressure) : plan;
    }
    return plan;
}

std::uint32_t EvalPostTableExp(int row_index, int vanilla_rows, std::uint64_t base,
                               std::uint64_t step, std::uint64_t ceiling, ScaleCurve curve) noexcept
{
    const auto k = static_cast<std::uint64_t>(std::max(0, row_index - (vanilla_rows - 1)));
    const std::uint64_t max_u32 = std::min<std::uint64_t>(ceiling, UINT32_MAX);
    if (curve == ScaleCurve::Classic)
    {
        if (step > 0U && k > (ceiling > base ? (ceiling - base) / step : 0U))
        {
            return static_cast<std::uint32_t>(max_u32);
        }
        return static_cast<std::uint32_t>(std::min<std::uint64_t>({base + (step * k), max_u32}));
    }
    const double exp = GetScaleCurveProfile(curve).post_table_exp;
    const double extra = static_cast<double>(step) * std::pow(static_cast<double>(k), exp);
    const double total = static_cast<double>(base) + extra;
    const double limit = static_cast<double>(std::min<std::uint64_t>(ceiling, UINT32_MAX));
    if (!std::isfinite(total) || total >= limit)
    {
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(ceiling, UINT32_MAX));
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
    if (!is_party_attacker || curve == ScaleCurve::Classic || element_dmg_mod <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    std::int64_t mult_pct = kPercent;
    if (element_dmg_mod > kPercent && profile.weakness_mult > 1.0)
    {
        mult_pct = std::clamp<std::int64_t>(
            std::llround(static_cast<double>(kPercent) * profile.weakness_mult), kPercent,
            kWeakBonusCapPct);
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
