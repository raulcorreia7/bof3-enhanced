// Exhaustive scaling simulator using exact retail g_LevelGrowth cumulative stat curves
// for all 7 playable characters (Ryu, Nina, Garr, Teepo, Rei, Momo, Peco) plus Kaiser
// Dragon, optional Master-trained growth, realistic gear progression, 25 representative
// enemies across all 5 encounter tiers and every game arc, 5 scaling curves, Overdrive
// toggle, 3 boss scaling modes, 3 RNG modes, and Dragon Trials -5..+16.
//
// Build & run:
//   g++ -std=c++23 -O3 -Wall -Wextra -Werror -Isrc/api tools/sim_scaling.cpp -o /tmp/sim_scaling
//   /tmp/sim_scaling --write-csv docs/simulations/scaling_matrix.csv
//                    --write-md docs/simulations/scaling_report.md

#include "runtime/scaling_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace sc = runtime::detail;

namespace
{
struct StatTuple
{
    int hp;
    int ap;
    int pwr;
    int def;
    int agi;
    int intel;
};

struct TailAvg
{
    double hp;
    double ap;
    double pwr;
    double def;
    double agi;
    double intel;
};

constexpr std::array<int, 12> kLevelCheckpoints = {3, 5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255};
constexpr std::array<int, 7> kDragonTrials = {-5, -2, 0, 4, 8, 12, 16};
constexpr std::array<std::string_view, 5> kCurveNames = {
    "Classic", "Balanced", "Dynamic", "Tactical", "Overdrive",
};
constexpr std::array<std::string_view, 3> kBossModeNames = {
    "Native",
    "LevelMatched",
    "TieredBosses",
};
constexpr std::array<std::string_view, 3> kRngModeNames = {
    "Original",
    "Modern",
    "Lucky",
};

struct ArchetypeSpec
{
    std::string_view name;
    int base_hp;
    int base_ap;
    int base_pwr;
    int base_def;
    int base_agi;
    int base_int;
    int base_acc;
    int base_eva;
    int base_crit;
    std::size_t growth_idx;
    bool is_dragon;
};

// Canonical Lv 1 starting bases mapped onto the 7 exact retail g_LevelGrowth indices.
constexpr std::array<ArchetypeSpec, 8> kArchetypes = {{
    {"Ryu", 25, 10, 14, 10, 9, 8, 94, 12, 8, 0, false},
    {"Nina", 20, 18, 8, 7, 10, 14, 92, 14, 5, 1, false},
    {"Garr", 32, 8, 18, 14, 6, 6, 90, 8, 7, 2, false},
    {"Teepo", 26, 12, 14, 10, 10, 9, 94, 12, 8, 3, false},
    {"Rei", 24, 10, 12, 9, 14, 9, 95, 18, 12, 4, false},
    {"Momo", 24, 15, 11, 9, 7, 13, 86, 10, 6, 5, false},
    {"Peco", 34, 10, 15, 13, 5, 5, 91, 9, 10, 6, false},
    {"Kaiser", 25, 10, 14, 10, 9, 8, 96, 15, 12, 0, true},
}};

// Exact cumulative g_LevelGrowth gains at checkpoints {3,5,10,15,24,30,40,50,70,99}.
constexpr std::array<std::array<StatTuple, 10>, 7> kRetailGrowth = {{
    // Ryu
    {{{5, 1, 2, 1, 2, 3},
      {12, 7, 5, 4, 3, 9},
      {36, 25, 17, 15, 7, 23},
      {55, 45, 30, 25, 13, 39},
      {109, 78, 64, 48, 24, 68},
      {148, 105, 89, 65, 29, 85},
      {207, 143, 132, 90, 41, 117},
      {248, 173, 157, 108, 49, 141},
      {282, 195, 176, 121, 65, 157},
      {308, 217, 195, 136, 83, 177}}},
    // Nina
    {{{3, 7, 1, 3, 0, 4},
      {10, 15, 4, 5, 3, 8},
      {28, 38, 14, 12, 9, 25},
      {46, 64, 24, 19, 15, 38},
      {75, 114, 40, 34, 25, 71},
      {101, 148, 51, 47, 32, 98},
      {135, 206, 63, 62, 44, 137},
      {158, 251, 71, 73, 54, 165},
      {184, 279, 82, 88, 71, 191},
      {203, 303, 93, 104, 89, 213}}},
    // Garr
    {{{9, 0, 5, 5, 0, 1},
      {18, 0, 9, 9, 0, 6},
      {50, 6, 30, 21, 5, 12},
      {81, 9, 46, 32, 7, 20},
      {138, 17, 84, 62, 14, 33},
      {178, 21, 112, 84, 18, 43},
      {240, 29, 154, 112, 25, 58},
      {282, 31, 186, 137, 33, 69},
      {318, 37, 210, 155, 43, 79},
      {354, 47, 232, 173, 52, 93}}},
    // Teepo
    {{{5, 2, 3, 1, 1, 3},
      {14, 9, 7, 4, 2, 9},
      {38, 28, 19, 16, 7, 25},
      {62, 49, 34, 27, 11, 42},
      {115, 86, 67, 52, 25, 74},
      {153, 118, 93, 72, 32, 92},
      {212, 156, 135, 97, 45, 122},
      {253, 186, 160, 115, 57, 146},
      {287, 208, 179, 128, 73, 162},
      {313, 230, 198, 143, 91, 182}}},
    // Rei
    {{{7, 2, 3, 2, 1, 3},
      {16, 6, 8, 4, 3, 8},
      {41, 12, 24, 17, 10, 20},
      {65, 18, 36, 28, 18, 29},
      {107, 39, 61, 47, 28, 45},
      {135, 47, 80, 59, 37, 60},
      {177, 62, 105, 81, 52, 81},
      {209, 72, 125, 99, 64, 97},
      {236, 85, 144, 117, 83, 112},
      {259, 102, 163, 133, 107, 125}}},
    // Momo
    {{{5, 4, 3, 0, 1, 6},
      {11, 7, 6, 4, 3, 10},
      {30, 25, 18, 15, 6, 30},
      {51, 41, 31, 23, 11, 43},
      {92, 79, 59, 41, 18, 86},
      {121, 98, 74, 53, 23, 116},
      {172, 128, 104, 73, 33, 165},
      {204, 155, 126, 86, 41, 195},
      {230, 176, 145, 98, 52, 220},
      {250, 197, 166, 114, 65, 247}}},
    // Peco
    {{{7, 2, 3, 1, 1, 0},
      {25, 11, 12, 8, 2, 3},
      {58, 24, 28, 20, 5, 8},
      {89, 35, 45, 31, 9, 14},
      {164, 67, 79, 61, 14, 22},
      {218, 89, 102, 85, 17, 30},
      {293, 114, 137, 108, 22, 37},
      {346, 137, 165, 128, 26, 44},
      {389, 164, 197, 158, 30, 52},
      {418, 185, 218, 182, 38, 53}}},
}};

// Exact mean gains across the 49-row retail tail window (Lv 50..98) used past Lv 99.
constexpr std::array<TailAvg, 7> kRetailTail49 = {{
    {1.2245, 0.8980, 0.7755, 0.5714, 0.6939, 0.7347}, // Ryu
    {0.9184, 1.0612, 0.4490, 0.6327, 0.7143, 0.9796}, // Nina
    {1.4694, 0.3265, 0.9388, 0.7347, 0.3878, 0.4898}, // Garr
    {1.2245, 0.8980, 0.7755, 0.5714, 0.6939, 0.7347}, // Teepo
    {1.0204, 0.6122, 0.7755, 0.6939, 0.8776, 0.5714}, // Rei
    {0.9388, 0.8571, 0.8163, 0.5714, 0.4898, 1.0612}, // Momo
    {1.4694, 0.9796, 1.0816, 1.1020, 0.2449, 0.1837}, // Peco
}};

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

// 25 representative enemies covering all 5 encounter tiers and every story arc.
constexpr std::array<EnemyTemplate, 25> kEnemies = {{
    // Normal
    {"Goblin", sc::EnemyEncounterTier::Normal, 2, 24, 0, 12, 6, 6, 4, 82, 4, 6, 8, 10, 12},
    {"Eye Goo", sc::EnemyEncounterTier::Normal, 4, 48, 12, 18, 9, 9, 10, 84, 6, 12, 14, 16, 18},
    {"Orc", sc::EnemyEncounterTier::Normal, 10, 155, 20, 36, 18, 16, 14, 88, 6, 48, 45, 30, 34},
    {"Bolt Lord", sc::EnemyEncounterTier::Normal, 24, 420, 80, 74, 34, 32, 42, 91, 9, 210, 160, 62,
     68},
    {"Nightmare", sc::EnemyEncounterTier::Normal, 38, 980, 160, 118, 52, 48, 72, 94, 12, 540, 380,
     96, 104},
    // ScriptedEvent (must remain 100% untouched)
    {"Dodai", sc::EnemyEncounterTier::ScriptedEvent, 5, 180, 40, 18, 14, 12, 12, 85, 5, 100, 100,
     24, 28},
    {"Beyd", sc::EnemyEncounterTier::ScriptedEvent, 12, 260, 40, 32, 18, 16, 16, 86, 6, 150, 120,
     28, 32},
    {"Nina_Script", sc::EnemyEncounterTier::ScriptedEvent, 14, 220, 90, 26, 14, 20, 34, 88, 8, 120,
     100, 40, 42},
    // MiniBoss
    {"Torast", sc::EnemyEncounterTier::MiniBoss, 8, 380, 40, 36, 18, 14, 16, 88, 6, 160, 140, 34,
     38},
    {"Contest Garr", sc::EnemyEncounterTier::MiniBoss, 18, 980, 90, 68, 32, 22, 26, 90, 8, 620, 520,
     52, 58},
    {"Sample 1", sc::EnemyEncounterTier::MiniBoss, 32, 2100, 240, 104, 48, 36, 56, 92, 10, 1600,
     1200, 88, 96},
    {"Chimera", sc::EnemyEncounterTier::MiniBoss, 36, 2650, 280, 118, 54, 44, 68, 93, 12, 2100,
     1500, 102, 110},
    {"Goo Titan", sc::EnemyEncounterTier::MiniBoss, 38, 3100, 220, 128, 60, 38, 62, 92, 10, 2400,
     1800, 108, 116},
    // MajorBoss
    {"Nue", sc::EnemyEncounterTier::MajorBoss, 6, 420, 60, 44, 20, 18, 22, 90, 8, 180, 150, 44, 48},
    {"Balio&Sunder", sc::EnemyEncounterTier::MajorBoss, 16, 1100, 160, 72, 34, 28, 38, 92, 10, 700,
     600, 68, 72},
    {"Stallion", sc::EnemyEncounterTier::MajorBoss, 20, 1550, 200, 84, 38, 34, 46, 92, 11, 1050,
     850, 78, 84},
    {"Gazer", sc::EnemyEncounterTier::MajorBoss, 24, 2100, 260, 98, 44, 36, 54, 93, 11, 1500, 1150,
     88, 96},
    {"Mikba", sc::EnemyEncounterTier::MajorBoss, 28, 2800, 320, 118, 52, 40, 64, 93, 12, 2400, 1800,
     104, 110},
    {"Elder", sc::EnemyEncounterTier::MajorBoss, 34, 3800, 440, 140, 62, 48, 82, 94, 13, 4100, 2800,
     122, 130},
    {"Dragon Lord", sc::EnemyEncounterTier::MajorBoss, 38, 4600, 520, 154, 70, 54, 92, 94, 14, 5400,
     3400, 132, 142},
    {"Myria", sc::EnemyEncounterTier::MajorBoss, 40, 5200, 600, 162, 74, 56, 98, 95, 14, 6500, 4000,
     140, 148},
    // SuperBoss
    {"Goo King", sc::EnemyEncounterTier::SuperBoss, 42, 5900, 720, 166, 78, 60, 112, 95, 16, 7500,
     5000, 150, 160},
    {"ArchMage", sc::EnemyEncounterTier::SuperBoss, 45, 6800, 999, 178, 86, 68, 132, 95, 16, 9000,
     6000, 165, 175},
    {"Berserker", sc::EnemyEncounterTier::SuperBoss, 45, 7600, 600, 198, 88, 64, 88, 96, 14, 9200,
     6200, 148, 162},
    {"Drak", sc::EnemyEncounterTier::SuperBoss, 48, 8400, 900, 192, 92, 70, 124, 96, 16, 11000,
     7500, 172, 184},
}};

std::size_t CheckpointIdx(int lvl) noexcept
{
    const int clamped = std::min(lvl, 99);
    for (std::size_t i = 0; i < 10U; ++i)
    {
        if (kLevelCheckpoints[i] == clamped)
        {
            return i;
        }
    }
    return 9U;
}

sc::CombatStatBlock BuildPartyStats(const ArchetypeSpec& a, int lvl, bool masters) noexcept
{
    const std::size_t ci = CheckpointIdx(lvl);
    const StatTuple& cum = kRetailGrowth[a.growth_idx][ci];
    const TailAvg& tail = kRetailTail49[a.growth_idx];
    const double over = static_cast<double>(std::max(0, lvl - 99));
    const double l = static_cast<double>(std::min(lvl, 99));

    // Post-99 applies exact 49-row retail tail averages + +1 HP floor matching calc_level.cpp.
    double hp = static_cast<double>(a.base_hp + cum.hp) + (std::max(1.0, tail.hp) * over);
    double ap = static_cast<double>(a.base_ap + cum.ap) + (tail.ap * over);
    double pwr = static_cast<double>(a.base_pwr + cum.pwr) + (tail.pwr * over);
    double def = static_cast<double>(a.base_def + cum.def) + (tail.def * over);
    double agi = static_cast<double>(a.base_agi + cum.agi) + (tail.agi * over);
    double intel = static_cast<double>(a.base_int + cum.intel) + (tail.intel * over);

    // Optional Master-trained bonus (typical Bunyan/Fahl/Emitai/Deis growth profile).
    if (masters)
    {
        const double m_lvls = std::max(0.0, l - 8.0) + (over * 0.45);
        hp += m_lvls * 1.1;
        pwr += m_lvls * 0.55;
        def += m_lvls * 0.40;
        agi += m_lvls * 0.30;
        intel += m_lvls * 0.45;
    }

    if (a.is_dragon)
    {
        hp *= 1.30;
        pwr *= 1.40;
        def *= 1.35;
        agi *= 1.25;
        intel *= 1.35;
    }

    // Smooth retail equipment progression (weapons/armor/accessories).
    const double gear_pwr = 14.0 + (l * 1.65) + (over * 0.40);
    const double gear_def = 10.0 + (l * 1.25) + (over * 0.30);
    const double gear_agi = 2.0 + (l * 0.16);
    const double gear_int = 4.0 + (l * 0.25);

    return sc::CombatStatBlock{
        .max_hp = std::min<std::int64_t>(9999, std::llround(hp)),
        .max_ap = std::min<std::int64_t>(9999, std::llround(ap)),
        .power = std::min<std::int64_t>(999, std::llround(pwr + gear_pwr)),
        .defense = std::min<std::int64_t>(999, std::llround(def + gear_def)),
        .agility = std::min<std::int64_t>(999, std::llround(agi + gear_agi)),
        .intelligence = std::min<std::int64_t>(999, std::llround(intel + gear_int)),
        .level = lvl,
    };
}

sc::CombatStatBlock ScaleEnemy(const EnemyTemplate& e, int target_lvl, sc::ScaleCurve curve,
                               int world_tier, int boss_mode, bool overdrive) noexcept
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
            .boss_scaling_mode = boss_mode,
            .overdrive_scaling = overdrive,
        });
    };
    const bool untouched = e.tier == sc::EnemyEncounterTier::ScriptedEvent ||
                           (sc::IsBossEncounterTier(e.tier) && boss_mode == sc::kBossScalingNative);
    return sc::CombatStatBlock{
        .max_hp = scale(e.hp, sc::EnemyStatKind::Hp),
        .max_ap = scale(e.ap, sc::EnemyStatKind::Ap),
        .power = scale(e.pwr, sc::EnemyStatKind::Power),
        .defense = scale(e.def, sc::EnemyStatKind::Defense),
        .agility = scale(e.agi, sc::EnemyStatKind::Agility),
        .intelligence = scale(e.intel, sc::EnemyStatKind::Intelligence),
        .level = untouched ? e.base_lvl : target_lvl,
    };
}

std::int64_t PartyAttackBase(std::int64_t atk_pwr, std::int64_t enemy_def) noexcept
{
    return std::max<std::int64_t>(1, atk_pwr - enemy_def);
}

std::int64_t EnemyAttackBase(std::int64_t enemy_pwr, std::int64_t party_def) noexcept
{
    return std::max<std::int64_t>(1, enemy_pwr - ((party_def * 3) / 4));
}

struct Metrics
{
    std::int64_t total_checks = 0;
    std::int64_t one_dmg_walls = 0;
    std::int64_t overflows = 0;
    std::int64_t scripted_mutations = 0;
    std::int64_t bad_hit_evade = 0;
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

struct SimRow
{
    std::int64_t p_hp;
    std::int64_t e_hp;
    std::int64_t e_def;
    std::int64_t p_phys;
    std::int64_t p_magic;
    std::int64_t e_hit;
    std::int64_t p_hit;
    std::int64_t p_eva;
    std::int64_t exp_out;
    std::int64_t zenny_out;
    double p_htk;
    double e_htk;
};

SimRow EvalPair(const ArchetypeSpec& arch, const EnemyTemplate& tmpl, int lvl, sc::ScaleCurve curve,
                int world_tier, int boss_mode, int rng_mode, bool overdrive, bool masters) noexcept
{
    const sc::CombatStatBlock p = BuildPartyStats(arch, lvl, masters);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, lvl, curve, world_tier, boss_mode, overdrive);
    const bool is_boss = sc::IsBossEncounterTier(tmpl.tier);
    const bool modern_rng = rng_mode >= 1;
    const bool lucky_rng = rng_mode == 2;
    constexpr std::int32_t kMod = 125;

    const std::int64_t p_hit = sc::EvalPhysicalHitChancePct({
        .raw_accuracy = arch.base_acc,
        .atk_agi = p.agility,
        .def_agi = e.agility,
        .def_evasion = tmpl.eva,
        .atk_level = lvl,
        .def_level = static_cast<std::int32_t>(e.level),
        .is_party_attacker = true,
        .modern_rng = modern_rng,
        .lucky_rng = lucky_rng,
    });
    const std::int64_t p_eva = sc::EvalPhysicalEvadeChancePct({
        .raw_evasion = arch.base_eva,
        .atk_agi = e.agility,
        .def_agi = p.agility,
        .atk_accuracy = tmpl.acc,
        .is_party_defender = true,
        .modern_rng = modern_rng,
        .lucky_rng = lucky_rng,
        .overdrive_scaling = overdrive,
    });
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
        .overdrive_scaling = overdrive,
        .curve = curve,
    });
    const std::int64_t p_magic = sc::ScaleAbilityDamage({
        .value = 26 + (lvl * 2) + (p.intelligence / 2),
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = p,
        .defender = e,
        .magic_int_scaling = kMod,
        .skill_pwr_scaling = kMod,
        .is_party = true,
        .is_boss = is_boss,
        .tier = tmpl.tier,
        .overdrive_scaling = overdrive,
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
    const std::int64_t e_hit = std::max(e_phys, e_spell);
    const std::int64_t p_best = std::max(p_phys, p_magic);
    return SimRow{
        .p_hp = p.max_hp,
        .e_hp = e.max_hp,
        .e_def = e.defense,
        .p_phys = p_phys,
        .p_magic = p_magic,
        .e_hit = e_hit,
        .p_hit = p_hit,
        .p_eva = p_eva,
        .exp_out = exp_out,
        .zenny_out = zenny_out,
        .p_htk =
            static_cast<double>(e.max_hp) / static_cast<double>(std::max<std::int64_t>(1, p_best)),
        .e_htk =
            static_cast<double>(p.max_hp) / static_cast<double>(std::max<std::int64_t>(1, e_hit)),
    };
}

void CheckScenario(sc::ScaleCurve curve, bool overdrive, int boss_mode, int rng_mode,
                   int world_tier, const ArchetypeSpec& arch, const EnemyTemplate& tmpl, int lvl,
                   bool masters, Metrics& m) noexcept
{
    const SimRow r =
        EvalPair(arch, tmpl, lvl, curve, world_tier, boss_mode, rng_mode, overdrive, masters);
    if (tmpl.tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        const sc::CombatStatBlock e =
            ScaleEnemy(tmpl, lvl, curve, world_tier, boss_mode, overdrive);
        if (e.max_hp != tmpl.hp || e.power != tmpl.pwr || e.defense != tmpl.def ||
            e.intelligence != tmpl.intel)
        {
            ++m.scripted_mutations;
        }
    }
    if (r.p_hit < sc::kHitMinPct || r.p_hit > sc::kPercent || r.p_eva < 0 ||
        r.p_eva > sc::kEvadeMaxPct)
    {
        ++m.bad_hit_evade;
    }
    m.min_p_hit = std::min(m.min_p_hit, r.p_hit);
    m.max_p_hit = std::max(m.max_p_hit, r.p_hit);
    m.min_p_eva = std::min(m.min_p_eva, r.p_eva);
    m.max_p_eva = std::max(m.max_p_eva, r.p_eva);

    CheckRange(r.p_phys, sc::kDamageCapUncapped, m);
    CheckRange(r.p_magic, sc::kDamageCapUncapped, m);
    CheckRange(r.e_hit, sc::kDamageCapUncapped, m);
    CheckRange(r.exp_out, sc::kEnemyExpCap, m);
    CheckRange(r.zenny_out, sc::kEnemyZennyCap, m);

    if (world_tier == 0 && !overdrive && boss_mode == sc::kBossScalingTiered &&
        tmpl.tier != sc::EnemyEncounterTier::ScriptedEvent && std::max(r.p_phys, r.p_magic) <= 1)
    {
        ++m.one_dmg_walls;
    }
    ++m.total_checks;
}

void WriteCsv(const std::string& path, bool masters)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open CSV output: " << path << "\n";
        std::exit(2);
    }
    out << "section,curve,overdrive,boss_mode,rng_mode,world_tier,character,enemy,tier,level,"
           "p_hp,e_hp,e_def,p_phys,p_magic,e_hit,p_htk,e_htk,p_hit,p_eva,exp,zenny\n";
    out << std::fixed << std::setprecision(2);
    auto emit = [&](std::string_view section, int ci, bool od, int bm, int rm, int wt,
                    const ArchetypeSpec& a, const EnemyTemplate& e, int lvl)
    {
        const SimRow r =
            EvalPair(a, e, lvl, static_cast<sc::ScaleCurve>(ci), wt, bm, rm, od, masters);
        out << section << ',' << kCurveNames[static_cast<std::size_t>(ci)] << ',' << (od ? 1 : 0)
            << ',' << kBossModeNames[static_cast<std::size_t>(bm)] << ','
            << kRngModeNames[static_cast<std::size_t>(rm)] << ',' << wt << ',' << a.name << ','
            << e.name << ',' << static_cast<int>(e.tier) << ',' << lvl << ',' << r.p_hp << ','
            << r.e_hp << ',' << r.e_def << ',' << r.p_phys << ',' << r.p_magic << ',' << r.e_hit
            << ',' << r.p_htk << ',' << r.e_htk << ',' << r.p_hit << ',' << r.p_eva << ','
            << r.exp_out << ',' << r.zenny_out << '\n';
    };

    // 1. All 5 curves + Overdrive toggle vs Myria across all 12 levels (Ryu, DT=0, Tiered, Modern)
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        for (bool od : {false, true})
        {
            for (int lvl : kLevelCheckpoints)
            {
                emit("curves", ci, od, sc::kBossScalingTiered, 1, 0, kArchetypes[0], kEnemies[20],
                     lvl);
            }
        }
    }
    // 2. Dragon Trials -5..+16 vs Myria at Lv 50 and Lv 99 (Balanced, Ryu, Tiered, Modern)
    for (int wt : kDragonTrials)
    {
        emit("dragon_trials", 1, false, sc::kBossScalingTiered, 1, wt, kArchetypes[0], kEnemies[20],
             50);
        emit("dragon_trials", 1, false, sc::kBossScalingTiered, 1, wt, kArchetypes[0], kEnemies[20],
             99);
    }
    // 3. Hit% / Evade% matrix: all 8 characters x 3 RNG modes vs Myria Lv 50 (Balanced, DT=0)
    for (const auto& a : kArchetypes)
    {
        for (int rm = 0; rm < 3; ++rm)
        {
            emit("hit_evade", 1, false, sc::kBossScalingTiered, rm, 0, a, kEnemies[20], 50);
        }
    }
    // 4. Representative enemy arc sweep across all 25 enemies at Lv 50 (Balanced, Ryu, DT=0)
    for (const auto& e : kEnemies)
    {
        emit("roster", 1, false, sc::kBossScalingTiered, 1, 0, kArchetypes[0], e, 50);
    }
}

void WriteMarkdownReport(const std::string& path, const Metrics& m, bool masters)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open Markdown output: " << path << "\n";
        std::exit(2);
    }
    out << "# Scaling Simulation Report\n\n"
        << "Generated by `tools/sim_scaling.cpp` using the exact retail `g_LevelGrowth` cumulative "
           "stat tables for all 7 playable characters plus Kaiser Dragon, 25 representative "
           "enemies "
           "across all 5 encounter tiers, 5 scaling curves, Overdrive toggle, 3 boss scaling "
           "modes, 3 RNG modes, Dragon Trials `-5..+16`, and 12 level checkpoints (`3..255`).\n\n"
        << "## Summary Invariants\n\n"
        << "- Total scenarios simulated: **" << m.total_checks << "**"
        << (masters ? " (Master-trained)" : " (Base retail growth + gear)") << "\n"
        << "- Overflows: **" << m.overflows << "**\n"
        << "- One-damage walls (DT=0, Tiered, non-Scripted): **" << m.one_dmg_walls << "**\n"
        << "- Scripted encounter mutations: **" << m.scripted_mutations << "**\n"
        << "- Out-of-band Hit/Evade results: **" << m.bad_hit_evade << "**\n"
        << "- Party Hit% band: **[" << m.min_p_hit << "%, " << m.max_p_hit << "%]**\n"
        << "- Party Evade% band: **[" << m.min_p_eva << "%, " << m.max_p_eva << "%]**\n\n"
        << "## Visuals\n\n"
        << "![Scaling curves across Lv 3..255](../assets/sim_scaling_curves.svg)\n\n"
        << "![Dragon Trials -5..+16 vs Myria Lv 50](../assets/sim_dragon_trials.svg)\n\n"
        << "![Hit% and Evade% matrix across all 8 characters](../assets/sim_hit_evade_matrix.svg)"
           "\n\n"
        << "## Balanced vs Myria Lv 50 (Dragon Trials `-5..+16`, Ryu, Modern RNG)\n\n"
        << "| DT | Enemy HP | Enemy DEF | Ryu Phys | Ryu Magic | P->E HTK | E->P Hit | E->P HTK | "
           "Hit% | Evade% |\n"
        << "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    out << std::fixed << std::setprecision(1);
    for (int wt : kDragonTrials)
    {
        const SimRow r = EvalPair(kArchetypes[0], kEnemies[20], 50, sc::ScaleCurve::Balanced, wt,
                                  sc::kBossScalingTiered, 1, false, masters);
        out << "| " << wt << " | " << r.e_hp << " | " << r.e_def << " | " << r.p_phys << " | "
            << r.p_magic << " | " << r.p_htk << " | " << r.e_hit << " | " << r.e_htk << " | "
            << r.p_hit << "% | " << r.p_eva << "% |\n";
    }
    out << "\n## Hit% and Evade% Matrix (Myria Lv 50, Balanced, DT=0)\n\n"
        << "| Character | Original Hit% | Modern Hit% | Lucky Hit% | Original Eva% | Modern Eva% | "
           "Lucky Eva% |\n"
        << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (const auto& a : kArchetypes)
    {
        const SimRow o = EvalPair(a, kEnemies[20], 50, sc::ScaleCurve::Balanced, 0,
                                  sc::kBossScalingTiered, 0, false, masters);
        const SimRow md = EvalPair(a, kEnemies[20], 50, sc::ScaleCurve::Balanced, 0,
                                   sc::kBossScalingTiered, 1, false, masters);
        const SimRow lk = EvalPair(a, kEnemies[20], 50, sc::ScaleCurve::Balanced, 0,
                                   sc::kBossScalingTiered, 2, false, masters);
        out << "| " << a.name << " | " << o.p_hit << "% | " << md.p_hit << "% | " << lk.p_hit
            << "% | " << o.p_eva << "% | " << md.p_eva << "% | " << lk.p_eva << "% |\n";
    }
    out << "\n## Curve Comparison vs Myria Lv 50 (DT=0, Ryu, Modern RNG)\n\n"
        << "| Curve | Overdrive | Enemy HP | Enemy DEF | Ryu Phys | Ryu Magic | P->E HTK | E->P "
           "HTK "
           "|\n"
        << "| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        for (bool od : {false, true})
        {
            const SimRow r =
                EvalPair(kArchetypes[0], kEnemies[20], 50, static_cast<sc::ScaleCurve>(ci), 0,
                         sc::kBossScalingTiered, 1, od, masters);
            out << "| " << kCurveNames[static_cast<std::size_t>(ci)] << " | " << (od ? "On" : "Off")
                << " | " << r.e_hp << " | " << r.e_def << " | " << r.p_phys << " | " << r.p_magic
                << " | " << r.p_htk << " | " << r.e_htk << " |\n";
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    std::string csv_path;
    std::string md_path;
    bool masters = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--write-csv" && i + 1 < argc)
        {
            csv_path = argv[++i];
        }
        else if (arg == "--write-md" && i + 1 < argc)
        {
            md_path = argv[++i];
        }
        else if (arg == "--masters")
        {
            masters = true;
        }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    Metrics m{};
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        const auto curve = static_cast<sc::ScaleCurve>(ci);
        for (bool od : {false, true})
        {
            for (int bm = 0; bm <= sc::kMaxBossScalingMode; ++bm)
            {
                for (int rm = 0; rm < 3; ++rm)
                {
                    for (int wt : kDragonTrials)
                    {
                        for (const auto& arch : kArchetypes)
                        {
                            for (const auto& tmpl : kEnemies)
                            {
                                for (int lvl : kLevelCheckpoints)
                                {
                                    CheckScenario(curve, od, bm, rm, wt, arch, tmpl, lvl, masters,
                                                  m);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    std::cout << "Simulated " << m.total_checks
              << " scenarios across 5 curves x 2 overdrive x 3 boss modes x 3 RNG modes x "
                 "7 trials x 8 characters x 25 enemies x 12 levels.\n";
    std::cout << "Overflows: " << m.overflows << "  1-dmg walls: " << m.one_dmg_walls
              << "  Scripted mutations: " << m.scripted_mutations
              << "  Bad Hit/Eva: " << m.bad_hit_evade << "\n";
    std::cout << "Party Hit% band: [" << m.min_p_hit << "%, " << m.max_p_hit << "%]"
              << "  Party Evade% band: [" << m.min_p_eva << "%, " << m.max_p_eva << "%]\n";

    if (!csv_path.empty())
    {
        WriteCsv(csv_path, masters);
    }
    if (!md_path.empty())
    {
        WriteMarkdownReport(md_path, m, masters);
    }

    if (m.overflows != 0 || m.one_dmg_walls != 0 || m.scripted_mutations != 0 ||
        m.bad_hit_evade != 0)
    {
        std::cerr << "FAIL: scaling invariants violated!\n";
        return 1;
    }
    return 0;
}
