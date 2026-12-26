#include "evaluator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace balance_sim
{
namespace
{

namespace rd = scaling;

constexpr double kPercentD = 100.0;
constexpr int kMinEffectiveStat = 1;
constexpr int kFormationOffenseSlot = 0;

rd::ScaleCurve ToCurveEnum(int curve) noexcept
{
    return static_cast<rd::ScaleCurve>(std::clamp(curve, 0, rd::kMaxScaleCurve));
}

int ClampStat(double value, int max_val) noexcept
{
    return std::clamp(static_cast<int>(std::llround(value)), kMinEffectiveStat, max_val);
}

rd::CombatStatBlock ToCombatStats(const StatBlock& s, int level) noexcept
{
    return rd::CombatStatBlock{
        .max_hp = s.hp,
        .max_ap = s.ap,
        .power = s.pwr,
        .defense = s.def,
        .agility = s.agi,
        .intelligence = s.intel,
        .level = level,
    };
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

} // namespace

StatBlock ComputePlayerStats(const CharacterSpec& character, int level, const MasterSpec& master,
                             const FormSpec& form, int curve, [[maybe_unused]] int player_stat_pct,
                             const std::vector<int>& checkpoints, int world_tier)
{
    const auto& profile = rd::ActiveScalingConfig().Curve(ToCurveEnum(curve));
    const auto wt = rd::EvalWorldTierProfile(world_tier, level, rd::kMaxLevelUnlocked);
    const double growth_mult =
        static_cast<double>(profile.player_growth_pct + wt.party_growth_bonus_pct) / kPercentD;
    const double levels_gained = static_cast<double>(std::max(0, level - 1));
    const std::array<double, 6> gains = InterpolateGrowth(character, level, checkpoints);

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
    const bool is_boss = rd::IsBossEncounterTier(tier);
    const rd::ScaleCurve c = ToCurveEnum(curve);
    bool skip_level = false;
    (void)rd::EffectiveEnemyTierForScaling(tier, is_boss, boss_mode, skip_level);
    const int eff_level = skip_level ? enemy.base_level : target_level;
    const double slider = static_cast<double>(std::max(1, enemy_stat_pct)) / kPercentD;

    auto scale_stat = [&](rd::EnemyStatKind kind, int base_val, bool at_sentinel) -> int
    {
        if (at_sentinel || base_val <= 0)
        {
            return base_val;
        }
        const std::int64_t scaled = rd::ScaleEnemyStat({
            .value = base_val,
            .kind = kind,
            .base_level = enemy.base_level,
            .effective_level = eff_level,
            .world_tier = world_tier,
            .curve = c,
            .at_sentinel = at_sentinel,
            .is_boss = is_boss,
            .tier = tier,
            .boss_scaling_mode = boss_mode,
            .party_avg_level = target_level,
            .max_level = max_level,
        });
        if (slider != 1.0)
        {
            const std::int64_t cap = rd::EnemyStatCap(kind);
            return static_cast<int>(rd::SafeScale(scaled, slider, 1, cap));
        }
        return static_cast<int>(scaled);
    };

    const int hp =
        scale_stat(rd::EnemyStatKind::Hp, enemy.base.hp, enemy.base.hp >= rd::kEnemyHpSentinel);
    const int ap =
        scale_stat(rd::EnemyStatKind::Ap, enemy.base.ap, enemy.base.ap >= rd::kEnemyApSentinel);
    const int pwr = scale_stat(rd::EnemyStatKind::Power, enemy.base.pwr, false);
    const int def = scale_stat(rd::EnemyStatKind::Defense, enemy.base.def, false);
    const int agi = scale_stat(rd::EnemyStatKind::Agility, enemy.base.agi, false);
    const int intel = scale_stat(rd::EnemyStatKind::Intelligence, enemy.base.intel, false);

    const auto exp = static_cast<int>(rd::ScaleReward({
        .kind = rd::RewardKind::EnemyExp,
        .value = enemy.exp,
        .factor = rd::kPercent,
        .base_level = enemy.base_level,
        .effective_level = eff_level,
        .world_tier = world_tier,
        .curve = c,
        .is_boss = is_boss,
        .tier = tier,
        .boss_scaling_mode = boss_mode,
        .party_avg_level = target_level,
        .max_level = max_level,
    }));
    const auto zenny = static_cast<int>(rd::ScaleReward({
        .kind = rd::RewardKind::EnemyZenny,
        .value = enemy.zenny,
        .factor = rd::kPercent,
        .base_level = enemy.base_level,
        .effective_level = eff_level,
        .world_tier = world_tier,
        .curve = c,
        .is_boss = is_boss,
        .tier = tier,
        .boss_scaling_mode = boss_mode,
        .party_avg_level = target_level,
        .max_level = max_level,
    }));

    return ScaledEnemy{
        .tier = enemy.tier,
        .base_level = enemy.base_level,
        .effective_level = eff_level,
        .base_hp = std::max(1, enemy.base.hp),
        .stats =
            StatBlock{
                .hp = hp,
                .ap = ap,
                .pwr = pwr,
                .def = def,
                .agi = agi,
                .intel = intel,
                .acc = enemy.base.acc,
                .eva = enemy.base.eva,
            },
        .spell = enemy.spell,
        .breath = enemy.breath,
        .exp = exp,
        .zenny = zenny,
        .is_undead = enemy.is_undead,
    };
}

int EvalPlayerPhysicalDamage(const StatBlock& attacker, const ScaledEnemy& enemy, int curve,
                             int formation_id, int slot, int skill_pct, bool is_dragon,
                             int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const std::int64_t retail_base =
        std::max<std::int64_t>(1, rd::EvalRetailPhysicalDamage(attacker.pwr, enemy.stats.def));
    const std::int64_t base_val =
        rd::SafeScale(retail_base, static_cast<double>(std::max(1, skill_pct)) / kPercentD, 1,
                      rd::kDamageCapUncapped);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = base_val,
        .category = rd::AbilityScaleCategory::PhysicalAttack,
        .attacker = ToCombatStats(attacker, enemy.effective_level),
        .defender = ToCombatStats(enemy.stats, enemy.effective_level),
        .skill_pwr_scaling = slider,
        .world_tier = world_tier,
        .is_party = true,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Offense, c)) /
                             kPercentD;
    const double elem_mult = static_cast<double>(rd::EvalElementalPropertyScalePct(
                                 100, true, enemy.is_undead, is_dragon, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    if (elem_mult != 1.0)
    {
        plan = plan.WithElemental(elem_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalPlayerSpellDamage(const StatBlock& caster, const ScaledEnemy& enemy, const SpellSpec& spell,
                          int curve, int formation_id, int slot, int world_tier,
                          int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const std::int64_t retail_base = std::max<std::int64_t>(
        1, rd::EvalRetailMagicDamage(std::max(1, spell.base_value), caster.intel, enemy.stats.intel,
                                     rd::kRetailNeutralVarianceIndex, spell.elem_mod_pct));
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = retail_base,
        .category = spell.is_dragon ? rd::AbilityScaleCategory::Dragon
                                    : rd::AbilityScaleCategory::MagicAttack,
        .attacker = ToCombatStats(caster, enemy.effective_level),
        .defender = ToCombatStats(enemy.stats, enemy.effective_level),
        .magic_int_scaling = slider,
        .world_tier = world_tier,
        .is_party = true,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Magic, c)) /
                             kPercentD;
    const double elem_mult = static_cast<double>(rd::EvalElementalPropertyScalePct(
                                 spell.elem_mod_pct, true, enemy.is_undead, spell.is_dragon, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    if (elem_mult != 1.0)
    {
        plan = plan.WithElemental(elem_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalEnemyHitDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                       int formation_id, int slot, double dmg_taken_mult,
                       [[maybe_unused]] int party_edge_pct, int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto tier = static_cast<rd::EnemyEncounterTier>(std::clamp(enemy.tier, 0, 4));
    const std::int64_t retail_base =
        std::max<std::int64_t>(1, rd::EvalRetailPhysicalDamage(enemy.stats.pwr, defender.def));
    const std::int64_t base_val =
        rd::SafeScale(retail_base, std::max(0.1, dmg_taken_mult), 1, rd::kDamageCapUncapped);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = base_val,
        .category = rd::AbilityScaleCategory::PhysicalAttack,
        .attacker = ToCombatStats(enemy.stats, enemy.effective_level),
        .defender = ToCombatStats(defender, enemy.effective_level),
        .skill_pwr_scaling = slider,
        .enemy_base_level = enemy.base_level,
        .enemy_effective_level = enemy.effective_level,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = rd::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = rd::kBossScalingTiered,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Defense, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalEnemySpellDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                         int formation_id, int slot, double dmg_taken_mult,
                         [[maybe_unused]] int party_edge_pct, int world_tier, int stat_scaling_pct)
{
    if (enemy.spell <= 0)
    {
        return 0;
    }
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto tier = static_cast<rd::EnemyEncounterTier>(std::clamp(enemy.tier, 0, 4));
    // config.toml stores pre-mitigated expected spell values; convert to retail
    // Battle_RollActionDamage base power (~0.55x) before applying EvalRetailMagicDamage's (INT +
    // 100)/100 multiplier.
    const std::int64_t retail_power =
        std::max<std::int64_t>(1, std::llround(static_cast<double>(enemy.spell) * 0.55));
    const std::int64_t retail_base = std::max<std::int64_t>(
        1, rd::EvalRetailMagicDamage(retail_power, enemy.stats.intel, defender.intel));
    const std::int64_t base_val =
        rd::SafeScale(retail_base, std::max(0.1, dmg_taken_mult), 1, rd::kDamageCapUncapped);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = base_val,
        .category = rd::AbilityScaleCategory::MagicAttack,
        .attacker = ToCombatStats(enemy.stats, enemy.effective_level),
        .defender = ToCombatStats(defender, enemy.effective_level),
        .magic_int_scaling = slider,
        .enemy_base_level = enemy.base_level,
        .enemy_effective_level = enemy.effective_level,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = rd::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = rd::kBossScalingTiered,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Defense, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalEnemyBreathDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                          int formation_id, int slot, double dmg_taken_mult, int world_tier,
                          int stat_scaling_pct)
{
    if (enemy.breath <= 0)
    {
        return 0;
    }
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto tier = static_cast<rd::EnemyEncounterTier>(std::clamp(enemy.tier, 0, 4));
    // Retail Battle_RollHPDamage derives breath damage from caster's scaled enemy.hp, reduced by
    // elemental resistance (~0.55x effective base vs config.toml's unmitigated breath column).
    const double hp_ratio = static_cast<double>(std::max(1, enemy.stats.hp)) /
                            static_cast<double>(std::max(1, enemy.base_hp));
    const std::int64_t base_breath =
        std::max<std::int64_t>(1, std::llround(static_cast<double>(enemy.breath) * 0.55));
    const std::int64_t retail_base =
        rd::SafeScale(base_breath, hp_ratio, 1, rd::kDamageCapUncapped);
    const std::int64_t base_val =
        rd::SafeScale(retail_base, std::max(0.1, dmg_taken_mult), 1, rd::kDamageCapUncapped);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = base_val,
        .category = rd::AbilityScaleCategory::Breath,
        .attacker = ToCombatStats(enemy.stats, enemy.effective_level),
        .defender = ToCombatStats(defender, enemy.effective_level),
        .magic_int_scaling = slider,
        .skill_pwr_scaling = slider,
        .enemy_base_level = enemy.base_level,
        .enemy_effective_level = enemy.effective_level,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = rd::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = rd::kBossScalingTiered,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Defense, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalEnemyDrainDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                         int formation_id, int slot, double dmg_taken_mult, int world_tier,
                         int stat_scaling_pct)
{
    if (enemy.spell <= 0)
    {
        return 0;
    }
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const auto tier = static_cast<rd::EnemyEncounterTier>(std::clamp(enemy.tier, 0, 4));
    const std::int64_t base_val =
        rd::SafeScale(enemy.spell, std::max(0.1, dmg_taken_mult), 1, rd::kDamageCapUncapped);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildAbilityPlan({
        .value = base_val,
        .category = rd::AbilityScaleCategory::DrainHp,
        .attacker = ToCombatStats(enemy.stats, enemy.effective_level),
        .defender = ToCombatStats(defender, enemy.effective_level),
        .primary_axis = rd::AbilityStatAxis::Intelligence,
        .magic_int_scaling = slider,
        .skill_pwr_scaling = slider,
        .enemy_base_level = enemy.base_level,
        .enemy_effective_level = enemy.effective_level,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = rd::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = rd::kBossScalingTiered,
        .curve = c,
        .party_avg_level = enemy.effective_level,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot, true, rd::FormationBonusKind::Defense, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, rd::kEnemyHpCap));
}

int EvalHealAmount(const StatBlock& healer, int base_heal, int curve, int formation_id, int slot,
                   int world_tier, int stat_scaling_pct)
{
    const rd::ScaleCurve c = ToCurveEnum(curve);
    const int slider = (c == rd::ScaleCurve::Off) ? 0 : stat_scaling_pct;
    rd::ScalingPlan plan = rd::ScalingSystem::BuildHealPlan({
        .value = std::max(1, base_heal),
        .caster_int = healer.intel,
        .target_hp = healer.hp,
        .target_max_hp = healer.hp,
        .healing_int_scaling = slider,
        .world_tier = world_tier,
        .is_party = true,
        .curve = c,
        .party_avg_level = 50,
        .max_level = rd::kMaxLevelUnlocked,
    });
    const double form_mult = static_cast<double>(rd::EvalFormationCurveBonusPct(
                                 formation_id, slot == kFormationOffenseSlot ? 2 : slot, true,
                                 rd::FormationBonusKind::Heal, c)) /
                             kPercentD;
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return static_cast<int>(
        std::clamp<std::int64_t>(rd::ScalingSystem::ResolveOnce(plan), 1, 9999));
}

int EvalDragonUptimeTurns(const StatBlock& stats, const FormSpec& form, int curve, int world_tier)
{
    return EvalDragonUptimeTurnsWithRegen(stats, form, curve, world_tier, 100, 0);
}

int EvalDragonUptimeTurnsWithRegen(const StatBlock& stats, const FormSpec& form, int curve,
                                   int world_tier, int dragon_ap_pct, int battle_regen_pct)
{
    if (form.upkeep_ap <= 0)
    {
        return 99;
    }
    const auto& profile = rd::ActiveScalingConfig().Curve(ToCurveEnum(curve));
    const auto wt = rd::EvalWorldTierProfile(world_tier);
    const double ap_mult = profile.dragon_ap_mult * wt.party_ap_cost_mult *
                           (static_cast<double>(std::max(0, dragon_ap_pct)) / kPercentD);
    const double base_upkeep = static_cast<double>(form.upkeep_ap) * ap_mult;
    const double init_cost = static_cast<double>(form.init_ap) * ap_mult;
    const double remaining = static_cast<double>(stats.ap) - init_cost;
    if (remaining < 0.0)
    {
        return 0;
    }
    const std::int64_t ap_regen =
        rd::EvalTurnRegenPerRound(stats.ap, {
                                                .raw_stat = stats.intel,
                                                .battle_regen_percent = battle_regen_pct,
                                                .is_party = true,
                                                .is_hp = false,
                                                .healing = battle_regen_pct >= 0,
                                                .curve = ToCurveEnum(curve),
                                                .world_tier = world_tier,
                                            });
    const double net_upkeep = base_upkeep - static_cast<double>(ap_regen);
    if (net_upkeep <= 0.0)
    {
        return 99;
    }
    return std::min(99, 1 + static_cast<int>(std::floor(remaining / net_upkeep)));
}

double EvalNetRegenHtk(int enemy_hp, int player_dpr, int enemy_regen_per_round)
{
    const double hp = static_cast<double>(std::max(1, enemy_hp));
    const double net_dpr =
        static_cast<double>(player_dpr) - static_cast<double>(std::max(0, enemy_regen_per_round));
    if (net_dpr <= 0.0)
    {
        return 999.0;
    }
    return hp / net_dpr;
}

double EvalNetRegenTtd(int party_hp, int enemy_dpr, int party_regen_per_round)
{
    const double hp = static_cast<double>(std::max(1, party_hp));
    const double net_dpr =
        static_cast<double>(enemy_dpr) - static_cast<double>(party_regen_per_round);
    if (net_dpr <= 0.0)
    {
        return 99.0;
    }
    return std::min(99.0, hp / net_dpr);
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
