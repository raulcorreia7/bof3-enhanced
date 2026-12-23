// Exhaustive scaling, recovery, dragon form, and master simulator using exact retail
// g_LevelGrowth cumulative stat curves for all 7 playable characters (Ryu, Nina, Garr,
// Teepo, Rei, Momo, Peco), all 9 forms (Human + 8 Dragon forms with authentic modifiers
// and AP upkeep), 7 Master archetypes, 25 representative enemies across all 5 tiers,
// 5 scaling curves, Overdrive toggle, 3 boss scaling modes, 3 RNG modes, and Dragon
// Trials -5..+16 across 12 level checkpoints (3..255).
//
// Build & run:
//   g++ -std=c++23 -O3 -Wall -Wextra -Werror -Isrc/api tools/sim_scaling.cpp -o /tmp/sim_scaling
//   /tmp/sim_scaling --write-csv docs/simulations/scaling_matrix.csv --write-md
//   docs/simulations/scaling_report.md

#include "runtime/scaling_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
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

struct MasterSpec
{
    std::string_view name;
    double hp;
    double ap;
    double pwr;
    double def;
    double agi;
    double intel;
};

struct DragonFormSpec
{
    std::string_view name;
    double hp_mul;
    double pwr_mul;
    double def_mul;
    double agi_mul;
    double int_mul;
    int ap_init_cost;
    int ap_per_turn;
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

constexpr std::array<int, 12> kLevelCheckpoints = {3, 5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255};
constexpr std::array<int, 7> kDragonTrials = {-5, -2, 0, 4, 8, 12, 16};
constexpr std::array<std::string_view, 9> kCurveNames = {
    "Classic",     "Balanced",    "Dynamic",      "Tactical",   "Overdrive",
    "GlassCannon", "ArcaneSurge", "IronVanguard", "ChaosTrial",
};
constexpr std::array<std::string_view, 3> kBossModeNames = {
    "Native",
    "LevelMatched",
    "TieredBosses",
};
constexpr std::array<std::string_view, 4> kRngModeNames = {
    "Legacy",
    "ModernFair",
    "LuckyAssisted",
    "ModernXoshiro",
};

// Canonical Lv 1 starting bases mapped onto the 7 exact retail g_LevelGrowth indices.
constexpr std::array<ArchetypeSpec, 7> kCharacters = {{
    {"Ryu", 25, 10, 14, 10, 9, 8, 94, 12, 8, 0},
    {"Nina", 20, 18, 8, 7, 10, 14, 92, 14, 5, 1},
    {"Garr", 32, 8, 18, 14, 6, 6, 90, 8, 7, 2},
    {"Teepo", 26, 12, 14, 10, 10, 9, 94, 12, 8, 3},
    {"Rei", 24, 10, 12, 9, 14, 9, 95, 18, 12, 4},
    {"Momo", 24, 15, 11, 9, 7, 13, 86, 10, 6, 5},
    {"Peco", 34, 10, 15, 13, 5, 5, 91, 9, 10, 6},
}};

// 7 Master archetypes (per-level stat deltas starting at Lv 8).
constexpr std::array<MasterSpec, 7> kMasters = {{
    {"None", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0},
    {"Bunyan", 2.0, -3.0, 2.0, 1.0, 0.0, 0.0},
    {"Mygas", -1.0, 1.0, -1.0, -1.0, 0.0, 2.0},
    {"Fahl", 4.0, -3.0, 1.0, 3.0, -1.0, -3.0},
    {"Meryleep", -1.0, 0.0, -1.0, -1.0, 2.0, 0.0},
    {"Deis", -3.0, 3.0, 1.0, -1.0, 1.0, 3.0},
    {"Ladon", -6.0, -6.0, 2.0, 2.0, 2.0, 2.0},
}};

// Human + 8 Dragon forms with authentic BoF3 multipliers and AP upkeep.
constexpr std::array<DragonFormSpec, 9> kForms = {{
    {"Human", 1.00, 1.00, 1.00, 1.00, 1.00, 0, 0},
    {"Whelp", 1.15, 1.25, 1.15, 1.00, 1.15, 4, 2},
    {"Warrior", 1.25, 1.40, 1.30, 1.05, 1.20, 8, 5},
    {"Myrmidon", 1.20, 1.45, 1.20, 1.25, 1.25, 10, 6},
    {"Behemoth", 1.45, 1.50, 1.40, 0.85, 1.10, 10, 7},
    {"Trygon", 1.30, 1.35, 1.25, 1.15, 1.35, 12, 8},
    {"Tiamat", 1.35, 1.40, 1.35, 1.10, 1.45, 14, 9},
    {"Pygmy", 1.10, 1.20, 1.10, 1.30, 1.20, 6, 3},
    {"Kaiser", 1.40, 1.55, 1.45, 1.30, 1.45, 16, 10},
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

// 25 representative enemies covering all 5 encounter tiers and every story arc.
constexpr std::array<EnemyTemplate, 25> kEnemies = {{
    {"Goblin", sc::EnemyEncounterTier::Normal, 2, 24, 0, 12, 6, 6, 4, 82, 4, 6, 8, 8, 10},
    {"Eye Goo", sc::EnemyEncounterTier::Normal, 4, 48, 12, 18, 9, 9, 10, 84, 6, 12, 14, 12, 14},
    {"Orc", sc::EnemyEncounterTier::Normal, 10, 155, 20, 36, 18, 16, 14, 88, 6, 48, 45, 18, 22},
    {"Bolt Lord", sc::EnemyEncounterTier::Normal, 24, 420, 80, 74, 34, 32, 42, 91, 9, 210, 160, 34,
     38},
    {"Nightmare", sc::EnemyEncounterTier::Normal, 38, 980, 160, 118, 52, 48, 72, 94, 12, 540, 380,
     50, 56},
    {"Dodai", sc::EnemyEncounterTier::ScriptedEvent, 5, 180, 40, 18, 14, 12, 12, 85, 5, 100, 100,
     14, 16},
    {"Beyd", sc::EnemyEncounterTier::ScriptedEvent, 12, 260, 40, 32, 18, 16, 16, 86, 6, 150, 120,
     16, 18},
    {"Nina_Script", sc::EnemyEncounterTier::ScriptedEvent, 14, 220, 90, 26, 14, 20, 34, 88, 8, 120,
     100, 22, 24},
    {"Torast", sc::EnemyEncounterTier::MiniBoss, 8, 380, 40, 36, 18, 14, 16, 88, 6, 160, 140, 20,
     22},
    {"Contest Garr", sc::EnemyEncounterTier::MiniBoss, 18, 980, 90, 68, 32, 22, 26, 90, 8, 620, 520,
     28, 32},
    {"Sample 1", sc::EnemyEncounterTier::MiniBoss, 32, 2100, 240, 104, 48, 36, 56, 92, 10, 1600,
     1200, 44, 48},
    {"Chimera", sc::EnemyEncounterTier::MiniBoss, 36, 2650, 280, 118, 54, 44, 68, 93, 12, 2100,
     1500, 50, 54},
    {"Goo Titan", sc::EnemyEncounterTier::MiniBoss, 38, 3100, 220, 128, 60, 38, 62, 92, 10, 2400,
     1800, 52, 56},
    {"Nue", sc::EnemyEncounterTier::MajorBoss, 6, 420, 60, 44, 20, 18, 22, 90, 8, 180, 150, 24, 28},
    {"Balio&Sunder", sc::EnemyEncounterTier::MajorBoss, 16, 1100, 160, 72, 34, 28, 38, 92, 10, 700,
     600, 34, 38},
    {"Stallion", sc::EnemyEncounterTier::MajorBoss, 20, 1550, 200, 84, 38, 34, 46, 92, 11, 1050,
     850, 38, 42},
    {"Gazer", sc::EnemyEncounterTier::MajorBoss, 24, 2100, 260, 98, 44, 36, 54, 93, 11, 1500, 1150,
     42, 46},
    {"Mikba", sc::EnemyEncounterTier::MajorBoss, 28, 2800, 320, 118, 52, 40, 64, 93, 12, 2400, 1800,
     46, 50},
    {"Elder", sc::EnemyEncounterTier::MajorBoss, 34, 3800, 440, 140, 62, 48, 82, 94, 13, 4100, 2800,
     50, 54},
    {"Dragon Lord", sc::EnemyEncounterTier::SuperBoss, 38, 18000, 520, 154, 70, 54, 92, 94, 14,
     5400, 3400, 52, 56},
    {"Myria", sc::EnemyEncounterTier::SuperBoss, 40, 20000, 600, 162, 74, 56, 98, 95, 14, 6500,
     4000, 54, 58},
    {"Goo King", sc::EnemyEncounterTier::SuperBoss, 42, 5900, 720, 166, 78, 60, 112, 95, 16, 7500,
     5000, 60, 64},
    {"ArchMage", sc::EnemyEncounterTier::SuperBoss, 45, 6800, 999, 178, 86, 68, 132, 95, 16, 9000,
     6000, 66, 72},
    {"Berserker", sc::EnemyEncounterTier::SuperBoss, 45, 7600, 600, 198, 88, 64, 88, 96, 14, 9200,
     6200, 62, 68},
    {"Drak", sc::EnemyEncounterTier::SuperBoss, 48, 8400, 900, 192, 92, 70, 124, 96, 16, 11000,
     7500, 70, 76},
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

sc::CombatStatBlock BuildPartyStats(const ArchetypeSpec& a, const MasterSpec& master,
                                    const DragonFormSpec& form, int lvl) noexcept
{
    const std::size_t ci = CheckpointIdx(lvl);
    const StatTuple& cum = kRetailGrowth[a.growth_idx][ci];
    const TailAvg& tail = kRetailTail49[a.growth_idx];
    const double over = static_cast<double>(std::max(0, lvl - 99));
    const double l = static_cast<double>(std::min(lvl, 99));
    const double m_lvls = std::min(30.0, std::max(0.0, l - 8.0)) + (over * 0.25);

    double hp = static_cast<double>(a.base_hp + cum.hp) + (std::max(1.0, tail.hp) * over) +
                (master.hp * m_lvls);
    double ap = static_cast<double>(a.base_ap + cum.ap) + (tail.ap * over) + (master.ap * m_lvls);
    double pwr =
        static_cast<double>(a.base_pwr + cum.pwr) + (tail.pwr * over) + (master.pwr * m_lvls);
    double def =
        static_cast<double>(a.base_def + cum.def) + (tail.def * over) + (master.def * m_lvls);
    double agi =
        static_cast<double>(a.base_agi + cum.agi) + (tail.agi * over) + (master.agi * m_lvls);
    double intel =
        static_cast<double>(a.base_int + cum.intel) + (tail.intel * over) + (master.intel * m_lvls);

    hp = std::max(20.0, hp) * form.hp_mul;
    ap = std::max(12.0, ap);
    pwr = std::max(6.0, pwr) * form.pwr_mul;
    def = std::max(4.0, def) * form.def_mul;
    agi = std::max(4.0, agi) * form.agi_mul;
    intel = std::max(4.0, intel) * form.int_mul;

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

int SimulateDragonUptimeTurns(std::int64_t max_ap, const DragonFormSpec& form,
                              std::int64_t& underflows) noexcept
{
    if (form.ap_per_turn <= 0)
    {
        return 0;
    }
    std::int64_t ap = max_ap - form.ap_init_cost;
    if (ap <= 0)
    {
        return 0;
    }
    int turns = 0;
    while (ap >= form.ap_per_turn && turns < 99)
    {
        const std::int64_t next = ap - form.ap_per_turn;
        if (next < 0)
        {
            ++underflows;
            break;
        }
        ap = next;
        ++turns;
    }
    return turns;
}

sc::CombatStatBlock ScaleEnemy(const EnemyTemplate& e, int target_lvl, sc::ScaleCurve curve,
                               int world_tier, int boss_mode, bool overdrive) noexcept
{
    const auto scale = [&](std::int64_t val, sc::EnemyStatKind kind)
    {
        return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildEnemyStatPlan({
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
            .party_avg_level = target_lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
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

struct SimRow
{
    std::int64_t p_hp;
    std::int64_t p_ap;
    std::int64_t e_hp;
    std::int64_t e_pwr;
    std::int64_t e_def;
    std::int64_t p_phys;
    std::int64_t p_magic;
    std::int64_t e_hit;
    std::int64_t p_hit;
    std::int64_t p_eva;
    std::int64_t revive_hit;
    std::int64_t status_hit;
    std::int64_t heal_amt;
    std::int64_t item_dmg;
    std::int64_t item_heal;
    std::int64_t weapon_eff_dmg;
    std::int64_t armor_eff_heal;
    std::int64_t buff_delta;
    std::int64_t debuff_delta;
    std::int32_t spell_crit_pct;
    std::int64_t regen_amt;
    std::int64_t pct_hp_dmg;
    std::int32_t player_growth_pct;
    double heal_pct_max_hp;
    int dragon_turns;
    double p_htk;
    double e_htk;
};

SimRow EvalPair(const ArchetypeSpec& arch, const MasterSpec& master, const DragonFormSpec& form,
                const EnemyTemplate& tmpl, int lvl, sc::ScaleCurve curve, int world_tier,
                int boss_mode, int rng_mode, bool overdrive) noexcept
{
    const sc::CombatStatBlock p = BuildPartyStats(arch, master, form, lvl);
    const sc::CombatStatBlock e = ScaleEnemy(tmpl, lvl, curve, world_tier, boss_mode, overdrive);
    const bool is_boss = sc::IsBossEncounterTier(tmpl.tier);
    const bool modern_rng = rng_mode == 1;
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
        .curve = curve,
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
        .curve = curve,
    });
    const std::int64_t revive_hit = sc::EvalReviveHitChancePct({
        .raw_hit_pct = sc::kReviveClassicHitPct,
        .is_party_target = true,
        .modern_rng = modern_rng,
        .lucky_rng = lucky_rng,
        .scaling_active = true,
        .curve = curve,
    });
    const std::int64_t status_hit = sc::EvalStatusAbilityHitChancePct({
        .base_hit_pct = 70,
        .atk_int = p.intelligence,
        .def_int = e.intelligence,
        .resistance_pct = 100,
        .same_side_helpful = false,
        .is_party_caster = true,
        .modern_rng = modern_rng,
        .lucky_rng = lucky_rng,
        .curve = curve,
    });
    const std::int64_t p_phys = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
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
    }));
    const std::int64_t p_magic =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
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
        }));
    const std::int64_t e_phys = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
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
    }));
    const std::int64_t e_spell =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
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
        }));
    // Representative party healing spell: Heal (early) -> Rejuvenate (mid) -> Restore (late).
    const std::int64_t base_heal = lvl >= 40 ? 150 : (lvl >= 15 ? 80 : 30);
    const std::int64_t heal_amt = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildHealPlan({
        .value = base_heal,
        .caster_int = p.intelligence,
        .target_hp = p.max_hp / 3,
        .target_max_hp = p.max_hp,
        .healing_int_scaling = kMod,
        .world_tier = world_tier,
        .is_party = true,
        .overdrive_scaling = overdrive,
        .curve = curve,
    }));
    std::int64_t dummy_uf = 0;
    const int d_turns = SimulateDragonUptimeTurns(p.max_ap, form, dummy_uf);
    const std::int64_t item_dmg = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
        .value = 120,
        .kind = sc::ItemEffectKind::Damage,
        .source = sc::ItemUseSource::Consumable,
        .user_int = p.intelligence,
        .user_pwr = p.power,
        .defender_int = e.intelligence,
        .magic_int_scaling = kMod,
        .world_tier = world_tier,
        .is_party = true,
        .overdrive_scaling = overdrive,
        .curve = curve,
    }));
    const std::int64_t item_heal = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
        .value = 150,
        .kind = sc::ItemEffectKind::HealHp,
        .source = sc::ItemUseSource::Consumable,
        .user_int = p.intelligence,
        .target_hp = p.max_hp / 3,
        .target_max_pool = p.max_hp,
        .healing_int_scaling = kMod,
        .world_tier = world_tier,
        .is_party = true,
        .overdrive_scaling = overdrive,
        .curve = curve,
    }));
    const std::int64_t weapon_eff_dmg =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
            .value = 120,
            .kind = sc::ItemEffectKind::Damage,
            .source = sc::ItemUseSource::WeaponEffect,
            .user_int = p.intelligence,
            .user_pwr = p.power,
            .defender_int = e.intelligence,
            .magic_int_scaling = kMod,
            .world_tier = world_tier,
            .is_party = true,
            .overdrive_scaling = overdrive,
            .curve = curve,
        }));
    const std::int64_t armor_eff_heal =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
            .value = 150,
            .kind = sc::ItemEffectKind::HealHp,
            .source = sc::ItemUseSource::ArmorEffect,
            .user_int = p.intelligence,
            .target_hp = p.max_hp / 3,
            .target_max_pool = p.max_hp,
            .healing_int_scaling = kMod,
            .world_tier = world_tier,
            .is_party = true,
            .overdrive_scaling = overdrive,
            .curve = curve,
        }));
    const std::int64_t buff_delta = sc::EvalStatChangeDelta({
        .delta = 10,
        .atk_int = p.intelligence,
        .is_party_caster = true,
        .overdrive_scaling = overdrive,
        .scaling_active = true,
        .curve = curve,
        .world_tier = world_tier,
    });
    const std::int64_t debuff_delta = sc::EvalStatChangeDelta({
        .delta = -20,
        .atk_int = p.intelligence,
        .def_int = e.intelligence,
        .is_party_caster = true,
        .is_boss_target = is_boss,
        .overdrive_scaling = overdrive,
        .scaling_active = true,
        .tier = tmpl.tier,
        .curve = curve,
        .world_tier = world_tier,
    });
    const std::int32_t spell_crit_rng_bonus =
        lucky_rng ? sc::kSpellCritLuckyBonus : (modern_rng ? sc::kSpellCritModernBonus : 0);
    const std::int32_t spell_crit_pct = sc::EvalSpellCritChancePct({
        .base_pct = 8,
        .caster_int = p.intelligence,
        .target_int = e.intelligence,
        .caster_phys_crit = arch.base_crit,
        .is_party = true,
        .curve = curve,
        .rng_bonus_pct = spell_crit_rng_bonus,
        .overdrive_scaling = overdrive,
    });
    const std::int64_t regen_amt = sc::ScaleRegenStep({
        .kind = sc::RegenKind::Equipment,
        .value = 100,
        .max_pool = p.max_hp,
        .percent = 0,
        .curve = curve,
        .world_tier = world_tier,
    });
    const std::int64_t pct_hp_dmg =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 100,
            .category = sc::AbilityScaleCategory::PercentHp,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = kMod,
            .skill_pwr_scaling = kMod,
            .is_party = true,
            .overdrive_scaling = overdrive,
            .curve = curve,
        }));
    const std::int32_t growth_pct =
        sc::GetScaleCurveProfile(curve).player_growth_pct +
        (sc::HeroicBoostActive(curve, overdrive) ? sc::kOverdriveGrowthBonusPct : 0) +
        sc::EvalDynamicDifficultyCoupling(world_tier, lvl, curve).growth_bonus_pct;
    const std::int64_t e_hit = std::max(e_phys, e_spell);
    const std::int64_t p_best = std::max(p_phys, p_magic);
    return SimRow{
        .p_hp = p.max_hp,
        .p_ap = p.max_ap,
        .e_hp = e.max_hp,
        .e_pwr = e.power,
        .e_def = e.defense,
        .p_phys = p_phys,
        .p_magic = p_magic,
        .e_hit = e_hit,
        .p_hit = p_hit,
        .p_eva = p_eva,
        .revive_hit = revive_hit,
        .status_hit = status_hit,
        .heal_amt = heal_amt,
        .item_dmg = item_dmg,
        .item_heal = item_heal,
        .weapon_eff_dmg = weapon_eff_dmg,
        .armor_eff_heal = armor_eff_heal,
        .buff_delta = buff_delta,
        .debuff_delta = debuff_delta,
        .spell_crit_pct = spell_crit_pct,
        .regen_amt = regen_amt,
        .pct_hp_dmg = pct_hp_dmg,
        .player_growth_pct = growth_pct,
        .heal_pct_max_hp = (100.0 * static_cast<double>(heal_amt)) /
                           static_cast<double>(std::max<std::int64_t>(1, p.max_hp)),
        .dragon_turns = d_turns,
        .p_htk =
            static_cast<double>(e.max_hp) / static_cast<double>(std::max<std::int64_t>(1, p_best)),
        .e_htk =
            static_cast<double>(p.max_hp) / static_cast<double>(std::max<std::int64_t>(1, e_hit)),
    };
}

struct Metrics
{
    std::int64_t total_checks = 0;
    std::int64_t one_dmg_walls = 0;
    std::int64_t overflows = 0;
    std::int64_t scripted_mutations = 0;
    std::int64_t bad_hit_evade = 0;
    std::int64_t ap_underflows = 0;
    std::int64_t bad_revive = 0;
    std::int64_t bad_status = 0;
    std::int64_t bad_buff_debuff = 0;
    std::int64_t low_heal_cases = 0;
    std::int64_t low_dragon_uptime = 0;
    std::int64_t low_ttd_cases = 0;
    std::int64_t min_p_hit = 100;
    std::int64_t max_p_hit = 0;
    std::int64_t min_p_eva = 100;
    std::int64_t max_p_eva = 0;
    double min_nina_ttd_l50 = 999.0;
    double min_late_heal_pct = 999.0;
    int min_kaiser_turns_l50 = 999;
};

void WriteCsv(const std::string& path)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open CSV output: " << path << "\n";
        std::exit(2);
    }
    out << "section,curve,overdrive,boss_mode,rng_mode,world_tier,character,master,form,enemy,"
           "tier,level,p_hp,p_ap,e_hp,e_pwr,e_def,p_phys,p_magic,e_hit,p_htk,e_htk,p_hit,p_eva,"
           "revive_hit,status_hit,heal_amt,heal_pct,dragon_turns,player_growth_pct,item_dmg,"
           "item_heal,weapon_eff_dmg,armor_eff_heal,buff_delta,debuff_delta,spell_crit_pct,"
           "regen_amt,pct_hp_dmg\n";
    out << std::fixed << std::setprecision(2);
    auto emit = [&](std::string_view section, int ci, bool od, int bm, int rm, int wt,
                    const ArchetypeSpec& a, const MasterSpec& ms, const DragonFormSpec& f,
                    const EnemyTemplate& e, int lvl)
    {
        const SimRow r =
            EvalPair(a, ms, f, e, lvl, static_cast<sc::ScaleCurve>(ci), wt, bm, rm, od);
        out << section << ',' << kCurveNames[static_cast<std::size_t>(ci)] << ',' << (od ? 1 : 0)
            << ',' << kBossModeNames[static_cast<std::size_t>(bm)] << ','
            << kRngModeNames[static_cast<std::size_t>(rm)] << ',' << wt << ',' << a.name << ','
            << ms.name << ',' << f.name << ',' << e.name << ',' << static_cast<int>(e.tier) << ','
            << lvl << ',' << r.p_hp << ',' << r.p_ap << ',' << r.e_hp << ',' << r.e_pwr << ','
            << r.e_def << ',' << r.p_phys << ',' << r.p_magic << ',' << r.e_hit << ',' << r.p_htk
            << ',' << r.e_htk << ',' << r.p_hit << ',' << r.p_eva << ',' << r.revive_hit << ','
            << r.status_hit << ',' << r.heal_amt << ',' << r.heal_pct_max_hp << ','
            << r.dragon_turns << ',' << r.player_growth_pct << ',' << r.item_dmg << ','
            << r.item_heal << ',' << r.weapon_eff_dmg << ',' << r.armor_eff_heal << ','
            << r.buff_delta << ',' << r.debuff_delta << ',' << r.spell_crit_pct << ','
            << r.regen_amt << ',' << r.pct_hp_dmg << '\n';
    };

    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        for (bool od : {false, true})
        {
            for (int lvl : kLevelCheckpoints)
            {
                emit("curves", ci, od, sc::kBossScalingTiered, 1, 0, kCharacters[0], kMasters[0],
                     kForms[0], kEnemies[20], lvl);
            }
        }
    }
    for (int wt : kDragonTrials)
    {
        emit("dragon_trials", 1, false, sc::kBossScalingTiered, 1, wt, kCharacters[0], kMasters[0],
             kForms[0], kEnemies[20], 50);
    }
    for (const auto& a : kCharacters)
    {
        for (int rm = 0; rm < 4; ++rm)
        {
            emit("hit_evade", 1, false, sc::kBossScalingTiered, rm, 0, a, kMasters[0], kForms[0],
                 kEnemies[20], 50);
        }
    }
    for (const auto& f : kForms)
    {
        emit("dragons", 1, false, sc::kBossScalingTiered, 1, 0, kCharacters[0], kMasters[0], f,
             kEnemies[20], 50);
    }
    for (const auto& ms : kMasters)
    {
        emit("masters", 1, false, sc::kBossScalingTiered, 1, 0, kCharacters[0], ms, kForms[0],
             kEnemies[20], 50);
    }
    for (const auto& a : kCharacters)
    {
        for (int lvl : {30, 50, 99})
        {
            emit("recovery", 1, false, sc::kBossScalingTiered, 1, 0, a, kMasters[0], kForms[0],
                 kEnemies[20], lvl);
        }
    }
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        for (bool od : {false, true})
        {
            for (int lvl : {15, 50, 99, 255})
            {
                emit("all_domains", ci, od, sc::kBossScalingTiered, 1, 0, kCharacters[0],
                     kMasters[0], kForms[0], kEnemies[20], lvl);
            }
        }
    }
}

void WriteMarkdownReport(const std::string& path, const Metrics& m)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open Markdown output: " << path << "\n";
        std::exit(2);
    }
    out << "# Scaling, Recovery, Dragon, and Master Simulation Report\n\n"
        << "Generated by `tools/sim_scaling.cpp` using the exact retail `g_LevelGrowth` cumulative "
           "tables for all 7 playable characters, 9 forms (Human + 8 Dragon forms), 7 Master "
           "archetypes, 25 enemies across all 5 encounter tiers, 5 scaling curves, Overdrive "
           "toggle, 3 boss scaling modes, 4 RNG modes, Dragon Trials `-5..+16`, and 12 level "
           "checkpoints (`3..255`).\n\n"
        << "## Summary Invariants & Sweet Spots\n\n"
        << "- Total scenarios simulated: **" << m.total_checks << "**\n"
        << "- Overflows: **" << m.overflows << "**\n"
        << "- One-damage walls (DT=0, Tiered, non-Scripted): **" << m.one_dmg_walls << "**\n"
        << "- Scripted encounter mutations: **" << m.scripted_mutations << "**\n"
        << "- AP underflows: **" << m.ap_underflows << "**\n"
        << "- Out-of-band Hit/Evade: **" << m.bad_hit_evade << "**\n"
        << "- Bad Revive Hit% (Modern): **" << m.bad_revive << "**\n"
        << "- Bad Status Hit% (non-immune): **" << m.bad_status << "**\n"
        << "- Party Hit% band: **[" << m.min_p_hit << "%, " << m.max_p_hit << "%]**\n"
        << "- Party Evade% band: **[" << m.min_p_eva << "%, " << m.max_p_eva << "%]**\n"
        << std::fixed << std::setprecision(1) << "- Nina TTD vs Myria Lv 50 (DT=0, Balanced): **"
        << m.min_nina_ttd_l50 << " hits**\n"
        << "- Late-game Heal% of Max HP (Lv 50..99, min): **" << m.min_late_heal_pct << "%**\n"
        << "- Kaiser Dragon uptime at Lv 50: **" << m.min_kaiser_turns_l50 << " turns**\n\n"
        << "## Visuals\n\n"
        << "![Scaling curves across Lv 3..255](../assets/sim_scaling_curves.svg)\n\n"
        << "![Dragon Trials -5..+16 vs Myria Lv 50](../assets/sim_dragon_trials.svg)\n\n"
        << "![Hit% and Evade% matrix across all 7 characters](../assets/sim_hit_evade_matrix.svg)"
           "\n\n"
        << "![Recovery and Dragon form uptime](../assets/sim_recovery_dragons.svg)\n\n"
        << "## Dragon Form Uptime & Power (Ryu Lv 50, Balanced, DT=0)\n\n"
        << "| Form | HP | AP | Phys | Magic | P->E HTK | E->P HTK | Uptime Turns |\n"
        << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (const auto& f : kForms)
    {
        const SimRow r = EvalPair(kCharacters[0], kMasters[0], f, kEnemies[20], 50,
                                  sc::ScaleCurve::Balanced, 0, sc::kBossScalingTiered, 1, false);
        out << "| " << f.name << " | " << r.p_hp << " | " << r.p_ap << " | " << r.p_phys << " | "
            << r.p_magic << " | " << r.p_htk << " | " << r.e_htk << " | " << r.dragon_turns
            << " |\n";
    }
    out << "\n## Recovery & Status Check (Myria Lv 50, Balanced, DT=0, Modern RNG)\n\n"
        << "| Character | Max HP | Heal Amt | Heal % HP | Revive% | Status% | E->P HTK |\n"
        << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (const auto& a : kCharacters)
    {
        const SimRow r = EvalPair(a, kMasters[0], kForms[0], kEnemies[20], 50,
                                  sc::ScaleCurve::Balanced, 0, sc::kBossScalingTiered, 1, false);
        out << "| " << a.name << " | " << r.p_hp << " | " << r.heal_amt << " | "
            << r.heal_pct_max_hp << "% | " << r.revive_hit << "% | " << r.status_hit << "% | "
            << r.e_htk << " |\n";
    }
    // Retail Baseline vs Enhanced Scaling Parity (zero drift at neutral/Classic unscaled).
    const std::int64_t retail_phys = sc::EvalRetailPhysicalDamage(150, 70, 3);
    const std::int64_t retail_phys_min = sc::EvalRetailPhysicalDamage(150, 70, 0);
    const std::int64_t retail_phys_max = sc::EvalRetailPhysicalDamage(150, 70, 7);
    const std::int64_t retail_magic = sc::EvalRetailMagicDamage(100, 80, 40, 3);
    const std::int64_t retail_magic_min = sc::EvalRetailMagicDamage(100, 80, 40, 0);
    const std::int64_t retail_magic_max = sc::EvalRetailMagicDamage(100, 80, 40, 7);
    const sc::CombatStatBlock ref_atk{.max_hp = 500, .power = 150, .intelligence = 80};
    const sc::CombatStatBlock ref_def{.max_hp = 500, .defense = 70, .intelligence = 40};
    const std::int64_t unscaled_phys =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = retail_phys,
            .category = sc::AbilityScaleCategory::PhysicalAttack,
            .attacker = ref_atk,
            .defender = ref_def,
            .is_party = true,
            .curve = sc::ScaleCurve::Classic,
        }));
    const std::int64_t unscaled_magic =
        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = retail_magic,
            .category = sc::AbilityScaleCategory::MagicAttack,
            .attacker = ref_atk,
            .defender = ref_def,
            .is_party = true,
            .curve = sc::ScaleCurve::Classic,
        }));
    out << "\n## Retail Baseline vs Enhanced Scaling Parity\n\n"
        << "- Retail 8-step variance table (`g_BattleDamageVariance`): "
           "`{85, 90, 95, 100, 105, 110, 115, 120}`\n"
        << "- Retail physical (`PWR=150, DEF=70`, neutral roll 3): **" << retail_phys
        << "** (range `[" << retail_phys_min << ", " << retail_phys_max << "]`), "
        << "Classic unscaled drift: **" << (unscaled_phys - retail_phys) << "**\n"
        << "- Retail magic (`base=100, INT=80 vs 40`, neutral roll 3): **" << retail_magic
        << "** (range `[" << retail_magic_min << ", " << retail_magic_max << "]`), "
        << "Classic unscaled drift: **" << (unscaled_magic - retail_magic) << "**\n\n"
        << "| Curve | Growth% | Ryu Phys (Myria L50) | Ryu Magic (Myria L50) | P->E HTK | "
           "E->P HTK | Heal Amt | Buff Delta |\n"
        << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        const SimRow r =
            EvalPair(kCharacters[0], kMasters[0], kForms[0], kEnemies[20], 50,
                     static_cast<sc::ScaleCurve>(ci), 0, sc::kBossScalingTiered, 1, false);
        out << "| " << kCurveNames[static_cast<std::size_t>(ci)] << " | " << r.player_growth_pct
            << "% | " << r.p_phys << " | " << r.p_magic << " | " << r.p_htk << " | " << r.e_htk
            << " | " << r.heal_amt << " | " << r.buff_delta << " |\n";
    }
}

void WriteKnobTweakMatrix(const std::string& path)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open knob tweak CSV output: " << path << "\n";
        std::exit(2);
    }
    out << "sweep,mob_mode,boss_mode,pack_mode,world_tier,curve,heroic_boost,slider,slider_pct,"
           "rng_mode,character,enemy,tier,level,reinforcements,diff_pct,p_phys,p_hybrid,p_magic,"
           "p_dragon,p_breath,p_drain,p_pct_hp,p_item,p_weapon,p_spell_crit,p_hit,p_status,"
           "p_debuff,p_htk,e_phys,e_magic,e_breath,e_heal,e_hit,p_eva,e_ttd,turn_speed_pct,"
           "regen_amt,exp_reward,zenny_reward\n";
    out << std::fixed << std::setprecision(2);
    constexpr std::array<std::string_view, 6> kMobNames = {
        "Off", "Under-2", "Close-1", "Equal0", "Over+2", "Hard+4",
    };
    constexpr std::array<int, 6> kMobOffsets = {0, -2, -1, 0, 2, 4};
    constexpr std::array<std::string_view, 5> kPackNames = {
        "Off", "Subtle", "Balanced", "Swarm", "Adaptive",
    };
    constexpr std::array<std::string_view, 7> kSliders = {
        "magic_int_scaling",  "healing_int_scaling",  "skill_pwr_scaling",  "crit_agi_scaling",
        "turn_speed_scaling", "battle_regen_percent", "spell_crit_percent",
    };
    constexpr std::array<int, 5> kSliderPcts = {-50, 0, 100, 125, 150};

    auto emit_row = [&](std::string_view sweep, int mob_i, int bm, int pm, int wt, int ci,
                        bool heroic, std::string_view slider, int spct, int rm,
                        const ArchetypeSpec& a, const EnemyTemplate& tmpl, int lvl)
    {
        const auto curve = static_cast<sc::ScaleCurve>(ci);
        const int mob_lvl =
            mob_i == 0 ? tmpl.base_lvl : std::clamp(lvl + kMobOffsets[mob_i], 1, 255);
        const int magic_pct = slider == "magic_int_scaling" ? spct : 100;
        const int heal_pct = slider == "healing_int_scaling" ? spct : 100;
        const int skill_pct = slider == "skill_pwr_scaling" ? spct : 100;
        const int crit_pct = slider == "crit_agi_scaling" ? spct : 100;
        const int spd_pct = slider == "turn_speed_scaling" ? spct : 100;
        const int regen_pct = slider == "battle_regen_percent" ? spct : 100;
        const int scrit_base = slider == "spell_crit_percent" ? std::max(0, spct) : 10;
        const sc::CombatStatBlock p = BuildPartyStats(a, kMasters[0], kForms[0], lvl);
        const sc::CombatStatBlock e = ScaleEnemy(tmpl, mob_lvl, curve, wt, bm, heroic);
        const bool is_boss = sc::IsBossEncounterTier(tmpl.tier);
        const bool modern_rng = rm == 1;
        const bool lucky_rng = rm == 2;
        const int reinf =
            (tmpl.tier == sc::EnemyEncounterTier::Normal)
                ? sc::ComputeScalingReinforcementCount(mob_i, kMobOffsets[mob_i], 0, lvl, wt, pm)
                : 0;
        const std::int64_t diff_pct =
            sc::EvalEncounterDifficultyPct(mob_lvl - tmpl.base_lvl, reinf);
        const auto p_phys = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = PartyAttackBase(p.power, e.defense),
            .category = sc::AbilityScaleCategory::PhysicalAttack,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_hyb = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = PartyAttackBase((p.power + p.agility) / 2, e.defense),
            .category = sc::AbilityScaleCategory::HybridPhysical,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_mag = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 26 + (lvl * 2) + (p.intelligence / 2),
            .category = sc::AbilityScaleCategory::MagicAttack,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_drg = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 60 + (lvl * 3),
            .category = sc::AbilityScaleCategory::Dragon,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_brth = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 40 + (lvl * 2),
            .category = sc::AbilityScaleCategory::Breath,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_drain = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 50 + lvl,
            .category = sc::AbilityScaleCategory::DrainHp,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto p_pct = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = 100,
            .category = sc::AbilityScaleCategory::PercentHp,
            .attacker = p,
            .defender = e,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .is_party = true,
            .overdrive_scaling = heroic,
            .curve = curve,
        }));
        const auto p_item = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
            .value = 120,
            .kind = sc::ItemEffectKind::Damage,
            .source = sc::ItemUseSource::Consumable,
            .user_int = p.intelligence,
            .user_pwr = p.power,
            .defender_int = e.intelligence,
            .magic_int_scaling = magic_pct,
            .world_tier = wt,
            .is_party = true,
            .overdrive_scaling = heroic,
            .curve = curve,
        }));
        const auto p_weap = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan({
            .value = 120,
            .kind = sc::ItemEffectKind::Damage,
            .source = sc::ItemUseSource::WeaponEffect,
            .user_int = p.intelligence,
            .user_pwr = p.power,
            .defender_int = e.intelligence,
            .magic_int_scaling = magic_pct,
            .world_tier = wt,
            .is_party = true,
            .overdrive_scaling = heroic,
            .curve = curve,
        }));
        const auto scrit = sc::EvalSpellCritChancePct({
            .base_pct = scrit_base,
            .caster_int = p.intelligence,
            .target_int = e.intelligence,
            .caster_phys_crit = a.base_crit,
            .is_party = true,
            .curve = curve,
            .rng_bonus_pct =
                lucky_rng ? sc::kSpellCritLuckyBonus : (modern_rng ? sc::kSpellCritModernBonus : 0),
            .overdrive_scaling = heroic,
        });
        const auto p_hit = sc::EvalPhysicalHitChancePct({
            .raw_accuracy = a.base_acc,
            .atk_agi = p.agility,
            .def_agi = e.agility,
            .def_evasion = tmpl.eva,
            .atk_level = lvl,
            .def_level = static_cast<std::int32_t>(e.level),
            .is_party_attacker = true,
            .modern_rng = modern_rng,
            .lucky_rng = lucky_rng,
            .curve = curve,
        });
        const auto p_eva = sc::EvalPhysicalEvadeChancePct({
            .raw_evasion = a.base_eva,
            .atk_agi = e.agility,
            .def_agi = p.agility,
            .atk_accuracy = tmpl.acc,
            .is_party_defender = true,
            .modern_rng = modern_rng,
            .lucky_rng = lucky_rng,
            .overdrive_scaling = heroic,
            .curve = curve,
        });
        const auto p_sta = sc::EvalStatusAbilityHitChancePct({
            .base_hit_pct = 70,
            .atk_int = p.intelligence,
            .def_int = e.intelligence,
            .resistance_pct = 100,
            .is_party_caster = true,
            .modern_rng = modern_rng,
            .lucky_rng = lucky_rng,
            .curve = curve,
        });
        const auto p_deb = sc::EvalStatChangeDelta({
            .delta = -20,
            .atk_int = p.intelligence,
            .def_int = e.intelligence,
            .is_party_caster = true,
            .is_boss_target = is_boss,
            .overdrive_scaling = heroic,
            .scaling_active = true,
            .tier = tmpl.tier,
            .curve = curve,
            .world_tier = wt,
        });
        const auto e_phys = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = EnemyAttackBase(e.power, p.defense),
            .category = sc::AbilityScaleCategory::PhysicalAttack,
            .attacker = e,
            .defender = p,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .enemy_base_level = tmpl.base_lvl,
            .enemy_effective_level = mob_lvl,
            .world_tier = wt,
            .is_party = false,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto e_mag = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = tmpl.spell_base,
            .category = sc::AbilityScaleCategory::MagicAttack,
            .attacker = e,
            .defender = p,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .enemy_base_level = tmpl.base_lvl,
            .enemy_effective_level = mob_lvl,
            .world_tier = wt,
            .is_party = false,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto e_brth = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
            .value = std::max<std::int64_t>(1, tmpl.breath_base),
            .category = sc::AbilityScaleCategory::Breath,
            .attacker = e,
            .defender = p,
            .magic_int_scaling = magic_pct,
            .skill_pwr_scaling = skill_pct,
            .enemy_base_level = tmpl.base_lvl,
            .enemy_effective_level = mob_lvl,
            .world_tier = wt,
            .is_party = false,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto e_heal = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildHealPlan({
            .value = 120,
            .caster_int = e.intelligence,
            .target_hp = e.max_hp / 2,
            .target_max_hp = e.max_hp,
            .healing_int_scaling = heal_pct,
            .enemy_base_level = tmpl.base_lvl,
            .enemy_effective_level = mob_lvl,
            .world_tier = wt,
            .is_party = false,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .overdrive_scaling = heroic,
            .curve = curve,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto e_hit = sc::EvalPhysicalHitChancePct({
            .raw_accuracy = tmpl.acc,
            .atk_agi = e.agility,
            .def_agi = p.agility,
            .def_evasion = a.base_eva,
            .atk_level = static_cast<std::int32_t>(e.level),
            .def_level = lvl,
            .is_party_attacker = false,
            .curve = curve,
        });
        const auto tspd =
            sc::EvalBoundedStatBonusPct(p.agility, 120, sc::kTurnSpeedMaxBonusPct,
                                        sc::kTurnSpeedHalfK, spd_pct, true, curve, 0, 0, heroic);
        const auto regen = sc::ScaleRegenStep({
            .kind = sc::RegenKind::Equipment,
            .value = 100,
            .max_pool = p.max_hp,
            .percent = regen_pct,
            .curve = curve,
            .world_tier = wt,
        });
        const auto exp_r = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildRewardPlan({
            .kind = sc::RewardKind::EnemyExp,
            .value = tmpl.exp,
            .base_level = tmpl.base_lvl,
            .effective_level = mob_lvl,
            .world_tier = wt,
            .curve = curve,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const auto zen_r = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildRewardPlan({
            .kind = sc::RewardKind::EnemyZenny,
            .value = tmpl.zenny,
            .base_level = tmpl.base_lvl,
            .effective_level = mob_lvl,
            .world_tier = wt,
            .curve = curve,
            .is_boss = is_boss,
            .tier = tmpl.tier,
            .boss_scaling_mode = bm,
            .party_avg_level = lvl,
            .max_level = sc::kMaxLevelUnlocked,
        }));
        const double p_htk =
            static_cast<double>(e.max_hp) /
            static_cast<double>(std::max<std::int64_t>(1, std::max(p_phys, p_mag)));
        const double e_ttd =
            static_cast<double>(p.max_hp) /
            static_cast<double>(std::max<std::int64_t>(1, std::max(e_phys, e_mag)));
        (void)crit_pct;
        out << sweep << ',' << kMobNames[mob_i] << ',' << kBossModeNames[bm] << ','
            << kPackNames[pm] << ',' << wt << ',' << kCurveNames[ci] << ',' << (heroic ? 1 : 0)
            << ',' << slider << ',' << spct << ',' << kRngModeNames[rm] << ',' << a.name << ','
            << tmpl.name << ',' << static_cast<int>(tmpl.tier) << ',' << lvl << ',' << reinf << ','
            << diff_pct << ',' << p_phys << ',' << p_hyb << ',' << p_mag << ',' << p_drg << ','
            << p_brth << ',' << p_drain << ',' << p_pct << ',' << p_item << ',' << p_weap << ','
            << scrit << ',' << p_hit << ',' << p_sta << ',' << p_deb << ',' << p_htk << ','
            << e_phys << ',' << e_mag << ',' << e_brth << ',' << e_heal << ',' << e_hit << ','
            << p_eva << ',' << e_ttd << ',' << tspd << ',' << regen << ',' << exp_r << ',' << zen_r
            << '\n';
    };

    // Sweep 1: 6 mob modes x 3 boss modes x 25 enemies x 7 DT x 5 pack modes (Balanced, Ryu, L50)
    for (int mob_i = 0; mob_i < 6; ++mob_i)
    {
        for (int bm = 0; bm <= sc::kMaxBossScalingMode; ++bm)
        {
            for (const auto& tmpl : kEnemies)
            {
                for (int wt : kDragonTrials)
                {
                    for (int pm = 0; pm <= sc::kMaxEnemyPackScaling; ++pm)
                    {
                        emit_row("axes_matrix", mob_i, bm, pm, wt, 1, false, "default", 100, 1,
                                 kCharacters[0], tmpl, 50);
                    }
                }
            }
        }
    }
    // Sweep 2: 5 curves x 2 heroic x 7 sliders x 5 pcts x 7 chars x 4 RNG (Myria L50, Tiered, DT=0)
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        for (bool heroic : {false, true})
        {
            for (const auto slider : kSliders)
            {
                for (int spct : kSliderPcts)
                {
                    for (const auto& a : kCharacters)
                    {
                        for (int rm = 0; rm < 4; ++rm)
                        {
                            emit_row("slider_matrix", 3, sc::kBossScalingTiered, 0, 0, ci, heroic,
                                     slider, spct, rm, a, kEnemies[20], 50);
                        }
                    }
                }
            }
        }
    }
}

void WriteFullPermutationSweetSpotMatrix(const std::string& path)
{
    std::ofstream out(path);
    if (!out)
    {
        std::cerr << "Failed to open full permutation CSV: " << path << "\n";
        std::exit(2);
    }
    out << "section,trio,formation,archetype,enemy,tier,pack_size,curve,heroic_boost,world_tier,"
           "slider,slider_pct,rng_mode,level,squad_htk,squishy_ttd,tank_ttd,aggro_ttd,"
           "phys_dmg,spell_dmg,spell_phys_ratio,heal_pct,buff_delta,debuff_delta,hit_pct,"
           "evade_pct,status_pct,revive_pct,dragon_uptime,aoe_pack_eff,total_pack_hp,"
           "overflows,walls\n";
    out << std::fixed << std::setprecision(2);

    struct FormationSpec
    {
        std::string_view name;
        std::array<double, 3> target_w;
        double front_pwr_mult;
        double front_def_mult;
        double back_def_mult;
        double incoming_dmg_mult;
        double agi_mult;
    };

    // Exact retail s_BattleFullPartyTargetWeights (battle_data.c:653) + Defense 0.75x +
    // Magic/Refuge.
    constexpr std::array<FormationSpec, 6> kFormations = {{
        {"Normal", {6.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0}, 1.00, 1.00, 1.00, 1.00, 1.00},
        {"Attack", {10.0 / 16.0, 3.0 / 16.0, 3.0 / 16.0}, 1.20, 0.85, 1.00, 1.00, 1.00},
        {"Defense", {6.0 / 16.0, 5.0 / 16.0, 5.0 / 16.0}, 0.90, 1.25, 1.05, 0.75, 0.96},
        {"Chain", {8.0 / 16.0, 5.0 / 16.0, 3.0 / 16.0}, 1.00, 0.95, 0.95, 1.00, 1.12},
        {"Magic", {6.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0}, 0.96, 0.96, 0.98, 1.00, 1.02},
        {"Refuge", {8.0 / 16.0, 5.0 / 16.0, 3.0 / 16.0}, 0.92, 1.08, 1.10, 0.92, 0.98},
    }};

    struct ArchetypeAbilitySpec
    {
        std::string_view name;
        sc::AbilityScaleCategory cat;
        std::int64_t base_val;
        bool is_aoe;
        bool is_heal_or_revive;
    };

    constexpr std::array<ArchetypeAbilitySpec, 16> kAbilities = {{
        {"ElemT1_Single", sc::AbilityScaleCategory::MagicAttack, 45, false, false},
        {"ElemT2_Single", sc::AbilityScaleCategory::MagicAttack, 85, false, false},
        {"ElemT3_Single", sc::AbilityScaleCategory::MagicAttack, 140, false, false},
        {"ElemT4_Single", sc::AbilityScaleCategory::MagicAttack, 210, false, false},
        {"ElemT1_AoE", sc::AbilityScaleCategory::MagicAttack, 35, true, false},
        {"ElemT2_AoE", sc::AbilityScaleCategory::MagicAttack, 68, true, false},
        {"ElemT3_AoE", sc::AbilityScaleCategory::MagicAttack, 112, true, false},
        {"ElemT4_AoE", sc::AbilityScaleCategory::MagicAttack, 168, true, false},
        {"PhysSkill", sc::AbilityScaleCategory::PhysicalAttack, 125, false, false},
        {"BreathDragon", sc::AbilityScaleCategory::Breath, 130, true, false},
        {"Heal", sc::AbilityScaleCategory::Heal, 150, false, true},
        {"Revive", sc::AbilityScaleCategory::Revive, 100, false, true},
        {"BuffDebuff", sc::AbilityScaleCategory::StatChange, 20, false, false},
        {"StatusInflict", sc::AbilityScaleCategory::Status, 70, false, false},
        {"WeaknessHit", sc::AbilityScaleCategory::MagicAttack, 160, false, false},
        {"ResistHit", sc::AbilityScaleCategory::MagicAttack, 160, false, false},
    }};
    constexpr std::array<int, 6> kPermDt = {-5, 0, 4, 8, 12, 16};
    constexpr std::array<std::string_view, 7> kSliders = {
        "magic_int_scaling",  "healing_int_scaling",  "skill_pwr_scaling",  "crit_agi_scaling",
        "turn_speed_scaling", "battle_regen_percent", "spell_crit_percent",
    };
    constexpr std::array<int, 5> kSliderPcts = {-50, 0, 100, 125, 150};

    // 1. All 35 3-member trios C(7,3) x 4 retail formations x 5 curves (vs Myria Lv 50, DT=0)
    const EnemyTemplate& myria = kEnemies[20];
    std::int64_t perm_overflows = 0;
    std::int64_t perm_walls = 0;
    std::int64_t perm_checks = 0;

    for (std::size_t i = 0; i < kCharacters.size(); ++i)
    {
        for (std::size_t j = i + 1U; j < kCharacters.size(); ++j)
        {
            for (std::size_t k = j + 1U; k < kCharacters.size(); ++k)
            {
                const std::array<std::size_t, 3> idx = {i, j, k};
                const std::string trio_name = std::string(kCharacters[i].name) + "+" +
                                              std::string(kCharacters[j].name) + "+" +
                                              std::string(kCharacters[k].name);
                for (const auto& fm : kFormations)
                {
                    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
                    {
                        const auto curve = static_cast<sc::ScaleCurve>(ci);
                        const sc::CombatStatBlock e =
                            ScaleEnemy(myria, 50, curve, 0, sc::kBossScalingTiered, false);
                        double total_dps = 0.0;
                        double total_phys = 0.0;
                        double total_spell = 0.0;
                        double squishy_ttd = 999.0;
                        double tank_ttd = 0.0;
                        double aggro_ttd_inv = 0.0;
                        double best_heal_pct = 0.0;
                        double sum_hit = 0.0;
                        double sum_eva = 0.0;
                        double sum_sta = 0.0;
                        std::int64_t ov = 0;
                        std::int64_t wl = 0;

                        for (std::size_t s = 0; s < 3U; ++s)
                        {
                            const auto& arch = kCharacters[idx[s]];
                            sc::CombatStatBlock p =
                                BuildPartyStats(arch, kMasters[0], kForms[0], 50);
                            const double pwr_m = s == 0U ? fm.front_pwr_mult : 1.0;
                            const double def_m = s == 0U ? fm.front_def_mult : fm.back_def_mult;
                            p.power = std::max<std::int64_t>(
                                1, std::llround(static_cast<double>(p.power) * pwr_m));
                            p.defense = std::max<std::int64_t>(
                                1, std::llround(static_cast<double>(p.defense) * def_m));
                            p.agility = std::max<std::int64_t>(
                                1, std::llround(static_cast<double>(p.agility) * fm.agi_mult));

                            const auto p_phys =
                                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                                    .value = PartyAttackBase(p.power, e.defense),
                                    .category = sc::AbilityScaleCategory::PhysicalAttack,
                                    .attacker = p,
                                    .defender = e,
                                    .magic_int_scaling = 125,
                                    .skill_pwr_scaling = 125,
                                    .is_party = true,
                                    .is_boss = true,
                                    .tier = myria.tier,
                                    .curve = curve,
                                    .party_avg_level = 50,
                                    .max_level = sc::kMaxLevelUnlocked,
                                }));
                            const auto p_mag =
                                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                                    .value = 126 + (p.intelligence / 2),
                                    .category = sc::AbilityScaleCategory::MagicAttack,
                                    .attacker = p,
                                    .defender = e,
                                    .magic_int_scaling = 125,
                                    .skill_pwr_scaling = 125,
                                    .is_party = true,
                                    .is_boss = true,
                                    .tier = myria.tier,
                                    .curve = curve,
                                    .party_avg_level = 50,
                                    .max_level = sc::kMaxLevelUnlocked,
                                }));
                            const auto e_phys =
                                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                                    .value = EnemyAttackBase(e.power, p.defense),
                                    .category = sc::AbilityScaleCategory::PhysicalAttack,
                                    .attacker = e,
                                    .defender = p,
                                    .magic_int_scaling = 125,
                                    .skill_pwr_scaling = 125,
                                    .enemy_base_level = myria.base_lvl,
                                    .enemy_effective_level = 50,
                                    .is_party = false,
                                    .is_boss = true,
                                    .tier = myria.tier,
                                    .curve = curve,
                                    .party_avg_level = 50,
                                    .max_level = sc::kMaxLevelUnlocked,
                                }));
                            const auto e_mag =
                                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                                    .value = myria.spell_base,
                                    .category = sc::AbilityScaleCategory::MagicAttack,
                                    .attacker = e,
                                    .defender = p,
                                    .magic_int_scaling = 125,
                                    .skill_pwr_scaling = 125,
                                    .enemy_base_level = myria.base_lvl,
                                    .enemy_effective_level = 50,
                                    .is_party = false,
                                    .is_boss = true,
                                    .tier = myria.tier,
                                    .curve = curve,
                                    .party_avg_level = 50,
                                    .max_level = sc::kMaxLevelUnlocked,
                                }));
                            const auto heal =
                                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildHealPlan({
                                    .value = 150,
                                    .caster_int = p.intelligence,
                                    .target_hp = p.max_hp / 3,
                                    .target_max_hp = p.max_hp,
                                    .healing_int_scaling = 125,
                                    .is_party = true,
                                    .curve = curve,
                                    .party_avg_level = 50,
                                    .max_level = sc::kMaxLevelUnlocked,
                                }));
                            const auto hit = sc::EvalPhysicalHitChancePct({
                                .raw_accuracy = arch.base_acc,
                                .atk_agi = p.agility,
                                .def_agi = e.agility,
                                .def_evasion = myria.eva,
                                .atk_level = 50,
                                .def_level = 50,
                                .is_party_attacker = true,
                                .modern_rng = true,
                                .curve = curve,
                            });
                            const auto eva = sc::EvalPhysicalEvadeChancePct({
                                .raw_evasion = arch.base_eva,
                                .atk_agi = e.agility,
                                .def_agi = p.agility,
                                .atk_accuracy = myria.acc,
                                .is_party_defender = true,
                                .modern_rng = true,
                                .curve = curve,
                            });
                            const auto sta = sc::EvalStatusAbilityHitChancePct({
                                .base_hit_pct = 70,
                                .atk_int = p.intelligence,
                                .def_int = e.intelligence,
                                .resistance_pct = 100,
                                .is_party_caster = true,
                                .modern_rng = true,
                                .curve = curve,
                            });
                            if (p_phys > sc::kDamageCapUncapped || p_mag > sc::kDamageCapUncapped)
                            {
                                ++ov;
                            }
                            if (std::max(p_phys, p_mag) <= 1)
                            {
                                ++wl;
                            }
                            const double e_hit_eff =
                                std::max(1.0, static_cast<double>(std::max(e_phys, e_mag)) *
                                                  fm.incoming_dmg_mult);
                            const double ttd = static_cast<double>(p.max_hp) / e_hit_eff;
                            squishy_ttd = std::min(squishy_ttd, ttd);
                            tank_ttd = std::max(tank_ttd, ttd);
                            aggro_ttd_inv += fm.target_w[s] / std::max(0.25, ttd);
                            total_dps += static_cast<double>(std::max(p_phys, p_mag));
                            total_phys += static_cast<double>(p_phys);
                            total_spell += static_cast<double>(p_mag);
                            best_heal_pct = std::max(
                                best_heal_pct,
                                100.0 * static_cast<double>(heal) /
                                    static_cast<double>(std::max<std::int64_t>(1, p.max_hp)));
                            sum_hit += static_cast<double>(hit);
                            sum_eva += static_cast<double>(eva);
                            sum_sta += static_cast<double>(sta);
                            ++perm_checks;
                        }
                        perm_overflows += ov;
                        perm_walls += wl;
                        const double squad_htk =
                            static_cast<double>(e.max_hp) / std::max(1.0, total_dps / 3.0);
                        const auto buff_d = sc::EvalStatChangeDelta({
                            .delta = 10,
                            .atk_int = 110,
                            .is_party_caster = true,
                            .scaling_active = true,
                            .curve = curve,
                        });
                        const auto deb_d = sc::EvalStatChangeDelta({
                            .delta = -20,
                            .atk_int = 110,
                            .def_int = e.intelligence,
                            .is_party_caster = true,
                            .is_boss_target = true,
                            .scaling_active = true,
                            .tier = myria.tier,
                            .curve = curve,
                        });
                        out << "trio_formation," << trio_name << ',' << fm.name << ",PartyAvg,"
                            << myria.name << ',' << static_cast<int>(myria.tier) << ",1,"
                            << kCurveNames[ci] << ",0,0,default,100,ModernFair,50," << squad_htk
                            << ',' << squishy_ttd << ',' << tank_ttd << ','
                            << (1.0 / std::max(0.001, aggro_ttd_inv)) << ',' << (total_phys / 3.0)
                            << ',' << (total_spell / 3.0) << ','
                            << (total_spell / std::max(1.0, total_phys)) << ',' << best_heal_pct
                            << ',' << buff_d << ',' << deb_d << ',' << (sum_hit / 3.0) << ','
                            << (sum_eva / 3.0) << ',' << (sum_sta / 3.0) << ",100.00,16.00,1.00,"
                            << e.max_hp << ',' << ov << ',' << wl << '\n';
                    }
                }
            }
        }
    }

    // 2. All 14 spell & ability archetypes x 5 curves x 2 heroic x 6 DT (Ryu vs Myria Lv 50)
    const sc::CombatStatBlock ryu50 = BuildPartyStats(kCharacters[0], kMasters[0], kForms[0], 50);
    for (const auto& ab : kAbilities)
    {
        for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
        {
            const auto curve = static_cast<sc::ScaleCurve>(ci);
            for (bool heroic : {false, true})
            {
                for (int wt : kPermDt)
                {
                    const sc::CombatStatBlock e =
                        ScaleEnemy(myria, 50, curve, wt, sc::kBossScalingTiered, heroic);
                    std::int64_t val = ab.base_val;
                    if (ab.cat == sc::AbilityScaleCategory::Heal)
                    {
                        val = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildHealPlan({
                            .value = ab.base_val,
                            .caster_int = ryu50.intelligence,
                            .target_hp = ryu50.max_hp / 3,
                            .target_max_hp = ryu50.max_hp,
                            .healing_int_scaling = 125,
                            .world_tier = wt,
                            .is_party = true,
                            .overdrive_scaling = heroic,
                            .curve = curve,
                            .party_avg_level = 50,
                            .max_level = sc::kMaxLevelUnlocked,
                        }));
                        if (ab.name == "WeaknessHit")
                        {
                            const auto prop =
                                sc::EvalElementalPropertyScalePct(150, true, false, false, curve);
                            val = sc::ScalePercentRoundPositive((val * 3) / 2, prop,
                                                                sc::kDamageCapUncapped);
                        }
                        else if (ab.name == "ResistHit")
                        {
                            const auto prop =
                                sc::EvalElementalPropertyScalePct(50, true, false, false, curve);
                            val = sc::ScalePercentRoundPositive(std::max<std::int64_t>(1, val / 2),
                                                                prop, sc::kDamageCapUncapped);
                        }
                    }
                    else if (ab.cat == sc::AbilityScaleCategory::StatChange)
                    {
                        val = sc::EvalStatChangeDelta({
                            .delta = -ab.base_val,
                            .atk_int = ryu50.intelligence,
                            .def_int = e.intelligence,
                            .is_party_caster = true,
                            .is_boss_target = true,
                            .overdrive_scaling = heroic,
                            .scaling_active = true,
                            .tier = myria.tier,
                            .curve = curve,
                            .world_tier = wt,
                        });
                    }
                    else if (ab.cat == sc::AbilityScaleCategory::Status)
                    {
                        val = sc::EvalStatusAbilityHitChancePct({
                            .base_hit_pct = ab.base_val,
                            .atk_int = ryu50.intelligence,
                            .def_int = e.intelligence,
                            .resistance_pct = 100,
                            .is_party_caster = true,
                            .modern_rng = true,
                            .curve = curve,
                        });
                    }
                    else if (ab.cat == sc::AbilityScaleCategory::Revive)
                    {
                        val = sc::EvalReviveHitChancePct({
                            .raw_hit_pct = sc::kReviveClassicHitPct,
                            .is_party_target = true,
                            .modern_rng = true,
                            .scaling_active = true,
                            .curve = curve,
                        });
                    }
                    else
                    {
                        val = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                            .value = ab.base_val,
                            .category = ab.cat,
                            .attacker = ryu50,
                            .defender = e,
                            .magic_int_scaling = 125,
                            .skill_pwr_scaling = 125,
                            .world_tier = wt,
                            .is_party = true,
                            .is_boss = true,
                            .tier = myria.tier,
                            .overdrive_scaling = heroic,
                            .curve = curve,
                            .party_avg_level = 50,
                            .max_level = sc::kMaxLevelUnlocked,
                        }));
                        if (ab.name == "WeaknessHit")
                        {
                            const auto prop =
                                sc::EvalElementalPropertyScalePct(150, true, false, false, curve);
                            val = sc::ScalePercentRoundPositive((val * 3) / 2, prop,
                                                                sc::kDamageCapUncapped);
                        }
                        else if (ab.name == "ResistHit")
                        {
                            const auto prop =
                                sc::EvalElementalPropertyScalePct(50, true, false, false, curve);
                            val = sc::ScalePercentRoundPositive(std::max<std::int64_t>(1, val / 2),
                                                                prop, sc::kDamageCapUncapped);
                        }
                    }
                    const auto ref_phys =
                        sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                            .value = PartyAttackBase(ryu50.power, e.defense),
                            .category = sc::AbilityScaleCategory::PhysicalAttack,
                            .attacker = ryu50,
                            .defender = e,
                            .magic_int_scaling = 125,
                            .skill_pwr_scaling = 125,
                            .world_tier = wt,
                            .is_party = true,
                            .is_boss = true,
                            .tier = myria.tier,
                            .overdrive_scaling = heroic,
                            .curve = curve,
                            .party_avg_level = 50,
                            .max_level = sc::kMaxLevelUnlocked,
                        }));
                    const double htk = ab.is_heal_or_revive ||
                                               ab.cat == sc::AbilityScaleCategory::StatChange ||
                                               ab.cat == sc::AbilityScaleCategory::Status
                                           ? 0.0
                                           : static_cast<double>(e.max_hp) /
                                                 std::max(1.0, static_cast<double>(std::abs(val)));
                    const double aoe_eff = ab.is_aoe ? 3.0 : 1.0;
                    ++perm_checks;
                    out << "archetype_curve,Ryu,Normal," << ab.name << ',' << myria.name << ','
                        << static_cast<int>(myria.tier) << ',' << (ab.is_aoe ? 3 : 1) << ','
                        << kCurveNames[ci] << ',' << (heroic ? 1 : 0) << ',' << wt
                        << ",default,100,ModernFair,50," << htk << ",0,0,0," << ref_phys << ','
                        << val << ','
                        << (static_cast<double>(std::abs(val)) /
                            std::max(1.0, static_cast<double>(ref_phys)))
                        << ",0,0,0,0,0,0,100.00,16.00," << aoe_eff << ',' << e.max_hp << ",0,0\n";
                }
            }
        }
    }

    // 3. All 25 enemies x 6 pack sizes (1..6)
    for (const auto& tmpl : kEnemies)
    {
        for (int pack = 1; pack <= 6; ++pack)
        {
            const sc::CombatStatBlock e =
                ScaleEnemy(tmpl, std::max(tmpl.base_lvl, 30), sc::ScaleCurve::Balanced, 0,
                           sc::kBossScalingTiered, false);
            const std::int64_t total_hp = e.max_hp * pack;
            const auto st_dmg = sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                .value = 140,
                .category = sc::AbilityScaleCategory::MagicAttack,
                .attacker = ryu50,
                .defender = e,
                .magic_int_scaling = 125,
                .is_party = true,
                .tier = tmpl.tier,
                .curve = sc::ScaleCurve::Balanced,
            }));
            const auto aoe_dmg =
                sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                    .value = 112,
                    .category = sc::AbilityScaleCategory::MagicAttack,
                    .attacker = ryu50,
                    .defender = e,
                    .magic_int_scaling = 125,
                    .is_party = true,
                    .tier = tmpl.tier,
                    .curve = sc::ScaleCurve::Balanced,
                }));
            const double aoe_eff =
                static_cast<double>(aoe_dmg * pack) / std::max(1.0, static_cast<double>(st_dmg));
            ++perm_checks;
            out << "pack_enemy,Ryu,Normal,ElemT3_AoE," << tmpl.name << ','
                << static_cast<int>(tmpl.tier) << ',' << pack << ",Balanced,0,0,default,100,"
                << "ModernFair,50,"
                << (static_cast<double>(total_hp) /
                    std::max(1.0, static_cast<double>(aoe_dmg * pack)))
                << ",0,0,0," << st_dmg << ',' << aoe_dmg << ','
                << (static_cast<double>(aoe_dmg) / std::max(1.0, static_cast<double>(st_dmg)))
                << ",0,0,0,0,0,0,100.00,16.00," << aoe_eff << ',' << total_hp << ",0,0\n";
        }
    }

    // 4. All 7 stat sliders x 5 pcts (-50..150) x 5 curves
    for (const auto slider : kSliders)
    {
        for (int spct : kSliderPcts)
        {
            for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
            {
                const auto curve = static_cast<sc::ScaleCurve>(ci);
                const sc::CombatStatBlock e =
                    ScaleEnemy(myria, 50, curve, 0, sc::kBossScalingTiered, false);
                const auto phys =
                    sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                        .value = PartyAttackBase(ryu50.power, e.defense),
                        .category = sc::AbilityScaleCategory::PhysicalAttack,
                        .attacker = ryu50,
                        .defender = e,
                        .magic_int_scaling = slider == "magic_int_scaling" ? spct : 100,
                        .skill_pwr_scaling = slider == "skill_pwr_scaling" ? spct : 100,
                        .is_party = true,
                        .is_boss = true,
                        .tier = myria.tier,
                        .curve = curve,
                    }));
                const auto mag =
                    sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
                        .value = 126 + (ryu50.intelligence / 2),
                        .category = sc::AbilityScaleCategory::MagicAttack,
                        .attacker = ryu50,
                        .defender = e,
                        .magic_int_scaling = slider == "magic_int_scaling" ? spct : 100,
                        .skill_pwr_scaling = slider == "skill_pwr_scaling" ? spct : 100,
                        .is_party = true,
                        .is_boss = true,
                        .tier = myria.tier,
                        .curve = curve,
                    }));
                ++perm_checks;
                out << "slider_sweep,Ryu,Normal,Slider," << myria.name << ','
                    << static_cast<int>(myria.tier) << ",1," << kCurveNames[ci] << ",0,0," << slider
                    << ',' << spct << ",ModernFair,50,"
                    << (static_cast<double>(e.max_hp) /
                        std::max(1.0, static_cast<double>(std::max(phys, mag))))
                    << ",0,0,0," << phys << ',' << mag << ','
                    << (static_cast<double>(mag) / std::max(1.0, static_cast<double>(phys)))
                    << ",0,0,0,0,0,0,100.00,16.00,1.00," << e.max_hp << ",0,0\n";
            }
        }
    }

    // 5. All 4 RNG modes x 12 levels x 5 curves
    for (int rm = 0; rm < 4; ++rm)
    {
        for (int lvl : kLevelCheckpoints)
        {
            for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
            {
                const SimRow r =
                    EvalPair(kCharacters[0], kMasters[0], kForms[0], myria, lvl,
                             static_cast<sc::ScaleCurve>(ci), 0, sc::kBossScalingTiered, rm, false);
                ++perm_checks;
                out << "rng_level,Ryu,Normal,BalancedPair," << myria.name << ','
                    << static_cast<int>(myria.tier) << ",1," << kCurveNames[ci] << ",0,0,"
                    << "default,100," << kRngModeNames[rm] << ',' << lvl << ',' << r.p_htk << ','
                    << r.e_htk << ',' << r.e_htk << ',' << r.e_htk << ',' << r.p_phys << ','
                    << r.p_magic << ','
                    << (static_cast<double>(r.p_magic) /
                        std::max(1.0, static_cast<double>(r.p_phys)))
                    << ',' << r.heal_pct_max_hp << ',' << r.buff_delta << ',' << r.debuff_delta
                    << ',' << r.p_hit << ',' << r.p_eva << ',' << r.status_hit << ','
                    << r.revive_hit << ',' << r.dragon_turns << ",1.00," << r.e_hp << ",0,0\n";
            }
        }
    }
    // Guardrail: verify 0% immunity and boss ELEM_DEATH immunity never break across all 9 curves.
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        const auto curve = static_cast<sc::ScaleCurve>(ci);
        if (sc::ScaleElementResistanceRate(0, 1U << 0U, false, false, curve) != 0 ||
            sc::ScaleElementResistanceRate(50, 1U << 8U, false, true, curve) != 50 ||
            sc::EvalElementalPropertyScalePct(0, true, false, false, curve) != sc::kPercent)
        {
            ++perm_overflows;
        }
    }
    std::cout << "Full permutation sweep: " << perm_checks << " rows/checks"
              << "  overflows=" << perm_overflows << "  walls=" << perm_walls << "\n";
}
} // namespace

int main(int argc, char** argv)
{
    std::string csv_path;
    std::string md_path;
    std::string knobs_path;
    std::string perms_path;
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
        else if (arg == "--write-knobs" && i + 1 < argc)
        {
            knobs_path = argv[++i];
        }
        else if (arg == "--write-perms" && i + 1 < argc)
        {
            perms_path = argv[++i];
        }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    Metrics m{};
    // Core exhaustive matrix: 5 curves x 2 overdrive x 3 boss x 4 RNG x 7 DT x 7 chars x 25 foes x
    // 12 lvls
    for (int ci = 0; ci <= sc::kMaxScaleCurve; ++ci)
    {
        const auto curve = static_cast<sc::ScaleCurve>(ci);
        for (bool od : {false, true})
        {
            for (int bm = 0; bm <= sc::kMaxBossScalingMode; ++bm)
            {
                for (int rm = 0; rm < 4; ++rm)
                {
                    for (int wt : kDragonTrials)
                    {
                        for (const auto& arch : kCharacters)
                        {
                            for (const auto& tmpl : kEnemies)
                            {
                                for (int lvl : kLevelCheckpoints)
                                {
                                    const SimRow r = EvalPair(arch, kMasters[0], kForms[0], tmpl,
                                                              lvl, curve, wt, bm, rm, od);
                                    if (tmpl.tier == sc::EnemyEncounterTier::ScriptedEvent)
                                    {
                                        const auto e = ScaleEnemy(tmpl, lvl, curve, wt, bm, od);
                                        if (e.max_hp != tmpl.hp || e.power != tmpl.pwr ||
                                            e.defense != tmpl.def || e.intelligence != tmpl.intel)
                                        {
                                            ++m.scripted_mutations;
                                        }
                                    }
                                    if (r.p_hit < sc::kHitMinPct || r.p_hit > sc::kPercent ||
                                        r.p_eva < 0 || r.p_eva > sc::kEvadeMaxPct)
                                    {
                                        ++m.bad_hit_evade;
                                    }
                                    if ((rm == 1 || rm == 2) && r.revive_hit != 100)
                                    {
                                        ++m.bad_revive;
                                    }
                                    if (r.status_hit < sc::kStatusMinPct ||
                                        r.status_hit > sc::kStatusMaxPct)
                                    {
                                        ++m.bad_status;
                                    }
                                    if (r.p_phys < 0 || r.p_phys > sc::kDamageCapUncapped ||
                                        r.p_magic < 0 || r.p_magic > sc::kDamageCapUncapped ||
                                        r.e_hit < 0 || r.e_hit > sc::kDamageCapUncapped)
                                    {
                                        ++m.overflows;
                                    }
                                    if (wt == 0 && !od && bm == sc::kBossScalingTiered &&
                                        tmpl.tier != sc::EnemyEncounterTier::ScriptedEvent &&
                                        std::max(r.p_phys, r.p_magic) <= 1)
                                    {
                                        ++m.one_dmg_walls;
                                    }
                                    m.min_p_hit = std::min(m.min_p_hit, r.p_hit);
                                    m.max_p_hit = std::max(m.max_p_hit, r.p_hit);
                                    m.min_p_eva = std::min(m.min_p_eva, r.p_eva);
                                    m.max_p_eva = std::max(m.max_p_eva, r.p_eva);
                                    ++m.total_checks;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Secondary combinatorial sweep: 7 Masters x 9 Forms x 7 Characters x 12 levels (Balanced,
    // Myria, DT=0)
    for (const auto& ms : kMasters)
    {
        for (const auto& f : kForms)
        {
            for (const auto& a : kCharacters)
            {
                for (int lvl : kLevelCheckpoints)
                {
                    const auto p = BuildPartyStats(a, ms, f, lvl);
                    SimulateDragonUptimeTurns(p.max_ap, f, m.ap_underflows);
                    ++m.total_checks;
                }
            }
        }
    }

    // Measure key sweet-spot metrics.
    const SimRow nina50 = EvalPair(kCharacters[1], kMasters[0], kForms[0], kEnemies[20], 50,
                                   sc::ScaleCurve::Balanced, 0, sc::kBossScalingTiered, 1, false);
    m.min_nina_ttd_l50 = nina50.e_htk;
    for (const auto& a : kCharacters)
    {
        for (int lvl : {50, 70, 99})
        {
            const SimRow r =
                EvalPair(a, kMasters[0], kForms[0], kEnemies[20], lvl, sc::ScaleCurve::Balanced, 0,
                         sc::kBossScalingTiered, 1, false);
            m.min_late_heal_pct = std::min(m.min_late_heal_pct, r.heal_pct_max_hp);
            if (r.heal_pct_max_hp < 30.0)
            {
                ++m.low_heal_cases;
            }
        }
    }
    const SimRow kaiser50 = EvalPair(kCharacters[0], kMasters[0], kForms[8], kEnemies[20], 50,
                                     sc::ScaleCurve::Balanced, 0, sc::kBossScalingTiered, 1, false);
    m.min_kaiser_turns_l50 = kaiser50.dragon_turns;
    if (nina50.e_htk < 3.0)
    {
        ++m.low_ttd_cases;
    }
    if (kaiser50.dragon_turns < 3)
    {
        ++m.low_dragon_uptime;
    }
    // Verify Buff (+10 -> [10, 15], capped <= 50) and Debuff (normal >= -25, boss >= -18).
    for (int atk_int : {10, 60, 140, 260, 400})
    {
        for (bool od : {false, true})
        {
            const auto b = sc::EvalStatChangeDelta({.delta = 10,
                                                    .atk_int = atk_int,
                                                    .is_party_caster = true,
                                                    .overdrive_scaling = od,
                                                    .scaling_active = true});
            const auto bc = sc::EvalStatChangeDelta({.delta = 48,
                                                     .atk_int = atk_int,
                                                     .is_party_caster = true,
                                                     .overdrive_scaling = od,
                                                     .scaling_active = true});
            const auto dn = sc::EvalStatChangeDelta({.delta = -20,
                                                     .atk_int = atk_int,
                                                     .def_int = 40,
                                                     .is_party_caster = true,
                                                     .is_boss_target = false,
                                                     .scaling_active = true});
            const auto db = sc::EvalStatChangeDelta({.delta = -20,
                                                     .atk_int = atk_int,
                                                     .def_int = 40,
                                                     .is_party_caster = true,
                                                     .is_boss_target = true,
                                                     .scaling_active = true});
            if (b < 10 || b > 15 || bc > sc::kBuffStepCapPct || dn < sc::kDebuffCapNormal ||
                dn > -1 || db < sc::kDebuffCapBoss || db > -1)
            {
                ++m.bad_buff_debuff;
            }
        }
    }

    std::cout << "Simulated " << m.total_checks << " scenarios.\n"
              << "Overflows: " << m.overflows << "  1-dmg walls: " << m.one_dmg_walls
              << "  Scripted mutations: " << m.scripted_mutations
              << "  AP underflows: " << m.ap_underflows << "\n"
              << "Bad Hit/Eva: " << m.bad_hit_evade << "  Bad Revive: " << m.bad_revive
              << "  Bad Status: " << m.bad_status << "\n"
              << "Party Hit%: [" << m.min_p_hit << "%, " << m.max_p_hit << "%]"
              << "  Party Evade%: [" << m.min_p_eva << "%, " << m.max_p_eva << "%]\n"
              << std::fixed << std::setprecision(1)
              << "Nina TTD (Myria L50 DT=0): " << m.min_nina_ttd_l50 << "h"
              << "  Min late Heal%: " << m.min_late_heal_pct << "%"
              << "  Kaiser L50 uptime: " << m.min_kaiser_turns_l50 << " turns\n";

    if (!csv_path.empty())
    {
        WriteCsv(csv_path);
    }
    if (!md_path.empty())
    {
        WriteMarkdownReport(md_path, m);
    }
    if (!knobs_path.empty())
    {
        WriteKnobTweakMatrix(knobs_path);
    }
    if (!perms_path.empty())
    {
        WriteFullPermutationSweetSpotMatrix(perms_path);
    }

    if (m.overflows != 0 || m.one_dmg_walls != 0 || m.scripted_mutations != 0 ||
        m.ap_underflows != 0 || m.bad_hit_evade != 0 || m.bad_revive != 0 || m.bad_status != 0 ||
        m.bad_buff_debuff != 0 || m.low_dragon_uptime != 0 || m.low_heal_cases != 0 ||
        m.low_ttd_cases != 0)
    {
        std::cerr << "FAIL: sweet-spot invariant violated (low_heal=" << m.low_heal_cases
                  << ", low_dragon=" << m.low_dragon_uptime << ", low_ttd=" << m.low_ttd_cases
                  << ")\n";
        return 1;
    }
    return 0;
}
