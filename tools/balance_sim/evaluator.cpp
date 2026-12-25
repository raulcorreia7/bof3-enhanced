#include "evaluator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace balance_sim
{
namespace
{

namespace rd = runtime::detail;

constexpr double kMinDamage = 1.0;
constexpr double kPercentD = 100.0;
constexpr double kMinCombatModFloor = 0.25;
constexpr int kDefaultPlayerSoftCap = 99;
constexpr int kMagicIntSoftCap = 99;
constexpr double kMagicIntHalfK = 220.0;
constexpr int kMinEffectiveStat = 1;
constexpr int kFormationOffenseSlot = 0;

// Combine orthogonal combat modifiers additively (matching ScalingSystem::ResolveOnce in #214).
double CombineAdditiveCombatMult(double stat_ratio_mult, double curve_edge_mult,
                                 double formation_mult, double elemental_mult) noexcept
{
    if (stat_ratio_mult == 0.0 || curve_edge_mult == 0.0 || formation_mult == 0.0 ||
        elemental_mult == 0.0)
    {
        return 0.0;
    }
    const double raw = 1.0 + (stat_ratio_mult - 1.0) + (curve_edge_mult - 1.0) +
                       (formation_mult - 1.0) + (elemental_mult - 1.0);
    return std::max(kMinCombatModFloor, raw);
}

rd::ScaleCurve ToCurveEnum(int curve) noexcept
{
    return static_cast<rd::ScaleCurve>(std::clamp(curve, 0, rd::kMaxScaleCurve));
}

int ClampStat(double value, int max_val) noexcept
{
    return std::clamp(static_cast<int>(std::llround(value)), kMinEffectiveStat, max_val);
}

std::array<double, 6> InterpolateGrowth(const CharacterSpec& character, int level,
                                        const std::vector<int>& checkpoints)
{
    std::array<double, 6> gains{};
    if (character.growth.empty() || checkpoints.empty())
    {
        return gains;
    }
    const int lv = std::max(1, level);
    const std::size_t n = std::min(character.growth.size(), checkpoints.size());
    if (lv <= checkpoints[0])
    {
        const double frac =
            static_cast<double>(lv - 1) / static_cast<double>(std::max(1, checkpoints[0] - 1));
        for (std::size_t i = 0; i < 6; ++i)
        {
            gains[i] = static_cast<double>(character.growth[0][i]) * frac;
        }
        return gains;
    }
    for (std::size_t k = 1; k < n; ++k)
    {
        if (lv <= checkpoints[k])
        {
            const double span =
                static_cast<double>(std::max(1, checkpoints[k] - checkpoints[k - 1]));
            const double frac = static_cast<double>(lv - checkpoints[k - 1]) / span;
            for (std::size_t i = 0; i < 6; ++i)
            {
                const double lo = static_cast<double>(character.growth[k - 1][i]);
                const double hi = static_cast<double>(character.growth[k][i]);
                gains[i] = lo + ((hi - lo) * frac);
            }
            return gains;
        }
    }
    const double extra = static_cast<double>(lv - checkpoints[n - 1]);
    for (std::size_t i = 0; i < 6; ++i)
    {
        gains[i] = static_cast<double>(character.growth[n - 1][i]) + (character.tail49[i] * extra);
    }
    return gains;
}

double ScaleEnemyComponent(double base_value, double ratio, double exponent, double mult) noexcept
{
    return base_value * std::pow(ratio, exponent) * mult;
}

} // namespace

StatBlock ComputePlayerStats(const CharacterSpec& character, int level, const MasterSpec& master,
                             const FormSpec& form, int curve, [[maybe_unused]] int player_stat_pct,
                             const std::vector<int>& checkpoints, int world_tier)
{
    const auto profile = rd::GetScaleCurveProfile(ToCurveEnum(curve));
    const auto wt = rd::EvalWorldTierProfile(world_tier, level, rd::kMaxLevelUnlocked);
    const double growth_mult =
        static_cast<double>(profile.player_growth_pct + wt.party_growth_bonus_pct) / kPercentD;
    const double levels_gained = static_cast<double>(std::max(0, level - 1));
    const std::array<double, 6> gains = InterpolateGrowth(character, level, checkpoints);

    // Keep raw player stats 100% faithful to retail growth + WorldTier/Curve growth bonus
    // (player_stat_pct is a combat scaling slider, NOT a raw stat multiplier!).
    const double hp = (static_cast<double>(character.base.hp) + (gains[0] * growth_mult) +
                       (master.hp_delta * levels_gained)) *
                      form.hp_mult;
    const double ap = static_cast<double>(character.base.ap) + (gains[1] * growth_mult) +
                      (master.ap_delta * levels_gained);
    const double pwr = (static_cast<double>(character.base.pwr) + (gains[2] * growth_mult) +
                        (master.pwr_delta * levels_gained)) *
                       form.pwr_mult;
    const double def = (static_cast<double>(character.base.def) + (gains[3] * growth_mult) +
                        (master.def_delta * levels_gained)) *
                       form.def_mult;
    const double agi = (static_cast<double>(character.base.agi) + (gains[4] * growth_mult) +
                        (master.agi_delta * levels_gained)) *
                       form.agi_mult;
    const double intel = (static_cast<double>(character.base.intel) + (gains[5] * growth_mult) +
                          (master.int_delta * levels_gained)) *
                         form.int_mult;

    return StatBlock{
        .hp = ClampStat(hp, 9999),
        .ap = ClampStat(ap, 9999),
        .pwr = ClampStat(pwr, 999),
        .def = ClampStat(def, 999),
        .agi = ClampStat(agi, 999),
        .intel = ClampStat(intel, 999),
        .acc = character.base.acc,
        .eva = character.base.eva,
        .crit = character.base.crit,
    };
}

ScaledEnemy ComputeScaledEnemy(const EnemySpec& enemy, int target_level, int world_tier,
                               int boss_mode, int curve, int enemy_stat_pct, int max_level)
{
    const auto tier = static_cast<rd::EnemyEncounterTier>(std::clamp(enemy.tier, 0, 4));
    bool skip_level = false;
    const rd::EnemyEncounterTier resolved =
        rd::EffectiveEnemyTierForScaling(tier, false, boss_mode, skip_level);
    const rd::EnemyTierExponents exps = rd::GetEnemyTierExponents(resolved);
    const rd::WorldTierProfile wt = rd::EvalWorldTierProfile(world_tier, target_level, max_level);
    const auto profile = rd::GetScaleCurveProfile(ToCurveEnum(curve));
    const double slider = static_cast<double>(std::max(1, enemy_stat_pct)) / kPercentD;

    double ratio = 1.0;
    if (!skip_level)
    {
        const double num = rd::EvalEffectiveGrowthLevel(static_cast<double>(target_level));
        const double den =
            rd::EvalEffectiveGrowthLevel(static_cast<double>(std::max(1, enemy.base_level)));
        ratio = num / std::max(1.0, den);
    }

    const double core_mult = profile.enemy_stat_mult * slider;
    const double hp_mult = wt.hp_mult * profile.enemy_hp_mult * core_mult;
    const double def_mult = wt.def_mult * profile.enemy_def_mult * core_mult;
    const double rew_mult = profile.enemy_reward_mult;
    const int hp = (enemy.base.hp == rd::kEnemyHpSentinel)
                       ? rd::kEnemyHpSentinel
                       : ClampStat(ScaleEnemyComponent(enemy.base.hp, ratio, exps.hp, hp_mult),
                                   rd::kEnemyHpCap);
    const int ap = (enemy.base.ap == rd::kEnemyApSentinel)
                       ? rd::kEnemyApSentinel
                       : std::clamp(static_cast<int>(std::llround(ScaleEnemyComponent(
                                        enemy.base.ap, ratio, exps.ap, wt.ap_mult))),
                                    0, rd::kEnemyApCap);

    return ScaledEnemy{
        .tier = enemy.tier,
        .effective_level = skip_level ? enemy.base_level : target_level,
        .stats =
            StatBlock{
                .hp = hp,
                .ap = ap,
                .pwr = ClampStat(ScaleEnemyComponent(enemy.base.pwr, ratio, exps.power,
                                                     wt.core_mult * core_mult),
                                 999),
                .def = ClampStat(ScaleEnemyComponent(enemy.base.def, ratio, exps.defense, def_mult),
                                 999),
                .agi = ClampStat(ScaleEnemyComponent(enemy.base.agi, ratio, exps.agility,
                                                     wt.agi_mult * core_mult),
                                 999),
                .intel = ClampStat(ScaleEnemyComponent(enemy.base.intel, ratio, exps.intelligence,
                                                       wt.core_mult * core_mult),
                                   999),
                .acc = enemy.base.acc,
                .eva = enemy.base.eva,
            },
        .spell = ClampStat(ScaleEnemyComponent(enemy.spell, ratio, exps.ability, wt.ability_mult),
                           rd::kEnemyHpCap),
        .breath = ClampStat(ScaleEnemyComponent(enemy.breath, ratio, exps.ability, wt.ability_mult),
                            rd::kEnemyHpCap),
        .exp = std::clamp(static_cast<int>(std::llround(ScaleEnemyComponent(
                              enemy.exp, ratio, rd::kEnemyExpExponent, wt.exp_mult * rew_mult))),
                          0, rd::kEnemyExpCap),
        .zenny =
            std::clamp(static_cast<int>(std::llround(ScaleEnemyComponent(
                           enemy.zenny, ratio, rd::kEnemyZennyExponent, wt.zenny_mult * rew_mult))),
                       0, rd::kEnemyZennyCap),
        .is_undead = enemy.is_undead,
    };
}

int EvalPlayerPhysicalDamage(const StatBlock& attacker, const ScaledEnemy& enemy, int curve,
                             int formation_id, int slot, int skill_pct, bool is_dragon,
                             int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto profile = rd::GetScaleCurveProfile(c);
    const auto wt =
        rd::EvalWorldTierProfile(world_tier, enemy.effective_level, rd::kMaxLevelUnlocked);
    const double base_raw = std::max(kMinDamage, static_cast<double>(attacker.pwr) -
                                                     (static_cast<double>(enemy.stats.def) * 0.5));
    const double skill_mult = static_cast<double>(std::max(1, skill_pct)) / kPercentD;
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    const double bonus_pct = slider > 0
                                 ? static_cast<double>(rd::EvalBoundedStatBonusPct(
                                       attacker.pwr, kDefaultPlayerSoftCap, profile.skill_cap_pct,
                                       rd::kSkillPwrHalfK, slider, true, c, false))
                                 : kPercentD;
    const double opp_pct = slider > 0 ? static_cast<double>(rd::EvalOpposedFactorPct(
                                            attacker.pwr, enemy.stats.def, slider, c))
                                      : kPercentD;
    const double form_pct = static_cast<double>(rd::EvalFormationCurveBonusPct(
        formation_id, slot, true, rd::FormationBonusKind::Offense, c));
    const double elem_pct = static_cast<double>(
        rd::EvalElementalPropertyScalePct(100, true, enemy.is_undead, is_dragon, c));
    const double combat_mult =
        CombineAdditiveCombatMult((bonus_pct / kPercentD) * wt.party_offense_mult,
                                  opp_pct / kPercentD, form_pct / kPercentD, elem_pct / kPercentD);
    const double dmg = base_raw * skill_mult * combat_mult;
    return std::clamp(static_cast<int>(std::llround(dmg)), 1, rd::kEnemyHpCap);
}

int EvalPlayerSpellDamage(const StatBlock& caster, const ScaledEnemy& enemy, const SpellSpec& spell,
                          int curve, int formation_id, int slot, int world_tier,
                          int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto profile = rd::GetScaleCurveProfile(c);
    const auto wt =
        rd::EvalWorldTierProfile(world_tier, enemy.effective_level, rd::kMaxLevelUnlocked);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    const double bonus_pct = slider > 0 ? static_cast<double>(rd::EvalBoundedStatBonusPct(
                                              caster.intel, kMagicIntSoftCap, profile.magic_cap_pct,
                                              kMagicIntHalfK, slider, true, c, false))
                                        : kPercentD;
    const double opp_pct = slider > 0 ? static_cast<double>(rd::EvalOpposedFactorPct(
                                            caster.intel, enemy.stats.intel, slider, c))
                                      : kPercentD;
    const double form_pct = static_cast<double>(
        rd::EvalFormationCurveBonusPct(formation_id, slot, true, rd::FormationBonusKind::Magic, c));
    const double elem_scale_pct = static_cast<double>(rd::EvalElementalPropertyScalePct(
        spell.elem_mod_pct, true, enemy.is_undead, spell.is_dragon, c));
    const double raw = static_cast<double>(std::max(1, spell.base_value));
    const double combat_mult = CombineAdditiveCombatMult(
        (bonus_pct / kPercentD) * wt.party_offense_mult, opp_pct / kPercentD, form_pct / kPercentD,
        elem_scale_pct / kPercentD);
    const double dmg = raw * (static_cast<double>(spell.elem_mod_pct) / kPercentD) * combat_mult;
    return std::clamp(static_cast<int>(std::llround(dmg)), 1, rd::kEnemyHpCap);
}

int EvalEnemyHitDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                       int formation_id, int slot, double dmg_taken_mult, int party_edge_pct,
                       int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto wt =
        rd::EvalWorldTierProfile(world_tier, enemy.effective_level, rd::kMaxLevelUnlocked);
    const double base_raw = std::max(kMinDamage, static_cast<double>(enemy.stats.pwr) -
                                                     (static_cast<double>(defender.def) * 0.75));
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    const double opp_pct =
        slider > 0 ? static_cast<double>(std::min<std::int64_t>(
                         100, rd::EvalOpposedFactorPct(enemy.stats.pwr, defender.def, slider, c)))
                   : kPercentD;
    const double form_pct = static_cast<double>(rd::EvalFormationCurveBonusPct(
        formation_id, slot, true, rd::FormationBonusKind::Defense, c));
    const int clamped_edge = std::clamp(party_edge_pct, 0, rd::kPartyEdgeHardCapPct);
    const double edge_mult = 1.0 - (static_cast<double>(clamped_edge) / kPercentD);
    const double combat_mult =
        CombineAdditiveCombatMult((opp_pct / kPercentD) / std::max(0.1, wt.party_defense_mult),
                                  edge_mult, form_pct / kPercentD, 1.0);
    const double dmg = base_raw * dmg_taken_mult * combat_mult;
    return std::clamp(static_cast<int>(std::llround(dmg)), 1, rd::kEnemyHpCap);
}

int EvalEnemySpellDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                         int formation_id, int slot, double dmg_taken_mult, int party_edge_pct,
                         int world_tier, int stat_scaling_pct)
{
    const int raw_ability = std::max(enemy.spell, enemy.breath);
    if (raw_ability <= 0)
    {
        return 0;
    }
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto wt =
        rd::EvalWorldTierProfile(world_tier, enemy.effective_level, rd::kMaxLevelUnlocked);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    const double opp_pct =
        slider > 0
            ? static_cast<double>(std::min<std::int64_t>(
                  100, rd::EvalOpposedFactorPct(enemy.stats.intel, defender.intel, slider, c)))
            : kPercentD;
    const double form_pct = static_cast<double>(rd::EvalFormationCurveBonusPct(
        formation_id, slot, true, rd::FormationBonusKind::Defense, c));
    const int clamped_edge = std::clamp(party_edge_pct, 0, rd::kPartyEdgeHardCapPct);
    const double edge_mult = 1.0 - (static_cast<double>(clamped_edge) / kPercentD);
    const double combat_mult =
        CombineAdditiveCombatMult((opp_pct / kPercentD) / std::max(0.1, wt.party_defense_mult),
                                  edge_mult, form_pct / kPercentD, 1.0);
    const double base_raw = std::max(kMinDamage, static_cast<double>(raw_ability) -
                                                     (static_cast<double>(defender.intel) * 0.25));
    const double dmg = base_raw * dmg_taken_mult * combat_mult;
    return std::clamp(static_cast<int>(std::llround(dmg)), 1, rd::kEnemyHpCap);
}

int EvalHealAmount(const StatBlock& healer, int base_heal, int curve, int formation_id, int slot,
                   int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto profile = rd::GetScaleCurveProfile(c);
    const auto ddc = rd::EvalDynamicDifficultyCoupling(world_tier, 1, c);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    const double bonus_pct = slider > 0 ? static_cast<double>(rd::EvalBoundedStatBonusPct(
                                              healer.intel, kMagicIntSoftCap, profile.heal_cap_pct,
                                              kMagicIntHalfK, slider, true, c, false))
                                        : kPercentD;
    const double form_pct = static_cast<double>(
        rd::EvalFormationCurveBonusPct(formation_id, slot == kFormationOffenseSlot ? 2 : slot, true,
                                       rd::FormationBonusKind::Heal, c));
    const double combat_mult = CombineAdditiveCombatMult(bonus_pct / kPercentD, ddc.heal_item_mult,
                                                         form_pct / kPercentD, 1.0);
    const double heal = static_cast<double>(std::max(1, base_heal)) * combat_mult;
    return std::clamp(static_cast<int>(std::llround(heal)), 1, 9999);
}

int EvalDragonUptimeTurns(const StatBlock& stats, const FormSpec& form, int curve, int world_tier)
{
    if (form.upkeep_ap <= 0)
    {
        return 99;
    }
    const auto profile = rd::GetScaleCurveProfile(ToCurveEnum(curve));
    const auto wt = rd::EvalWorldTierProfile(world_tier);
    const double ap_mult = profile.dragon_ap_mult * wt.party_ap_cost_mult;
    const double upkeep = std::max(1.0, static_cast<double>(form.upkeep_ap) * ap_mult);
    const double init_cost = static_cast<double>(form.init_ap) * ap_mult;
    const double remaining = static_cast<double>(stats.ap) - init_cost;
    if (remaining < 0.0)
    {
        return 0;
    }
    return 1 + static_cast<int>(std::floor(remaining / upkeep));
}

double EvalSweetSpotScore(double mean_htk, double target_htk, double squishy_ttd, double min_ttd,
                          double mean_heal_pct, double edge_pct, const TargetBands& bands)
{
    const double htk_pen = std::min(40.0, std::abs(mean_htk - target_htk) * 4.5);
    const double ttd_pen = (squishy_ttd >= min_ttd) ? 0.0 : ((min_ttd - squishy_ttd) * 20.0);
    const double heal_pen =
        (mean_heal_pct >= bands.min_heal_pct) ? 0.0 : ((bands.min_heal_pct - mean_heal_pct) * 0.8);
    const double edge_mid = 0.5 * (bands.balanced_edge_min_pct + bands.balanced_edge_max_pct);
    const double edge_pen = std::min(20.0, std::abs(edge_pct - edge_mid) * 1.2);
    return std::clamp(100.0 - htk_pen - ttd_pen - heal_pen - edge_pen, 0.0, 100.0);
}

bool CheckFairnessGuardrails(double squishy_ttd, double min_ttd, double mean_heal_pct,
                             int one_dmg_walls, int overflow_count, int dragon_underflows,
                             const TargetBands& bands)
{
    return squishy_ttd >= min_ttd && mean_heal_pct >= bands.min_heal_pct && one_dmg_walls == 0 &&
           overflow_count == 0 && dragon_underflows == 0;
}

} // namespace balance_sim
