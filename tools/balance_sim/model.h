#pragma once

#include "scaling/director.h"
#include "scaling/formulas.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace balance_sim
{

struct StatBlock
{
    int hp = 1;
    int ap = 0;
    int pwr = 1;
    int def = 1;
    int agi = 1;
    int intel = 1;
    int acc = 90;
    int eva = 5;
    int crit = 5;
};

struct CharacterSpec
{
    std::string name;
    StatBlock base;
    std::vector<std::array<int, 6>> growth;
    std::array<double, 6> tail49{};
};

struct FormSpec
{
    std::string name;
    double hp_mult = 1.0;
    double pwr_mult = 1.0;
    double def_mult = 1.0;
    double agi_mult = 1.0;
    double int_mult = 1.0;
    int init_ap = 0;
    int upkeep_ap = 0;
};

struct MasterSpec
{
    std::string name;
    double hp_delta = 0.0;
    double ap_delta = 0.0;
    double pwr_delta = 0.0;
    double def_delta = 0.0;
    double agi_delta = 0.0;
    double int_delta = 0.0;
};

struct FormationSpec
{
    int id = 0;
    std::string name;
    std::array<double, 3> weights{0.375, 0.375, 0.25};
    double pwr_mult = 1.0;
    double def_mult = 1.0;
    double int_mult = 1.0;
    double dmg_taken_mult = 1.0;
    double agi_mult = 1.0;
};

struct SpellSpec
{
    std::string name;
    std::string side;
    std::string category;
    int base_value = 0;
    int ap_cost = 0;
    int unlock_level = 1;
    std::string element;
    bool is_aoe = false;
    bool is_dragon = false;
    bool guaranteed_crit = false;
    int elem_mod_pct = 100;
};

struct EnemySpec
{
    std::string name;
    int tier = 0;
    int base_level = 1;
    StatBlock base;
    int exp = 0;
    int zenny = 0;
    int spell = 0;
    int breath = 0;
    bool is_undead = false;
};

struct PresetSpec
{
    std::string name;
    int curve = 0;
    int world_tier = 0;
    int director_mode = 0;
    int player_stat_pct = 100;
    int enemy_stat_pct = 100;
    int party_edge_pct = 0;
    int max_level = 99;
    int boss_mode = 0;
    int pack_mode = 0;
    int exp_pct = 100;
    int zenny_pct = 100;
    int rng_mode = 0;
    int battle_regen_pct = 0;
    int field_regen_pct = 0;
    int ap_cost_pct = 100;
    int dragon_ap_pct = 100;
    int master_penalty_mode = 0;
    int spell_crit_pct = 0;
    bool uncapped_damage = false;
};

struct TargetBands
{
    double balanced_edge_min_pct = 6.0;
    double balanced_edge_max_pct = 16.0;
    double modern_min_ttd = 4.0;
    double hardcore_min_ttd = 2.2;
    double min_heal_pct = 35.0;
    int min_dragon_uptime_turns = 4;
    double target_htk_normal = 3.0;
    double target_htk_boss = 14.0;
    double normal_htk_min = 1.5;
    double normal_htk_max = 3.2;
    double miniboss_htk_min = 4.5;
    double miniboss_htk_max = 9.5;
    double boss_htk_min = 9.0;
    double boss_htk_max = 18.0;
    double max_boss_regen_ratio = 0.35;
};

struct SweepConfig
{
    std::vector<int> levels;
    std::vector<int> growth_checkpoints;
    std::vector<std::string> presets;
    std::vector<std::string> curves;
    std::vector<int> dragon_trials;
    std::vector<std::string> boss_modes;
    std::vector<int> stat_sliders;
    std::vector<std::string> rng_modes;
    std::vector<int> pack_sizes;
    std::vector<std::array<std::string, 3>> party_trios;
};

struct BalanceConfig
{
    int schema_version = 1;
    std::string game;
    TargetBands targets;
    SweepConfig sweep;
    std::vector<PresetSpec> presets;
    std::vector<CharacterSpec> characters;
    std::vector<FormSpec> forms;
    std::vector<MasterSpec> masters;
    std::vector<FormationSpec> formations;
    std::vector<SpellSpec> spells;
    std::vector<EnemySpec> enemies;
};

struct ScaledEnemy
{
    int tier = 0;
    int base_level = 1;
    int effective_level = 1;
    int base_hp = 1;
    StatBlock stats;
    int spell = 0;
    int breath = 0;
    int exp = 0;
    int zenny = 0;
    bool is_undead = false;
};

struct CurveRow
{
    int curve = 0;
    std::string curve_name;
    double mean_htk = 0.0;
    double mean_ttd = 0.0;
    double p50_dmg = 0.0;
    double p95_dmg = 0.0;
    double mean_heal_pct = 0.0;
    double edge_vs_classic_pct = 0.0;
    double sweet_spot_score = 0.0;
    int overflow_count = 0;
    int one_dmg_walls = 0;
};

struct DragonTierRow
{
    int world_tier = 0;
    std::string best_curve;
    double sweet_spot_score = 0.0;
    double mean_htk = 0.0;
    double squishy_ttd = 0.0;
    double mean_heal_pct = 0.0;
    double reward_mult = 1.0;
    int pack_delta = 0;
    int kaiser_uptime_turns = 0;
    bool fairness_pass = true;
};

struct SpellCurveRow
{
    std::string spell_name;
    std::string category;
    int level = 1;
    int curve = 0;
    bool unblocked = false;
    bool available = false;
    int mean_damage = 0;
    int max_damage = 0;
};

struct MasterRow
{
    std::string character;
    std::string master;
    int level = 50;
    int hp = 0;
    int ap = 0;
    int pwr = 0;
    int def = 0;
    int agi = 0;
    int intel = 0;
    double dpr = 0.0;
};

struct PartyTrioRow
{
    std::string trio;
    std::string formation;
    std::string preset;
    double mean_htk = 0.0;
    double squishy_ttd = 0.0;
    double mean_heal_pct = 0.0;
    double score = 0.0;
};

struct EnemyRosterRow
{
    std::string name;
    int tier = 0;
    int base_level = 1;
    int scaled_hp_lv50 = 0;
    int scaled_hp_lv99 = 0;
    int scaled_pwr_lv50 = 0;
    int scaled_exp_lv50 = 0;
    int scaled_zenny_lv50 = 0;
    bool hit_cap = false;
};

struct PhasePresetRow
{
    std::string phase;
    std::string preset;
    int world_tier = 0;
    double normal_htk = 0.0;
    double boss_htk = 0.0;
    double squishy_ttd = 0.0;
    double mean_heal_pct = 0.0;
    int walls = 0;
    int enemy_walls = 0;
    int overflows = 0;
    bool fairness_pass = true;
};

struct SweetSpotRow
{
    std::string preset;
    int curve = 0;
    std::string curve_name;
    int world_tier = 0;
    double mean_htk = 0.0;
    double normal_htk = 0.0;
    double boss_htk = 0.0;
    double squishy_ttd = 0.0;
    double mean_heal_pct = 0.0;
    double edge_vs_classic_pct = 0.0;
    double sweet_spot_score = 0.0;
    int dragon_uptime_turns = 0;
    bool fairness_pass = true;
};

struct LowLevelUpscaleRow
{
    std::string enemy_name;
    int base_level = 1;
    std::string preset;
    int world_tier = 0;
    int party_level = 15;
    int scaled_hp = 0;
    int scaled_pwr = 0;
    int scaled_def = 0;
    int scaled_int = 0;
    int phys_dmg = 0;
    int magic_dmg = 0;
    int breath_dmg = 0;
    int drain_dmg = 0;
    double htk = 0.0;
    double squishy_ttd = 0.0;
    bool fairness_pass = true;
};

struct DragonThreatRow
{
    int world_tier = 0;
    int phys_dmg = 0;
    int magic_dmg = 0;
    int breath_dmg = 0;
    int drain_dmg = 0;
    bool monotonic_pass = true;
};

struct RegenComparisonRow
{
    std::string preset;
    std::string curve_name;
    int world_tier = 0;
    int battle_regen_pct = 0;
    double normal_htk_off = 0.0;
    double normal_htk_on = 0.0;
    double miniboss_htk_off = 0.0;
    double miniboss_htk_on = 0.0;
    double boss_htk_off = 0.0;
    double boss_htk_on = 0.0;
    double ttd_off = 0.0;
    double ttd_on = 0.0;
    int dragon_uptime_off = 0;
    int dragon_uptime_on = 0;
    double max_boss_regen_ratio = 0.0;
    int regen_stalls = 0;
    bool pacing_pass = true;
};

struct SettingSweepRow
{
    std::string category;
    std::string setting;
    int samples = 0;
    int violations = 0;
    int overflows = 0;
    double min_val = 0.0;
    double max_val = 0.0;
    bool monotonic_ok = true;
    bool bounds_ok = true;
    bool pass = true;
};

struct CritCatchUpRow
{
    int level = 1;
    int world_tier = 0;
    int phys_crit_pct = 0;
    int spell_crit_pct = 0;
    int gap_pct = 0;
    double phys_expected_dpr = 0.0;
    double spell_expected_dpr = 0.0;
    bool capped_ok = true;
    bool catchup_ok = true;
};

struct SweepResults
{
    double elapsed_ms = 0.0;
    std::uint64_t permutations = 0;
    int threads_used = 1;
    int overflow_count = 0;
    int one_dmg_walls = 0;
    int enemy_walls = 0;
    int dragon_ap_underflows = 0;
    int regen_stalls = 0;
    bool dt_monotonic_pass = true;
    bool low_level_upscale_pass = true;
    bool regen_pacing_pass = true;
    bool settings_matrix_pass = true;
    bool crit_catchup_pass = true;
    bool all_guardrails_pass = true;
    std::vector<CurveRow> curves;
    std::vector<DragonTierRow> dragons;
    std::vector<SpellCurveRow> spells;
    std::vector<MasterRow> masters;
    std::vector<PartyTrioRow> party;
    std::vector<EnemyRosterRow> enemies;
    std::vector<SweetSpotRow> sweetspots;
    std::vector<PhasePresetRow> phases;
    std::vector<LowLevelUpscaleRow> low_level_upscale;
    std::vector<DragonThreatRow> dragon_threat;
    std::vector<RegenComparisonRow> regen_comparison;
    std::vector<SettingSweepRow> settings_matrix;
    std::vector<CritCatchUpRow> crit_catchup;
};

struct CliOptions
{
    std::string config_path = "tools/balance_sim/config.toml";
    std::string scaling_path;
    std::string out_dir = "build/balance-sim";
    std::string preset_filter;
    std::string domain = "all";
    std::string formats = "json,csv,md";
    std::string compare_pair;
    int threads = 0;
    bool quiet = false;
    bool show_help = false;
    bool self_test = false;
    bool dump_scaling = false;
};

} // namespace balance_sim
