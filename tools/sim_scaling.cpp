// Exhaustive scaling simulator using retail-calibrated character growth curves,
// realistic gear progression, BoF3 PWR - DEF physical math, real BoF3 enemy templates
// (Orc L10, Nue L6, Balio L16, Mikba L28, Myria L40, ArchMage L45), Hit%/Evade% checks,
// 5 scaling curves, Overdrive toggle, and Dragon Trials -5..+16.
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
    double hp_post99;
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
    double base_acc;
    double base_eva;
    double base_crit;
    bool is_dragon;
};

// Calibrated to retail g_LevelGrowth character profiles (Lv 1..99 + Lv 50..98 tail average).
constexpr std::array<ArchetypeSpec, 7> kArchetypes = {{
    {"Ryu", 40, 8.8, 7.2, 16, 2.8, 14, 2.4, 12, 2.2, 12, 1.5, 10, 1.6, 94, 12, 8, false},
    {"Nina", 30, 5.6, 4.4, 24, 4.2, 8, 1.3, 8, 1.6, 14, 1.8, 16, 3.0, 92, 14, 5, false},
    {"Garr", 46, 10.6, 8.5, 12, 1.9, 16, 2.9, 14, 2.7, 8, 1.0, 8, 1.2, 90, 8, 7, false},
    {"Rei", 36, 7.4, 6.0, 18, 3.0, 13, 2.2, 10, 1.9, 17, 2.5, 13, 2.0, 95, 18, 12, false},
    {"Momo", 38, 7.8, 6.2, 22, 3.5, 12, 2.1, 11, 2.0, 9, 1.2, 15, 2.6, 86, 10, 6, false},
    {"Peco", 48, 11.4, 9.2, 10, 1.6, 13, 2.3, 15, 2.8, 7, 0.9, 7, 1.1, 91, 9, 10, false},
    {"Kaiser", 60, 12.2, 9.8, 28, 4.0, 24, 3.7, 20, 3.2, 16, 2.1, 20, 3.0, 96, 15, 12, true},
}};

constexpr std::array<int, 12> kLevelCheckpoints = {3, 5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255};
constexpr std::array<int, 6> kDragonTrials = {-5, 0, 4, 8, 12, 16};
constexpr std::array<std::string_view, 5> kCurveNames = {
    "Classic", "Balanced", "Dynamic", "Tactical", "Overdrive",
};

struct EnemyTemplate
{
    std::string_view name;
    sc::EnemyEncounterTier tier;
    int base_lvl;
    std::int64_t hp;
    std::int64_t ap;
    std::int64_t pwr;
    std::int64_t def;
    std::int64_t agi;
    std::int64_t intel;
    std::int64_t acc;
    std::int64_t eva;
    std::int64_t exp;
    std::int64_t zenny;
    std::int64_t spell_base;
    std::int64_t breath_base;
};

constexpr std::array<EnemyTemplate, 7> kEnemies = {{
    {"Dodai", sc::EnemyEncounterTier::ScriptedEvent, 5, 180, 40, 18, 14, 12, 12, 85, 5, 100, 100,
     24, 28},
    {"Orc", sc::EnemyEncounterTier::Normal, 10, 155, 20, 36, 18, 16, 14, 88, 6, 48, 45, 30, 34},
    {"Nue", sc::EnemyEncounterTier::MiniBoss, 6, 420, 60, 44, 20, 18, 22, 90, 8, 180, 150, 44, 48},
    {"Balio", sc::EnemyEncounterTier::MajorBoss, 16, 1100, 160, 72, 34, 28, 38, 92, 10, 700, 600,
     68, 72},
    {"Mikba", sc::EnemyEncounterTier::MajorBoss, 28, 2800, 320, 118, 52, 40, 64, 93, 12, 2400, 1800,
     104, 110},
    {"Myria", sc::EnemyEncounterTier::MajorBoss, 40, 5200, 600, 162, 74, 56, 98, 95, 14, 6500, 4000,
     140, 148},
    {"ArchMage", sc::EnemyEncounterTier::SuperBoss, 45, 6800, 999, 178, 86, 68, 132, 95, 16, 9000,
     6000, 165, 175},
}};

double ScaleCharStat(double base, double per_lvl, double post99, int lvl, double cap) noexcept
{
    const int d = std::max(0, std::min(lvl, 99) - 1);
    double val = base + (per_lvl * static_cast<double>(d));
    if (lvl > 99)
    {
        val += post99 * static_cast<double>(lvl - 99);
    }
    return std::min(val, cap);
}

// Realistic BoF3 retail gear bonus scaling smoothly with level (weapons/armor/accessories).
sc::CombatStatBlock BuildPartyStats(const ArchetypeSpec& a, int lvl) noexcept
{
    const double l = static_cast<double>(std::min(lvl, 99));
    const double over = static_cast<double>(std::max(0, lvl - 99));
    const double gear_pwr = 14.0 + (l * 1.45) + (over * 0.35);
    const double gear_def = 10.0 + (l * 1.15) + (over * 0.28);
    const double gear_agi = 2.0 + (l * 0.16);
    const double gear_int = 4.0 + (l * 0.25);
    return sc::CombatStatBlock{
        .max_hp = std::llround(ScaleCharStat(a.hp_base, a.hp_per_lvl, a.hp_post99, lvl, 9999.0)),
        .max_ap =
            std::llround(ScaleCharStat(a.ap_base, a.ap_per_lvl, a.ap_per_lvl * 0.72, lvl, 9999.0)),
        .power = std::llround(std::min(
            999.0,
            ScaleCharStat(a.pwr_base, a.pwr_per_lvl, a.pwr_per_lvl * 0.75, lvl, 750.0) + gear_pwr)),
        .defense = std::llround(std::min(
            999.0,
            ScaleCharStat(a.def_base, a.def_per_lvl, a.def_per_lvl * 0.75, lvl, 750.0) + gear_def)),
        .agility = std::llround(std::min(
            999.0,
            ScaleCharStat(a.agi_base, a.agi_per_lvl, a.agi_per_lvl * 0.65, lvl, 750.0) + gear_agi)),
        .intelligence = std::llround(std::min(
            999.0,
            ScaleCharStat(a.int_base, a.int_per_lvl, a.int_per_lvl * 0.75, lvl, 750.0) + gear_int)),
        .level = lvl,
    };
}

sc::CombatStatBlock ScaleEnemy(const EnemyTemplate& e, int target_lvl, sc::ScaleCurve curve,
                               int world_tier, bool overdrive) noexcept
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
            .is_boss = sc::IsBossEncounterTier(e.tier),
            .tier = e.tier,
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
        .level = e.tier == sc::EnemyEncounterTier::ScriptedEvent ? e.base_lvl : target_lvl,
    };
}

// Retail BoF3 style physical subtraction: PWR - DEF (party defense halved/mitigated smoothly).
std::int64_t PartyAttackBase(std::int64_t atk_pwr, std::int64_t enemy_def) noexcept
{
    return std::max<std::int64_t>(1, atk_pwr - enemy_def);
}

std::int64_t EnemyAttackBase(std::int64_t enemy_pwr, std::int64_t party_def) noexcept
{
    // Battle_CalcPartyDefense effectively scales armor defense against enemy PWR.
    return std::max<std::int64_t>(1, enemy_pwr - ((party_def * 3) / 4));
}

struct Metrics
{
    std::int64_t one_dmg_walls = 0;
    std::int64_t overflows = 0;
    std::int64_t scripted_mutations = 0;
    std::int64_t bad_hit_evade = 0;
    std::int64_t total_checks = 0;
    std::int64_t min_p_hit = 100;
    std::int64_t max_p_hit = 0;
    std::int64_t min_p_eva = 100;
    std::int64_t max_p_eva = 0;
};

void CheckRange(std::int64_t val, std::int64_t cap, Metrics& m) noexcept
{
    if (val < 0 || val > cap)
    {
        ++m.overflows;
    }
}

void SimulateScenario(sc::ScaleCurve curve, bool overdrive, int world_tier, std::size_t arch_idx,
                      std::size_t enemy_idx, int lvl, Metrics& m) noexcept
{
    const auto& arch = kArchetypes[arch_idx];
    const auto& tmpl = kEnemies[enemy_idx];
    const sc::CombatStatBlock p = BuildPartyStats(arch, lvl);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, lvl, curve, world_tier, overdrive);

    if (tmpl.tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        if (e.max_hp != tmpl.hp || e.power != tmpl.pwr || e.defense != tmpl.def ||
            e.intelligence != tmpl.intel)
        {
            ++m.scripted_mutations;
        }
    }

    constexpr std::int32_t kModernSetting = 125;
    const bool is_boss = sc::IsBossEncounterTier(tmpl.tier);

    const std::int64_t p_hit = sc::EvalPhysicalHitChancePct({
        .raw_accuracy = static_cast<std::int64_t>(arch.base_acc),
        .atk_agi = p.agility,
        .def_agi = e.agility,
        .def_evasion = tmpl.eva,
        .atk_level = lvl,
        .def_level = static_cast<std::int32_t>(e.level),
        .is_party_attacker = true,
        .modern_rng = true,
        .lucky_rng = false,
    });
    const std::int64_t p_eva = sc::EvalPhysicalEvadeChancePct({
        .raw_evasion = static_cast<std::int64_t>(arch.base_eva),
        .atk_agi = e.agility,
        .def_agi = p.agility,
        .atk_accuracy = tmpl.acc,
        .is_party_defender = true,
        .modern_rng = true,
        .lucky_rng = false,
        .overdrive_scaling = overdrive,
    });
    if (p_hit < sc::kHitMinPct || p_hit > sc::kPercent || p_eva < 0 || p_eva > sc::kEvadeMaxPct)
    {
        ++m.bad_hit_evade;
    }
    m.min_p_hit = std::min(m.min_p_hit, p_hit);
    m.max_p_hit = std::max(m.max_p_hit, p_hit);
    m.min_p_eva = std::min(m.min_p_eva, p_eva);
    m.max_p_eva = std::max(m.max_p_eva, p_eva);

    const std::int64_t party_phys = sc::ScaleAbilityDamage({
        .value = PartyAttackBase(p.power, e.defense),
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tmpl.tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t party_magic = sc::ScaleAbilityDamage({
        .value = 26 + (lvl * 2) + (p.intelligence / 2),
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kModernSetting,
        .skill_pwr_scaling = kModernSetting,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tmpl.tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t enemy_phys = sc::ScaleAbilityDamage({
        .value = EnemyAttackBase(e.power, p.defense),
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
        .tier = tmpl.tier,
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
        .tier = tmpl.tier,
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t exp_out = sc::ScaleReward({
        .kind = sc::RewardKind::EnemyExp,
        .value = tmpl.exp,
        .base_level = tmpl.base_lvl,
        .effective_level = lvl,
        .world_tier = world_tier,
        .curve = curve,
        .is_boss = is_boss,
        .tier = tmpl.tier,
    });
    const std::int64_t zenny_out = sc::ScaleReward({
        .kind = sc::RewardKind::EnemyZenny,
        .value = tmpl.zenny,
        .base_level = tmpl.base_lvl,
        .effective_level = lvl,
        .world_tier = world_tier,
        .curve = curve,
        .is_boss = is_boss,
        .tier = tmpl.tier,
    });

    CheckRange(party_phys, sc::kDamageCapUncapped, m);
    CheckRange(party_magic, sc::kDamageCapUncapped, m);
    CheckRange(enemy_phys, sc::kDamageCapUncapped, m);
    CheckRange(enemy_spell, sc::kDamageCapUncapped, m);
    CheckRange(exp_out, sc::kEnemyExpCap, m);
    CheckRange(zenny_out, sc::kEnemyZennyCap, m);

    if (world_tier == 0 && !overdrive && tmpl.tier != sc::EnemyEncounterTier::ScriptedEvent &&
        std::max(party_phys, party_magic) <= 1)
    {
        ++m.one_dmg_walls;
    }
    ++m.total_checks;
}

void PrintSummaryRow(std::string_view label, const EnemyTemplate& tmpl, sc::ScaleCurve curve,
                     int world_tier, int lvl)
{
    const auto arch = kArchetypes[0]; // Ryu baseline
    const sc::CombatStatBlock p = BuildPartyStats(arch, lvl);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, lvl, curve, world_tier, false);
    const bool is_boss = sc::IsBossEncounterTier(tmpl.tier);
    constexpr std::int32_t kMod = 125;

    const std::int64_t p_phys = sc::ScaleAbilityDamage({
        .value = PartyAttackBase(p.power, e.defense),
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kMod,
        .skill_pwr_scaling = kMod,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tmpl.tier,
        .curve = curve,
    });
    const std::int64_t e_phys = sc::ScaleAbilityDamage({
        .value = EnemyAttackBase(e.power, p.defense),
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
        .tier = tmpl.tier,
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
        .tier = tmpl.tier,
        .curve = curve,
    });
    const std::int64_t p_hit = sc::EvalPhysicalHitChancePct({
        .raw_accuracy = static_cast<std::int64_t>(arch.base_acc),
        .atk_agi = p.agility,
        .def_agi = e.agility,
        .def_evasion = tmpl.eva,
        .atk_level = lvl,
        .def_level = static_cast<std::int32_t>(e.level),
        .is_party_attacker = true,
        .modern_rng = true,
    });
    const std::int64_t p_eva = sc::EvalPhysicalEvadeChancePct({
        .raw_evasion = static_cast<std::int64_t>(arch.base_eva),
        .atk_agi = e.agility,
        .def_agi = p.agility,
        .atk_accuracy = tmpl.acc,
        .is_party_defender = true,
        .modern_rng = true,
    });
    const double p_htk =
        static_cast<double>(e.max_hp) / static_cast<double>(std::max<std::int64_t>(1, p_phys));
    const double e_htk = static_cast<double>(p.max_hp) /
                         static_cast<double>(std::max<std::int64_t>(1, std::max(e_phys, e_spell)));

    std::cout << std::left << std::setw(10) << label << " Lv" << std::right << std::setw(3) << lvl
              << "  EHP=" << std::setw(5) << e.max_hp << "  EDEF=" << std::setw(3) << e.defense
              << "  P->E=" << std::setw(4) << p_phys << " (" << std::fixed << std::setprecision(1)
              << std::setw(4) << p_htk << "h)"
              << "  E->P=" << std::setw(4) << std::max(e_phys, e_spell) << " (" << std::setw(4)
              << e_htk << "h)  Hit=" << std::setw(2) << p_hit << "% Eva=" << std::setw(2) << p_eva
              << "%\n";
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
                    for (std::size_t ei = 0; ei < kEnemies.size(); ++ei)
                    {
                        for (int lvl : kLevelCheckpoints)
                        {
                            SimulateScenario(curve, overdrive, wt, ai, ei, lvl, m);
                        }
                    }
                }
            }
        }
    }

    std::cout << "Simulated " << m.total_checks << " scenarios across 5 curves x 2 overdrive x "
              << "6 trials x 7 archetypes x 7 real templates x 12 levels.\n";
    std::cout << "Overflows: " << m.overflows << "  1-dmg walls: " << m.one_dmg_walls
              << "  Scripted mutations: " << m.scripted_mutations
              << "  Bad Hit/Eva: " << m.bad_hit_evade << "\n";
    std::cout << "Party Hit% band: [" << m.min_p_hit << "%, " << m.max_p_hit
              << "%]  Party Evade% band: [" << m.min_p_eva << "%, " << m.max_p_eva << "%]\n\n";

    std::cout << "=== Balanced vs Orc (Normal, DT=0) ===\n";
    for (int lvl : {5, 15, 30, 50, 99, 150, 255})
    {
        PrintSummaryRow("Orc", kEnemies[1], sc::ScaleCurve::Balanced, 0, lvl);
    }
    std::cout << "\n=== Balanced Real Bosses (DT=0) ===\n";
    PrintSummaryRow("Nue", kEnemies[2], sc::ScaleCurve::Balanced, 0, 20);
    PrintSummaryRow("Balio", kEnemies[3], sc::ScaleCurve::Balanced, 0, 30);
    PrintSummaryRow("Mikba", kEnemies[4], sc::ScaleCurve::Balanced, 0, 50);
    PrintSummaryRow("Myria", kEnemies[5], sc::ScaleCurve::Balanced, 0, 99);
    PrintSummaryRow("Myria", kEnemies[5], sc::ScaleCurve::Balanced, 0, 150);
    PrintSummaryRow("ArchMage", kEnemies[6], sc::ScaleCurve::Balanced, 0, 99);
    PrintSummaryRow("ArchMage", kEnemies[6], sc::ScaleCurve::Balanced, 0, 255);

    std::cout << "\n=== Curve Comparison (Myria Lv 50, DT=0) ===\n";
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        PrintSummaryRow(kCurveNames[ci], kEnemies[5], static_cast<sc::ScaleCurve>(ci), 0, 50);
    }
    std::cout << "\n=== Dragon Trial Comparison (Balanced Myria Lv 50) ===\n";
    for (int wt : kDragonTrials)
    {
        const std::string lbl = "DT=" + std::to_string(wt);
        PrintSummaryRow(lbl, kEnemies[5], sc::ScaleCurve::Balanced, wt, 50);
    }

    return (m.overflows == 0 && m.scripted_mutations == 0 && m.one_dmg_walls == 0 &&
            m.bad_hit_evade == 0)
               ? 0
               : 1;
}
