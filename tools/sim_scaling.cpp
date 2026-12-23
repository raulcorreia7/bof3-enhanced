// Fast exhaustive scaling simulator covering all 12 level checkpoints,
// 6 party archetypes (+ Kaiser Dragon), 5 enemy encounter tiers, 5 scaling curves,
// overdrive_scaling toggle, Dragon Trials (-5, 0, +4, +8, +12, +16), and all combat axes.
//
// Build & run:
//   g++ -std=c++23 -O3 -Wall -Wextra -Isrc/api tools/sim_scaling.cpp -o /tmp/sim_scaling &&
//   /tmp/sim_scaling

#include "runtime/scaling_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>

namespace sc = runtime::detail;

namespace
{
struct ArchetypeSpec
{
    std::string_view name;
    double hp_base;
    double hp_per_lvl;
    double ap_base;
    double ap_per_lvl;
    double pwr_base;
    double pwr_per_lvl;
    double def_base;
    double def_per_lvl;
    double agi_base;
    double agi_per_lvl;
    double int_base;
    double int_per_lvl;
    double base_crit;
    bool is_dragon;
};

constexpr std::array<ArchetypeSpec, 7> kArchetypes = {{
    {"Ryu", 40, 12.0, 16, 4.0, 14, 3.8, 12, 3.3, 12, 2.2, 10, 2.5, 8, false},
    {"Nina", 30, 8.2, 24, 6.2, 8, 2.0, 8, 2.4, 14, 2.7, 16, 4.4, 5, false},
    {"Garr", 46, 13.8, 12, 2.6, 16, 4.4, 14, 3.9, 8, 1.5, 8, 1.8, 7, false},
    {"Rei", 36, 10.2, 18, 4.2, 13, 3.3, 10, 2.8, 17, 3.5, 13, 3.0, 12, false},
    {"Momo", 38, 10.8, 22, 5.2, 12, 3.2, 11, 3.0, 9, 1.7, 15, 3.8, 6, false},
    {"Peco", 48, 14.5, 10, 2.2, 13, 3.6, 15, 4.1, 7, 1.3, 7, 1.7, 10, false},
    {"Kaiser", 60, 16.5, 28, 5.5, 24, 5.6, 20, 4.8, 16, 2.9, 20, 4.4, 12, true},
}};

constexpr std::array<int, 12> kLevelCheckpoints = {3, 5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255};
constexpr std::array<int, 6> kDragonTrials = {-5, 0, 4, 8, 12, 16};
constexpr std::array<sc::EnemyEncounterTier, 5> kTiers = {
    sc::EnemyEncounterTier::Normal,    sc::EnemyEncounterTier::ScriptedEvent,
    sc::EnemyEncounterTier::MiniBoss,  sc::EnemyEncounterTier::MajorBoss,
    sc::EnemyEncounterTier::SuperBoss,
};
constexpr std::array<std::string_view, 5> kTierNames = {
    "Normal", "Scripted", "MiniBoss", "MajorBoss", "SuperBoss",
};
constexpr std::array<std::string_view, 5> kCurveNames = {
    "Classic", "Balanced", "Dynamic", "Tactical", "Overdrive",
};

struct EnemyTemplate
{
    int base_lvl;
    std::int64_t hp;
    std::int64_t ap;
    std::int64_t pwr;
    std::int64_t def;
    std::int64_t agi;
    std::int64_t intel;
    std::int64_t exp;
    std::int64_t zenny;
    std::int64_t spell_base;
    std::int64_t breath_base;
    std::int64_t heal_base;
};

constexpr EnemyTemplate TemplateForTier(sc::EnemyEncounterTier tier) noexcept
{
    switch (tier)
    {
    case sc::EnemyEncounterTier::ScriptedEvent:
        return {5, 180, 40, 18, 14, 12, 12, 100, 100, 24, 28, 35};
    case sc::EnemyEncounterTier::MiniBoss:
        return {12, 680, 120, 42, 32, 26, 30, 420, 380, 58, 66, 95};
    case sc::EnemyEncounterTier::MajorBoss:
        return {18, 1450, 220, 62, 44, 34, 48, 1200, 900, 88, 96, 150};
    case sc::EnemyEncounterTier::SuperBoss:
        return {30, 3600, 450, 102, 74, 52, 82, 4000, 3000, 145, 160, 240};
    case sc::EnemyEncounterTier::Normal:
    default:
        return {10, 190, 45, 32, 24, 22, 22, 120, 110, 42, 48, 60};
    }
}

double ScaleStatGrowth(double base, double per_lvl, int lvl, double cap) noexcept
{
    const int d = std::max(0, lvl - 1);
    double val = base + (per_lvl * static_cast<double>(d));
    if (lvl > 99)
    {
        const double over = static_cast<double>(lvl - 99);
        val = (base + (per_lvl * 98.0)) + (per_lvl * 0.65 * over);
    }
    return std::min(val, cap);
}

sc::CombatStatBlock BuildPartyStats(const ArchetypeSpec& a, int lvl) noexcept
{
    return sc::CombatStatBlock{
        .max_hp = std::llround(ScaleStatGrowth(a.hp_base, a.hp_per_lvl, lvl, 9999.0)),
        .max_ap = std::llround(ScaleStatGrowth(a.ap_base, a.ap_per_lvl, lvl, 9999.0)),
        .power = std::llround(ScaleStatGrowth(a.pwr_base, a.pwr_per_lvl, lvl, 999.0)),
        .defense = std::llround(ScaleStatGrowth(a.def_base, a.def_per_lvl, lvl, 999.0)),
        .agility = std::llround(ScaleStatGrowth(a.agi_base, a.agi_per_lvl, lvl, 999.0)),
        .intelligence = std::llround(ScaleStatGrowth(a.int_base, a.int_per_lvl, lvl, 999.0)),
        .level = lvl,
    };
}

sc::CombatStatBlock ScaleEnemy(const EnemyTemplate& e, sc::EnemyEncounterTier tier, int target_lvl,
                               sc::ScaleCurve curve, int world_tier, bool overdrive) noexcept
{
    const auto scale = [&](std::int64_t val, sc::EnemyStatKind kind)
    {
        return sc::ScaleEnemyStat({
            .value = val,
            .kind = kind,
            .base_level = e.base_lvl,
            .effective_level = target_lvl,
            .world_tier = world_tier,
            .curve = curve,
            .at_sentinel = false,
            .is_boss = sc::IsBossEncounterTier(tier),
            .tier = tier,
            .boss_scaling_mode = sc::kBossScalingTiered,
            .overdrive_scaling = overdrive,
        });
    };
    return sc::CombatStatBlock{
        .max_hp = scale(e.hp, sc::EnemyStatKind::Hp),
        .max_ap = scale(e.ap, sc::EnemyStatKind::Ap),
        .power = scale(e.pwr, sc::EnemyStatKind::Power),
        .defense = scale(e.def, sc::EnemyStatKind::Defense),
        .agility = scale(e.agi, sc::EnemyStatKind::Agility),
        .intelligence = scale(e.intel, sc::EnemyStatKind::Intelligence),
        .level = tier == sc::EnemyEncounterTier::ScriptedEvent ? e.base_lvl : target_lvl,
    };
}

std::int64_t RetailPhysicalDamage(std::int64_t atk_pwr, std::int64_t def_def) noexcept
{
    // Simplified BOF3-like physical subtraction: ATK - DEF/2, floor 1.
    return std::max<std::int64_t>(1, atk_pwr - (def_def / 2));
}

struct Metrics
{
    std::int64_t one_dmg_walls = 0;
    std::int64_t overflows = 0;
    std::int64_t instant_wipes = 0;
    std::int64_t scripted_mutations = 0;
    std::int64_t total_checks = 0;
    double min_party_htk = 1e9;
    double max_party_htk = 0.0;
    double min_enemy_htk = 1e9;
    double max_enemy_htk = 0.0;
};

void CheckRange(std::int64_t val, std::int64_t cap, Metrics& m) noexcept
{
    if (val < 0 || val > cap)
    {
        ++m.overflows;
    }
}

void SimulateScenario(sc::ScaleCurve curve, bool overdrive, int world_tier, std::size_t arch_idx,
                      std::size_t tier_idx, int lvl, Metrics& m) noexcept
{
    const auto& arch = kArchetypes[arch_idx];
    const auto tier = kTiers[tier_idx];
    const auto tmpl = TemplateForTier(tier);
    const sc::CombatStatBlock p = BuildPartyStats(arch, lvl);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, tier, lvl, curve, world_tier, overdrive);

    if (tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        if (e.max_hp != tmpl.hp || e.power != tmpl.pwr || e.defense != tmpl.def ||
            e.intelligence != tmpl.intel)
        {
            ++m.scripted_mutations;
        }
    }

    constexpr std::int32_t kModernSetting = 125;
    const bool is_boss = sc::IsBossEncounterTier(tier);

    // 1. Party physical & skill damage
    const std::int64_t base_phys = RetailPhysicalDamage(p.power, e.defense);
    const std::int64_t party_skill = sc::ScaleAbilityDamage({
        .value = std::max<std::int64_t>(base_phys, 12 + (lvl * 2)),
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    // 2. Party magic & spell crit
    const std::int64_t party_magic = sc::ScaleAbilityDamage({
        .value = 26 + (lvl * 3) + (p.intelligence / 2),
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int32_t scrit_pct = sc::EvalSpellCritChancePct({
        .base_pct = sc::kSpellCritDefaultModern,
        .caster_int = p.intelligence,
        .target_int = e.intelligence,
        .caster_phys_crit = static_cast<std::int32_t>(arch.base_crit),
        .is_party = true,
        .curve = curve,
        .rng_bonus_pct = sc::kSpellCritModernBonus,
        .overdrive_scaling = overdrive,
    });
    const std::int64_t party_scrit = sc::ApplySpellCritDamage(party_magic);
    // 3. Party breath, drain, heal, item
    const std::int64_t party_breath = sc::ScaleAbilityDamage({
        .value = 24 + (p.max_hp / 10),
        .category = sc::AbilityScaleCategory::Breath,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t party_drain = sc::ScaleAbilityDamage({
        .value = 18 + (p.intelligence / 2),
        .category = sc::AbilityScaleCategory::DrainHp,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t party_heal = sc::ScaleHealAmount({
        .value = 40 + (p.intelligence * 2),
        .caster_int = p.intelligence,
        .target_hp = p.max_hp / 3,
        .target_max_hp = p.max_hp,
        .healing_int_scaling = kModernSetting,
        .is_party = true,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t party_item = sc::ScaleItemEffect({
        .value = 150,
        .kind = sc::ItemEffectKind::HealHp,
        .user_int = p.intelligence,
        .target_hp = p.max_hp / 2,
        .target_max_pool = p.max_hp,
        .healing_int_scaling = kModernSetting,
        .is_party = true,
        .curve = curve,
    });

    // 4. Enemy physical, spell, breath
    const std::int64_t enemy_phys_raw = RetailPhysicalDamage(e.power, p.defense);
    const std::int64_t enemy_phys = sc::ScaleAbilityDamage({
        .value = enemy_phys_raw,
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = e,
        .defender = p,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .enemy_base_level = tmpl.base_lvl,
        .enemy_effective_level = lvl,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t enemy_spell = sc::ScaleAbilityDamage({
        .value = tmpl.spell_base,
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = e,
        .defender = p,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .enemy_base_level = tmpl.base_lvl,
        .enemy_effective_level = lvl,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t enemy_breath = sc::ScaleAbilityDamage({
        .value = tmpl.breath_base,
        .category = sc::AbilityScaleCategory::Breath,
        .attacker = e,
        .defender = p,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .enemy_base_level = tmpl.base_lvl,
        .enemy_effective_level = lvl,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    // 5. Turn speed & Rewards
    const std::int64_t p_turn = sc::ScalePercentRoundPositive(
        100,
        sc::EvalBoundedStatBonusPct(p.agility, 250, sc::kTurnSpeedMaxBonusPct, sc::kTurnSpeedHalfK,
                                    kModernSetting, true, curve, 0, 0, overdrive),
        sc::kBattleStatCap);
    const std::int64_t exp_out = sc::ScaleReward({
        .kind = sc::RewardKind::EnemyExp,
        .value = tmpl.exp,
        .base_level = tmpl.base_lvl,
        .effective_level = lvl,
        .world_tier = world_tier,
        .curve = curve,
        .is_boss = is_boss,
        .tier = tier,
    });
    const std::int64_t zenny_out = sc::ScaleReward({
        .kind = sc::RewardKind::EnemyZenny,
        .value = tmpl.zenny,
        .base_level = tmpl.base_lvl,
        .effective_level = lvl,
        .world_tier = world_tier,
        .curve = curve,
        .is_boss = is_boss,
        .tier = tier,
    });

    CheckRange(party_skill, sc::kDamageCapUncapped, m);
    CheckRange(party_magic, sc::kDamageCapUncapped, m);
    CheckRange(party_scrit, sc::kDamageCapUncapped, m);
    CheckRange(party_breath, sc::kDamageCapUncapped, m);
    CheckRange(party_drain, sc::kDamageCapUncapped, m);
    CheckRange(party_heal, sc::kDamageCapUncapped, m);
    CheckRange(party_item, sc::kDamageCapUncapped, m);
    CheckRange(enemy_phys, sc::kDamageCapUncapped, m);
    CheckRange(enemy_spell, sc::kDamageCapUncapped, m);
    CheckRange(enemy_breath, sc::kDamageCapUncapped, m);
    CheckRange(p_turn, sc::kBattleStatCap, m);
    CheckRange(exp_out, sc::kEnemyExpCap, m);
    CheckRange(zenny_out, sc::kEnemyZennyCap, m);
    if (scrit_pct < 0 || scrit_pct > 100)
    {
        ++m.overflows;
    }

    if (world_tier == 0 && !overdrive && tier != sc::EnemyEncounterTier::ScriptedEvent)
    {
        const std::int64_t best_party_dmg = std::max(party_skill, party_magic);
        if (best_party_dmg <= 1)
        {
            ++m.one_dmg_walls;
        }
        const double p_htk = static_cast<double>(e.max_hp) /
                             static_cast<double>(std::max<std::int64_t>(1, best_party_dmg));
        const double e_htk =
            static_cast<double>(p.max_hp) /
            static_cast<double>(std::max<std::int64_t>(1, std::max(enemy_phys, enemy_spell)));
        m.min_party_htk = std::min(m.min_party_htk, p_htk);
        m.max_party_htk = std::max(m.max_party_htk, p_htk);
        m.min_enemy_htk = std::min(m.min_enemy_htk, e_htk);
        m.max_enemy_htk = std::max(m.max_enemy_htk, e_htk);
        const bool in_band = (tier == sc::EnemyEncounterTier::Normal && lvl >= 3) ||
                             (tier == sc::EnemyEncounterTier::MiniBoss && lvl >= 5) ||
                             (tier == sc::EnemyEncounterTier::MajorBoss && lvl >= 10) ||
                             (tier == sc::EnemyEncounterTier::SuperBoss && lvl >= 24);
        if (in_band && e_htk < 1.0)
        {
            ++m.instant_wipes;
        }
    }
    ++m.total_checks;
}

void PrintSummaryRow(std::string_view label, sc::ScaleCurve curve, bool overdrive, int world_tier,
                     sc::EnemyEncounterTier tier, int lvl)
{
    const auto arch = kArchetypes[0]; // Ryu baseline
    const auto tmpl = TemplateForTier(tier);
    const sc::CombatStatBlock p = BuildPartyStats(arch, lvl);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, tier, lvl, curve, world_tier, overdrive);
    const bool is_boss = sc::IsBossEncounterTier(tier);
    constexpr std::int32_t kMod = 125;

    const std::int64_t p_skill = sc::ScaleAbilityDamage({
        .value = std::max<std::int64_t>(RetailPhysicalDamage(p.power, e.defense), 12 + (lvl * 2)),
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kMod,
        .skill_pwr_scaling = kMod,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t e_phys = sc::ScaleAbilityDamage({
        .value = RetailPhysicalDamage(e.power, p.defense),
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = e,
        .defender = p,
        .magic_int_scaling = kMod,
        .skill_pwr_scaling = kMod,
        .enemy_base_level = tmpl.base_lvl,
        .enemy_effective_level = lvl,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t e_spell = sc::ScaleAbilityDamage({
        .value = tmpl.spell_base,
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = e,
        .defender = p,
        .magic_int_scaling = kMod,
        .skill_pwr_scaling = kMod,
        .enemy_base_level = tmpl.base_lvl,
        .enemy_effective_level = lvl,
        .world_tier = world_tier,
        .is_party = false,
        .is_boss = is_boss,
        .tier = tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const double p_htk =
        static_cast<double>(e.max_hp) / static_cast<double>(std::max<std::int64_t>(1, p_skill));
    const double e_htk = static_cast<double>(p.max_hp) /
                         static_cast<double>(std::max<std::int64_t>(1, std::max(e_phys, e_spell)));

    std::cout << std::left << std::setw(10) << label << " Lv" << std::right << std::setw(3) << lvl
              << "  EHP=" << std::setw(5) << e.max_hp << "  P->E=" << std::setw(5) << p_skill
              << " (" << std::fixed << std::setprecision(1) << std::setw(4) << p_htk << "h)"
              << "  E->P=" << std::setw(4) << std::max(e_phys, e_spell) << " (" << std::setw(4)
              << e_htk << "h)\n";
}
} // namespace

int main()
{
    Metrics m{};
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        const auto curve = static_cast<sc::ScaleCurve>(ci);
        for (bool overdrive : {false, true})
        {
            for (int wt : kDragonTrials)
            {
                for (std::size_t ai = 0; ai < kArchetypes.size(); ++ai)
                {
                    for (std::size_t ti = 0; ti < kTiers.size(); ++ti)
                    {
                        for (int lvl : kLevelCheckpoints)
                        {
                            SimulateScenario(curve, overdrive, wt, ai, ti, lvl, m);
                        }
                    }
                }
            }
        }
    }

    std::cout << "Simulated " << m.total_checks << " scenarios across 5 curves x 2 overdrive x "
              << "6 trials x 7 archetypes x 5 tiers x 12 levels.\n";
    std::cout << "Overflows: " << m.overflows << "  1-dmg walls: " << m.one_dmg_walls
              << "  Instant wipes: " << m.instant_wipes
              << "  Scripted mutations: " << m.scripted_mutations << "\n";
    std::cout << "Party HTK range (DT=0, OD=off): [" << std::fixed << std::setprecision(1)
              << m.min_party_htk << ", " << m.max_party_htk << "]\n";
    std::cout << "Enemy HTK range (DT=0, OD=off): [" << m.min_enemy_htk << ", " << m.max_enemy_htk
              << "]\n\n";

    std::cout << "=== Balanced (DT=0) ===\n";
    for (int lvl : {5, 15, 30, 50, 99, 150, 255})
    {
        PrintSummaryRow("Normal", sc::ScaleCurve::Balanced, false, 0,
                        sc::EnemyEncounterTier::Normal, lvl);
    }
    std::cout << "\n=== Balanced Boss Tiers (Lv 50 / 99 / 255, DT=0) ===\n";
    for (int ti : {2, 3, 4})
    {
        for (int lvl : {50, 99, 255})
        {
            PrintSummaryRow(kTierNames[ti], sc::ScaleCurve::Balanced, false, 0, kTiers[ti], lvl);
        }
    }
    std::cout << "\n=== Curve Comparison (MajorBoss Lv 50, DT=0) ===\n";
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        PrintSummaryRow(kCurveNames[ci], static_cast<sc::ScaleCurve>(ci), false, 0,
                        sc::EnemyEncounterTier::MajorBoss, 50);
    }
    std::cout << "\n=== Dragon Trial Comparison (Balanced MajorBoss Lv 50) ===\n";
    for (int wt : kDragonTrials)
    {
        const std::string lbl = "DT=" + std::to_string(wt);
        PrintSummaryRow(lbl, sc::ScaleCurve::Balanced, false, wt, sc::EnemyEncounterTier::MajorBoss,
                        50);
    }

    return (m.overflows == 0 && m.scripted_mutations == 0 && m.one_dmg_walls == 0 &&
            m.instant_wipes == 0)
               ? 0
               : 1;
}
