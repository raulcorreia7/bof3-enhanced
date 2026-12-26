#include "sweep_runner.h"

#include "evaluator.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <numeric>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace balance_sim
{
namespace
{

const CharacterSpec* FindCharacter(const BalanceConfig& cfg, std::string_view name)
{
    for (const auto& ch : cfg.characters)
    {
        if (ch.name == name)
        {
            return &ch;
        }
    }
    return &cfg.characters.front();
}

const FormSpec& FindForm(const BalanceConfig& cfg, std::string_view name)
{
    for (const auto& f : cfg.forms)
    {
        if (f.name == name)
        {
            return f;
        }
    }
    return cfg.forms.front();
}

const MasterSpec& FindMaster(const BalanceConfig& cfg, std::string_view name)
{
    for (const auto& m : cfg.masters)
    {
        if (m.name == name)
        {
            return m;
        }
    }
    return cfg.masters.front();
}

double Percentile(std::vector<double> values, double pct)
{
    if (values.empty())
    {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double idx = (pct / 100.0) * static_cast<double>(values.size() - 1);
    return values[static_cast<std::size_t>(idx)];
}

bool WantsDomain(const std::string& requested, const char* target)
{
    return requested == "all" || requested == target;
}

int ResolveThreads(int requested)
{
    if (requested > 0)
    {
        return requested;
    }
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0 ? static_cast<int>(hw) : 1;
}

struct GamePhaseSpec
{
    const char* name = "";
    std::vector<int> levels;
    int min_enemy_level = 1;
    int max_enemy_level = 255;
};

std::vector<GamePhaseSpec> BuildBoF3Phases()
{
    return {
        {"Childhood", {5, 10, 15}, 1, 18},  {"Early Adult", {24, 30}, 15, 35},
        {"Late Adult", {40, 50}, 30, 58},   {"Endgame", {70, 99}, 45, 255},
        {"Post-Game", {150, 255}, 45, 255},
    };
}

const GamePhaseSpec& PhaseForLevel(int lv, const std::vector<GamePhaseSpec>& phases)
{
    if (lv <= 18)
    {
        return phases[0];
    }
    if (lv <= 32)
    {
        return phases[1];
    }
    if (lv <= 50)
    {
        return phases[2];
    }
    if (lv <= 99)
    {
        return phases[3];
    }
    return phases[4];
}

const FormSpec& PhaseFormForLevel(const BalanceConfig& cfg, int lv)
{
    if (lv < 10)
    {
        return FindForm(cfg, "Human");
    }
    if (lv < 20)
    {
        return FindForm(cfg, "Whelp");
    }
    if (lv < 35)
    {
        return FindForm(cfg, "Myrmidon");
    }
    if (lv < 45)
    {
        return FindForm(cfg, "Trygon");
    }
    return FindForm(cfg, "Kaiser");
}

const MasterSpec& PhaseMasterForLevel(const BalanceConfig& cfg, int lv, bool is_caster)
{
    if (is_caster)
    {
        return FindMaster(cfg, "None");
    }
    if (lv < 10)
    {
        return FindMaster(cfg, "None");
    }
    if (lv < 35)
    {
        return FindMaster(cfg, "Bunyan");
    }
    return FindMaster(cfg, "Fahl");
}

int BestUnlockedHealBase(const BalanceConfig& cfg, int lv)
{
    int best = 35;
    for (const auto& sp : cfg.spells)
    {
        if (sp.side == "player" && sp.category == "heal" && !sp.is_aoe && sp.unlock_level <= lv)
        {
            best = std::max(best, sp.base_value);
        }
    }
    return best;
}

const SpellSpec* BestUnlockedAttackSpell(const BalanceConfig& cfg, int lv)
{
    const SpellSpec* best = nullptr;
    for (const auto& sp : cfg.spells)
    {
        if (sp.side == "player" && sp.category == "magic" && sp.unlock_level <= lv)
        {
            if (best == nullptr || sp.base_value > best->base_value)
            {
                best = &sp;
            }
        }
    }
    return best;
}

struct MetricsAccum
{
    double htk_sum = 0.0;
    double normal_htk_sum = 0.0;
    double boss_htk_sum = 0.0;
    double ttd_min = 999.0;
    double heal_pct_sum = 0.0;
    int count = 0;
    int normal_count = 0;
    int boss_count = 0;
    int walls = 0;
    int enemy_walls = 0;
    int overflows = 0;
    std::vector<double> damages;
};

MetricsAccum EvaluatePresetSlice(const BalanceConfig& cfg, const PresetSpec& preset,
                                 const std::vector<int>& levels, int formation_id)
{
    MetricsAccum acc;
    const auto phases = BuildBoF3Phases();
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    const FormationSpec& form = cfg.formations[static_cast<std::size_t>(
        std::clamp(formation_id, 0, static_cast<int>(cfg.formations.size() - 1)))];

    for (const int lv : levels)
    {
        if (lv > preset.max_level)
        {
            continue;
        }
        const GamePhaseSpec& phase = PhaseForLevel(lv, phases);
        const FormSpec& ryu_boss_form = PhaseFormForLevel(cfg, lv);
        const FormSpec& human = FindForm(cfg, "Human");
        const MasterSpec& ryu_master = PhaseMasterForLevel(cfg, lv, false);
        const MasterSpec& nina_master = PhaseMasterForLevel(cfg, lv, true);
        const int best_heal_base = BestUnlockedHealBase(cfg, lv);
        const SpellSpec* best_spell = BestUnlockedAttackSpell(cfg, lv);

        StatBlock ryu_human =
            ComputePlayerStats(*ryu, lv, ryu_master, human, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints, preset.world_tier);
        StatBlock ryu_boss = ComputePlayerStats(*ryu, lv, ryu_master, ryu_boss_form, preset.curve,
                                                preset.player_stat_pct,
                                                cfg.sweep.growth_checkpoints, preset.world_tier);
        StatBlock nina_s =
            ComputePlayerStats(*nina, lv, nina_master, human, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints, preset.world_tier);
        const int gear_weapon = std::min(145, 10 + (lv * 2));
        const int gear_armor = std::min(125, 14 + ((lv * 9) / 5));
        ryu_human.pwr = std::min(999, ryu_human.pwr + gear_weapon);
        ryu_human.def = std::min(999, ryu_human.def + gear_armor);
        ryu_boss.pwr = std::min(999, ryu_boss.pwr + gear_weapon);
        ryu_boss.def = std::min(999, ryu_boss.def + gear_armor);
        nina_s.def = std::min(999, nina_s.def + ((gear_armor * 4) / 5));

        const int heal = EvalHealAmount(nina_s, best_heal_base, preset.curve, form.id, 2,
                                        preset.world_tier, preset.player_stat_pct);
        const double heal_pct =
            100.0 * static_cast<double>(heal) / static_cast<double>(std::max(1, nina_s.hp));

        for (const auto& enemy : cfg.enemies)
        {
            if (enemy.tier == 1)
            {
                continue;
            }
            if (enemy.base_level < phase.min_enemy_level ||
                enemy.base_level > phase.max_enemy_level)
            {
                continue;
            }
            const int target_level = preset.world_tier > scaling::kWorldTierNeutral
                                         ? scaling::EvalDragonTrialTargetLevel(
                                               enemy.base_level, lv, preset.world_tier)
                                         : enemy.base_level;
            const ScaledEnemy scaled =
                ComputeScaledEnemy(enemy, target_level, preset.world_tier, preset.boss_mode,
                                   preset.curve, preset.enemy_stat_pct, preset.max_level);
            const bool is_boss_enc = enemy.tier >= 3;
            const StatBlock& ryu_active = is_boss_enc ? ryu_boss : ryu_human;
            const bool is_dragon_form = is_boss_enc && (ryu_boss_form.name != "Human");
            const int phys_dmg =
                EvalPlayerPhysicalDamage(ryu_active, scaled, preset.curve, form.id, 0, 120,
                                         is_dragon_form, preset.world_tier, preset.player_stat_pct);
            const int spell_dmg =
                best_spell != nullptr
                    ? EvalPlayerSpellDamage(nina_s, scaled, *best_spell, preset.curve, form.id, 2,
                                            preset.world_tier, preset.player_stat_pct)
                    : phys_dmg;
            const int dmg = std::max(phys_dmg, spell_dmg);
            const int ephys = EvalEnemyHitDamage(scaled, nina_s, preset.curve, form.id, 2,
                                                 form.dmg_taken_mult, preset.party_edge_pct,
                                                 preset.world_tier, preset.player_stat_pct);
            const int espell = EvalEnemySpellDamage(scaled, nina_s, preset.curve, form.id, 2,
                                                    form.dmg_taken_mult, preset.party_edge_pct,
                                                    preset.world_tier, preset.player_stat_pct);
            const int ebreath =
                EvalEnemyBreathDamage(scaled, nina_s, preset.curve, form.id, 2, form.dmg_taken_mult,
                                      preset.world_tier, preset.player_stat_pct);
            const int edmg = std::max({ephys, espell, ebreath});
            const double htk =
                static_cast<double>(scaled.stats.hp) / static_cast<double>(std::max(1, dmg));
            acc.damages.push_back(static_cast<double>(dmg));
            acc.htk_sum += htk;
            if (enemy.tier == 0)
            {
                acc.normal_htk_sum += htk;
                ++acc.normal_count;
            }
            else if (enemy.tier >= 3)
            {
                acc.boss_htk_sum += htk;
                ++acc.boss_count;
            }
            const int max_ttd_enemy_lv = lv < 10 ? lv : (lv + 2);
            if (enemy.tier == 0 && enemy.base_level <= max_ttd_enemy_lv)
            {
                // Nina joins in Wyndia (~Lv 8-10); before Lv 8 Ryu is the frontline member.
                const StatBlock& squishy = lv < 8 ? ryu_human : nina_s;
                const int sq_phys = EvalEnemyHitDamage(scaled, squishy, preset.curve, form.id, 2,
                                                       form.dmg_taken_mult, preset.party_edge_pct,
                                                       preset.world_tier, preset.player_stat_pct);
                const int sq_spell = EvalEnemySpellDamage(
                    scaled, squishy, preset.curve, form.id, 2, form.dmg_taken_mult,
                    preset.party_edge_pct, preset.world_tier, preset.player_stat_pct);
                const int sq_breath = EvalEnemyBreathDamage(
                    scaled, squishy, preset.curve, form.id, 2, form.dmg_taken_mult,
                    preset.world_tier, preset.player_stat_pct);
                const int sq_dmg = std::max({sq_phys, sq_spell, sq_breath});
                acc.ttd_min = std::min(acc.ttd_min, static_cast<double>(squishy.hp) /
                                                        static_cast<double>(std::max(1, sq_dmg)));
            }
            acc.heal_pct_sum += heal_pct;
            acc.walls += (dmg <= 1 && enemy.base.hp > 50) ? 1 : 0;
            acc.enemy_walls += (edmg <= 1 && enemy.base.pwr > 15) ? 1 : 0;
            acc.overflows += (scaled.stats.hp > scaling::kEnemyHpSentinel) ? 1 : 0;
            ++acc.count;
        }
    }
    return acc;
}

std::vector<CurveRow> RunCurvesDomain(const BalanceConfig& cfg, int threads,
                                      std::uint64_t& permutations)
{
    const std::size_t n = cfg.sweep.curves.size();
    std::vector<CurveRow> rows(n);
    std::vector<std::thread> pool;
    const int workers = std::min(threads, std::max(1, static_cast<int>(n)));
    pool.reserve(static_cast<std::size_t>(workers));
    for (int w = 0; w < workers; ++w)
    {
        pool.emplace_back(
            [&, w, workers]()
            {
                for (std::size_t i = static_cast<std::size_t>(w); i < n;
                     i += static_cast<std::size_t>(workers))
                {
                    PresetSpec p;
                    p.curve = static_cast<int>(i);
                    p.max_level = 255;
                    const auto acc = EvaluatePresetSlice(cfg, p, cfg.sweep.levels, 0);
                    const double denom = static_cast<double>(std::max(1, acc.count));
                    rows[i] = CurveRow{
                        .curve = static_cast<int>(i),
                        .curve_name = cfg.sweep.curves[i],
                        .mean_htk = acc.htk_sum / denom,
                        .mean_ttd = acc.count > 0 ? acc.ttd_min : 0.0,
                        .p50_dmg = Percentile(acc.damages, 50.0),
                        .p95_dmg = Percentile(acc.damages, 95.0),
                        .mean_heal_pct = acc.heal_pct_sum / denom,
                        .overflow_count = acc.overflows,
                        .one_dmg_walls = acc.walls,
                    };
                }
            });
    }
    for (auto& t : pool)
    {
        t.join();
    }
    const double classic_htk = (!rows.empty() && rows[0].mean_htk > 0.0) ? rows[0].mean_htk : 1.0;
    for (auto& r : rows)
    {
        r.edge_vs_classic_pct = 100.0 * ((classic_htk / std::max(0.01, r.mean_htk)) - 1.0);
        r.sweet_spot_score = EvalSweetSpotScore(
            r.mean_htk, cfg.targets.target_htk_normal, r.mean_ttd, cfg.targets.hardcore_min_ttd,
            r.mean_heal_pct, r.edge_vs_classic_pct, cfg.targets);
        permutations += static_cast<std::uint64_t>(cfg.sweep.levels.size() * cfg.enemies.size());
    }
    return rows;
}

std::vector<DragonTierRow> RunDragonsDomain(const BalanceConfig& cfg, std::uint64_t& permutations)
{
    std::vector<DragonTierRow> rows;
    const FormSpec& kaiser = FindForm(cfg, "Kaiser");
    const MasterSpec& none = FindMaster(cfg, "None");
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    const StatBlock ryu50 =
        ComputePlayerStats(*ryu, 50, none, kaiser, 1, 125, cfg.sweep.growth_checkpoints);
    const std::vector<int> phase_levels = {10, 24, 45, 70, 150};
    for (const int tier : cfg.sweep.dragon_trials)
    {
        double best_score = -1.0;
        DragonTierRow best_row;
        const auto wt = scaling::EvalWorldTierProfile(tier, 50, 255);
        for (int c = 0; c < static_cast<int>(cfg.sweep.curves.size()); ++c)
        {
            PresetSpec p;
            p.curve = c;
            p.world_tier = tier;
            p.boss_mode = 2;
            p.player_stat_pct = c == 4 ? 150 : ((c == 0 || c == 1) ? 100 : 125);
            p.party_edge_pct = c == 4 ? 14 : (c == 0 ? 0 : (c == 3 ? 4 : 10));
            p.max_level = 255;
            const auto acc = EvaluatePresetSlice(cfg, p, phase_levels, 0);
            const double norm_htk =
                acc.normal_count > 0 ? (acc.normal_htk_sum / static_cast<double>(acc.normal_count))
                                     : 0.0;
            const double boss_htk =
                acc.boss_count > 0 ? (acc.boss_htk_sum / static_cast<double>(acc.boss_count)) : 0.0;
            const double denom = static_cast<double>(std::max(1, acc.count));
            const double heal_pct = acc.heal_pct_sum / denom;
            const double score =
                0.5 * EvalSweetSpotScore(norm_htk, cfg.targets.target_htk_normal, acc.ttd_min,
                                         cfg.targets.hardcore_min_ttd, heal_pct, 15.0,
                                         cfg.targets) +
                0.5 * EvalSweetSpotScore(boss_htk, cfg.targets.target_htk_boss, acc.ttd_min,
                                         cfg.targets.hardcore_min_ttd, heal_pct, 15.0, cfg.targets);
            if (score > best_score)
            {
                best_score = score;
                best_row = DragonTierRow{
                    .world_tier = tier,
                    .best_curve = cfg.sweep.curves[static_cast<std::size_t>(c)],
                    .sweet_spot_score = score,
                    .mean_htk = boss_htk,
                    .squishy_ttd = acc.ttd_min,
                    .mean_heal_pct = heal_pct,
                    .reward_mult = wt.exp_mult,
                    .pack_delta = wt.pack_delta,
                    .kaiser_uptime_turns = EvalDragonUptimeTurns(ryu50, kaiser, c, tier),
                    .fairness_pass =
                        CheckFairnessGuardrails(acc.ttd_min, cfg.targets.hardcore_min_ttd, heal_pct,
                                                acc.walls, acc.overflows, 0, cfg.targets),
                };
            }
            permutations += static_cast<std::uint64_t>(cfg.enemies.size());
        }
        rows.push_back(std::move(best_row));
    }
    return rows;
}

std::vector<SpellCurveRow> RunSpellsDomain(const BalanceConfig& cfg, std::uint64_t& permutations)
{
    std::vector<SpellCurveRow> rows;
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    const FormSpec& human = FindForm(cfg, "Human");
    const MasterSpec& none = FindMaster(cfg, "None");
    const std::vector<int> sample_levels = {10, 30, 50, 99, 255};
    for (const auto& sp : cfg.spells)
    {
        if (sp.side != "player")
        {
            continue;
        }
        for (const int lv : sample_levels)
        {
            const StatBlock caster =
                ComputePlayerStats(*nina, lv, none, human, 1, 125, cfg.sweep.growth_checkpoints);
            int sum_dmg = 0;
            int max_dmg = 0;
            int enemies_tested = 0;
            for (const auto& enemy : cfg.enemies)
            {
                if (enemy.tier != 0 && enemy.tier != 3)
                {
                    continue;
                }
                const int target_lv =
                    scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, 2);
                const ScaledEnemy scaled = ComputeScaledEnemy(enemy, target_lv, 2, 2, 1, 100, 255);
                const int dmg = EvalPlayerSpellDamage(caster, scaled, sp, 1, 4, 2, 2);
                sum_dmg += dmg;
                max_dmg = std::max(max_dmg, dmg);
                ++enemies_tested;
            }
            const int mean_dmg = enemies_tested > 0 ? (sum_dmg / enemies_tested) : 0;
            for (const bool unblocked : {false, true})
            {
                rows.push_back(SpellCurveRow{
                    .spell_name = sp.name,
                    .category = sp.category,
                    .level = lv,
                    .curve = 1,
                    .unblocked = unblocked,
                    .available = unblocked || (lv >= sp.unlock_level),
                    .mean_damage = mean_dmg,
                    .max_damage = max_dmg,
                });
            }
            permutations += static_cast<std::uint64_t>(enemies_tested * 2);
        }
    }
    return rows;
}

std::vector<MasterRow> RunMastersDomain(const BalanceConfig& cfg, std::uint64_t& permutations)
{
    std::vector<MasterRow> rows;
    const FormSpec& human = FindForm(cfg, "Human");
    const ScaledEnemy bench = ComputeScaledEnemy(cfg.enemies.back(), 50, 0, 2, 1, 125, 255);
    for (const auto& ch : cfg.characters)
    {
        for (const auto& m : cfg.masters)
        {
            const StatBlock s =
                ComputePlayerStats(ch, 50, m, human, 1, 125, cfg.sweep.growth_checkpoints);
            const double phys = EvalPlayerPhysicalDamage(s, bench, 1, 0, 0, 100, false);
            rows.push_back(MasterRow{
                .character = ch.name,
                .master = m.name,
                .level = 50,
                .hp = s.hp,
                .ap = s.ap,
                .pwr = s.pwr,
                .def = s.def,
                .agi = s.agi,
                .intel = s.intel,
                .dpr = phys,
            });
            ++permutations;
        }
    }
    return rows;
}

std::vector<PartyTrioRow> RunPartyDomain(const BalanceConfig& cfg, const std::string& preset_filter,
                                         std::uint64_t& permutations)
{
    std::vector<PartyTrioRow> rows;
    for (const auto& preset : cfg.presets)
    {
        if (!preset_filter.empty() && preset.name != preset_filter)
        {
            continue;
        }
        for (const auto& trio : cfg.sweep.party_trios)
        {
            const std::string label = trio[0] + "/" + trio[1] + "/" + trio[2];
            for (const auto& form : cfg.formations)
            {
                const auto acc = EvaluatePresetSlice(cfg, preset, {50}, form.id);
                const double denom = static_cast<double>(std::max(1, acc.count));
                const double htk = acc.htk_sum / denom;
                const double heal = acc.heal_pct_sum / denom;
                rows.push_back(PartyTrioRow{
                    .trio = label,
                    .formation = form.name,
                    .preset = preset.name,
                    .mean_htk = htk,
                    .squishy_ttd = acc.ttd_min,
                    .mean_heal_pct = heal,
                    .score =
                        EvalSweetSpotScore(htk, cfg.targets.target_htk_boss, acc.ttd_min,
                                           cfg.targets.hardcore_min_ttd, heal, 10.0, cfg.targets),
                });
                permutations += static_cast<std::uint64_t>(acc.count);
            }
        }
    }
    return rows;
}

std::vector<EnemyRosterRow> RunEnemiesDomain(const BalanceConfig& cfg, std::uint64_t& permutations)
{
    std::vector<EnemyRosterRow> rows;
    rows.reserve(cfg.enemies.size());
    for (const auto& enemy : cfg.enemies)
    {
        const ScaledEnemy e50 = ComputeScaledEnemy(enemy, 50, 0, 2, 1, 125, 255);
        const ScaledEnemy e99 = ComputeScaledEnemy(enemy, 99, 0, 2, 1, 125, 255);
        rows.push_back(EnemyRosterRow{
            .name = enemy.name,
            .tier = enemy.tier,
            .base_level = enemy.base_level,
            .scaled_hp_lv50 = e50.stats.hp,
            .scaled_hp_lv99 = e99.stats.hp,
            .scaled_pwr_lv50 = e50.stats.pwr,
            .scaled_exp_lv50 = e50.exp,
            .scaled_zenny_lv50 = e50.zenny,
            .hit_cap = (e99.stats.hp == scaling::kEnemyHpCap),
        });
        permutations += 2;
    }
    return rows;
}

std::vector<SweetSpotRow> RunSweetSpotsDomain(const BalanceConfig& cfg,
                                              const std::string& preset_filter,
                                              std::vector<PhasePresetRow>& out_phases,
                                              int& overflows, int& walls, int& dragon_underflows,
                                              std::uint64_t& permutations)
{
    std::vector<SweetSpotRow> rows;
    const auto phases = BuildBoF3Phases();
    const FormSpec& kaiser = FindForm(cfg, "Kaiser");
    const MasterSpec& none = FindMaster(cfg, "None");
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    double classic_htk = 1.0;

    for (const auto& preset : cfg.presets)
    {
        if (!preset_filter.empty() && preset.name != preset_filter && preset.name != "Off")
        {
            continue;
        }
        const auto acc = EvaluatePresetSlice(cfg, preset, cfg.sweep.levels, 0);
        const double denom = static_cast<double>(std::max(1, acc.count));
        const double htk = acc.htk_sum / denom;
        const double normal_htk = acc.normal_count > 0
                                      ? (acc.normal_htk_sum / static_cast<double>(acc.normal_count))
                                      : 0.0;
        const double boss_htk =
            acc.boss_count > 0 ? (acc.boss_htk_sum / static_cast<double>(acc.boss_count)) : 0.0;
        const double heal = acc.heal_pct_sum / denom;
        if (preset.name == "Off" && htk > 0.0)
        {
            classic_htk = htk;
        }
        const double edge_pct = 100.0 * ((classic_htk / std::max(0.01, htk)) - 1.0);
        const StatBlock ryu50 =
            ComputePlayerStats(*ryu, 50, none, kaiser, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints, preset.world_tier);
        const int uptime = EvalDragonUptimeTurns(ryu50, kaiser, preset.curve, preset.world_tier);
        const double min_ttd = (preset.name == "Balanced" || preset.name == "Dynamic")
                                   ? cfg.targets.modern_min_ttd
                                   : cfg.targets.hardcore_min_ttd;
        const bool pass = CheckFairnessGuardrails(
            acc.ttd_min, min_ttd, heal, acc.walls, acc.overflows,
            uptime < cfg.targets.min_dragon_uptime_turns ? 1 : 0, cfg.targets);
        overflows += acc.overflows;
        walls += acc.walls;
        if (uptime < cfg.targets.min_dragon_uptime_turns)
        {
            ++dragon_underflows;
        }
        const std::string cname =
            (preset.curve >= 0 && preset.curve < static_cast<int>(cfg.sweep.curves.size()))
                ? cfg.sweep.curves[static_cast<std::size_t>(preset.curve)]
                : "Unknown";
        const double score =
            0.5 * EvalSweetSpotScore(normal_htk, cfg.targets.target_htk_normal, acc.ttd_min,
                                     min_ttd, heal, edge_pct, cfg.targets) +
            0.5 * EvalSweetSpotScore(boss_htk, cfg.targets.target_htk_boss, acc.ttd_min, min_ttd,
                                     heal, edge_pct, cfg.targets);
        rows.push_back(SweetSpotRow{
            .preset = preset.name,
            .curve = preset.curve,
            .curve_name = cname,
            .world_tier = preset.world_tier,
            .mean_htk = htk,
            .normal_htk = normal_htk,
            .boss_htk = boss_htk,
            .squishy_ttd = acc.ttd_min,
            .mean_heal_pct = heal,
            .edge_vs_classic_pct = edge_pct,
            .sweet_spot_score = score,
            .dragon_uptime_turns = uptime,
            .fairness_pass = pass,
        });
        permutations += static_cast<std::uint64_t>(acc.count);

        for (const auto& phase : phases)
        {
            const auto pacc = EvaluatePresetSlice(cfg, preset, phase.levels, 0);
            if (pacc.count == 0)
            {
                continue;
            }
            const double p_norm =
                pacc.normal_count > 0
                    ? (pacc.normal_htk_sum / static_cast<double>(pacc.normal_count))
                    : 0.0;
            const double p_boss = pacc.boss_count > 0
                                      ? (pacc.boss_htk_sum / static_cast<double>(pacc.boss_count))
                                      : 0.0;
            const double p_heal = pacc.heal_pct_sum / static_cast<double>(pacc.count);
            const double p_ttd = pacc.ttd_min < 900.0 ? pacc.ttd_min : 9.99;
            const bool p_pass = CheckFairnessGuardrails(p_ttd, min_ttd, p_heal, pacc.walls,
                                                        pacc.overflows, 0, cfg.targets);
            out_phases.push_back(PhasePresetRow{
                .phase = phase.name,
                .preset = preset.name,
                .world_tier = preset.world_tier,
                .normal_htk = p_norm,
                .boss_htk = p_boss,
                .squishy_ttd = p_ttd,
                .mean_heal_pct = p_heal,
                .walls = pacc.walls,
                .enemy_walls = pacc.enemy_walls,
                .overflows = pacc.overflows,
                .fairness_pass = p_pass,
            });
        }
    }
    return rows;
}

std::vector<DragonThreatRow> RunDragonThreatDomain(const BalanceConfig& cfg,
                                                   bool& all_monotonic_pass,
                                                   std::uint64_t& permutations)
{
    std::vector<DragonThreatRow> rows;
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    const FormSpec& human = FindForm(cfg, "Human");
    const MasterSpec& none = FindMaster(cfg, "None");
    const EnemySpec* bench = nullptr;
    for (const auto& e : cfg.enemies)
    {
        if (e.name == "Dragonfly" || e.base_level == 50)
        {
            bench = &e;
            break;
        }
    }
    if (bench == nullptr && !cfg.enemies.empty())
    {
        bench = &cfg.enemies.front();
    }
    if (bench == nullptr)
    {
        return rows;
    }

    int prev_phys = -1;
    int prev_magic = -1;
    int prev_breath = -1;
    int prev_drain = -1;
    for (const int tier : cfg.sweep.dragon_trials)
    {
        StatBlock nina50 =
            ComputePlayerStats(*nina, 50, none, human, 2, 125, cfg.sweep.growth_checkpoints, tier);
        nina50.def = std::min(999, nina50.def + 45);
        const int target_lv =
            tier > 0 ? scaling::EvalDragonTrialTargetLevel(bench->base_level, 50, tier)
                     : bench->base_level;
        const ScaledEnemy scaled = ComputeScaledEnemy(*bench, target_lv, tier, 2, 2, 100, 255);
        const int phys = EvalEnemyHitDamage(scaled, nina50, 2, 0, 2, 1.0, 10, tier, 125);
        const int magic = EvalEnemySpellDamage(scaled, nina50, 2, 0, 2, 1.0, 10, tier, 125);
        const int breath = EvalEnemyBreathDamage(scaled, nina50, 2, 0, 2, 1.0, tier, 125);
        const int drain = EvalEnemyDrainDamage(scaled, nina50, 2, 0, 2, 1.0, tier, 125);
        const bool mono = (prev_phys < 0) || (phys > prev_phys && magic > prev_magic &&
                                              breath > prev_breath && drain > prev_drain);
        if (!mono)
        {
            all_monotonic_pass = false;
        }
        rows.push_back(DragonThreatRow{
            .world_tier = tier,
            .phys_dmg = phys,
            .magic_dmg = magic,
            .breath_dmg = breath,
            .drain_dmg = drain,
            .monotonic_pass = mono,
        });
        prev_phys = phys;
        prev_magic = magic;
        prev_breath = breath;
        prev_drain = drain;
        ++permutations;
    }
    return rows;
}

std::vector<LowLevelUpscaleRow> RunLowLevelUpscaleDomain(const BalanceConfig& cfg,
                                                         int& out_enemy_walls, int& out_walls,
                                                         int& out_overflows, bool& all_pass,
                                                         std::uint64_t& permutations)
{
    std::vector<LowLevelUpscaleRow> rows;
    const std::array<std::string_view, 3> target_names = {"Goblin", "Eye Goo", "Mage Goo"};
    const std::vector<int> party_levels = {15, 30, 50, 70, 99, 150, 255};
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    const FormSpec& human = FindForm(cfg, "Human");

    for (const auto& enemy : cfg.enemies)
    {
        if (std::find(target_names.begin(), target_names.end(), enemy.name) == target_names.end())
        {
            continue;
        }
        for (const auto& preset : cfg.presets)
        {
            const double min_ttd = (preset.name == "Balanced" || preset.name == "Dynamic")
                                       ? cfg.targets.modern_min_ttd
                                       : cfg.targets.hardcore_min_ttd;
            for (const int lv : party_levels)
            {
                if (lv > preset.max_level)
                {
                    continue;
                }
                const MasterSpec& ryu_master = PhaseMasterForLevel(cfg, lv, false);
                const MasterSpec& nina_master = PhaseMasterForLevel(cfg, lv, true);
                const SpellSpec* best_spell = BestUnlockedAttackSpell(cfg, lv);
                StatBlock ryu_s = ComputePlayerStats(
                    *ryu, lv, ryu_master, human, preset.curve, preset.player_stat_pct,
                    cfg.sweep.growth_checkpoints, preset.world_tier);
                StatBlock nina_s = ComputePlayerStats(
                    *nina, lv, nina_master, human, preset.curve, preset.player_stat_pct,
                    cfg.sweep.growth_checkpoints, preset.world_tier);
                const int gear_weapon = std::min(145, 10 + (lv * 2));
                const int gear_armor = std::min(125, 14 + ((lv * 9) / 5));
                ryu_s.pwr = std::min(999, ryu_s.pwr + gear_weapon);
                ryu_s.def = std::min(999, ryu_s.def + gear_armor);
                nina_s.def = std::min(999, nina_s.def + ((gear_armor * 4) / 5));

                const int eff_dt = preset.world_tier > 0 ? preset.world_tier : 2;
                const int target_lv =
                    scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, eff_dt);
                const ScaledEnemy scaled = ComputeScaledEnemy(
                    enemy, target_lv, eff_dt, 2, preset.curve, preset.enemy_stat_pct, 255);
                const int p_phys = EvalPlayerPhysicalDamage(ryu_s, scaled, preset.curve, 0, 0, 120,
                                                            false, eff_dt, preset.player_stat_pct);
                const int p_spell =
                    best_spell != nullptr
                        ? EvalPlayerSpellDamage(nina_s, scaled, *best_spell, preset.curve, 0, 2,
                                                eff_dt, preset.player_stat_pct)
                        : p_phys;
                const int p_dmg = std::max(p_phys, p_spell);
                const int e_phys =
                    EvalEnemyHitDamage(scaled, nina_s, preset.curve, 0, 2, 1.0,
                                       preset.party_edge_pct, eff_dt, preset.player_stat_pct);
                const int e_magic =
                    EvalEnemySpellDamage(scaled, nina_s, preset.curve, 0, 2, 1.0,
                                         preset.party_edge_pct, eff_dt, preset.player_stat_pct);
                const int e_breath = EvalEnemyBreathDamage(scaled, nina_s, preset.curve, 0, 2, 1.0,
                                                           eff_dt, preset.player_stat_pct);
                const int e_drain = EvalEnemyDrainDamage(scaled, nina_s, preset.curve, 0, 2, 1.0,
                                                         eff_dt, preset.player_stat_pct);
                const int e_max = std::max({e_phys, e_magic, e_breath, e_drain});
                const double htk =
                    static_cast<double>(scaled.stats.hp) / static_cast<double>(std::max(1, p_dmg));
                const double ttd =
                    static_cast<double>(nina_s.hp) / static_cast<double>(std::max(1, e_max));
                const bool p_wall = (p_dmg <= 1);
                const bool e_wall = (e_max <= 1);
                const bool ovf = (scaled.stats.hp > scaling::kEnemyHpSentinel);
                if (p_wall)
                {
                    ++out_walls;
                }
                if (e_wall)
                {
                    ++out_enemy_walls;
                }
                if (ovf)
                {
                    ++out_overflows;
                }
                const bool row_pass = !p_wall && !e_wall && !ovf && ttd >= min_ttd;
                if (!row_pass)
                {
                    all_pass = false;
                }
                rows.push_back(LowLevelUpscaleRow{
                    .enemy_name = enemy.name,
                    .base_level = enemy.base_level,
                    .preset = preset.name,
                    .world_tier = eff_dt,
                    .party_level = lv,
                    .scaled_hp = scaled.stats.hp,
                    .scaled_pwr = scaled.stats.pwr,
                    .scaled_def = scaled.stats.def,
                    .scaled_int = scaled.stats.intel,
                    .phys_dmg = e_phys,
                    .magic_dmg = e_magic,
                    .breath_dmg = e_breath,
                    .drain_dmg = e_drain,
                    .htk = htk,
                    .squishy_ttd = ttd,
                    .fairness_pass = row_pass,
                });
                ++permutations;
            }
        }
        // Also verify mythic DT 20 post-game upscaling (Lv 99 & Lv 255): zero walls & zero
        // overflows.
        for (const int lv : {99, 255})
        {
            const MasterSpec& ryu_master = PhaseMasterForLevel(cfg, lv, false);
            const MasterSpec& nina_master = PhaseMasterForLevel(cfg, lv, true);
            const SpellSpec* best_spell = BestUnlockedAttackSpell(cfg, lv);
            StatBlock ryu_s = ComputePlayerStats(*ryu, lv, ryu_master, human, 3, 125,
                                                 cfg.sweep.growth_checkpoints, 20);
            StatBlock nina_s = ComputePlayerStats(*nina, lv, nina_master, human, 3, 125,
                                                  cfg.sweep.growth_checkpoints, 20);
            const int gear_weapon = std::min(145, 10 + (lv * 2));
            const int gear_armor = std::min(125, 14 + ((lv * 9) / 5));
            ryu_s.pwr = std::min(999, ryu_s.pwr + gear_weapon);
            ryu_s.def = std::min(999, ryu_s.def + gear_armor);
            nina_s.def = std::min(999, nina_s.def + ((gear_armor * 4) / 5));
            const int target_lv =
                scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, 20);
            const ScaledEnemy scaled = ComputeScaledEnemy(enemy, target_lv, 20, 2, 3, 100, 255);
            const int p_phys =
                EvalPlayerPhysicalDamage(ryu_s, scaled, 3, 0, 0, 120, false, 20, 125);
            const int p_spell =
                best_spell != nullptr
                    ? EvalPlayerSpellDamage(nina_s, scaled, *best_spell, 3, 0, 2, 20, 125)
                    : p_phys;
            const int p_dmg = std::max(p_phys, p_spell);
            const int e_phys = EvalEnemyHitDamage(scaled, nina_s, 3, 0, 2, 1.0, 4, 20, 125);
            const int e_magic = EvalEnemySpellDamage(scaled, nina_s, 3, 0, 2, 1.0, 4, 20, 125);
            const int e_breath = EvalEnemyBreathDamage(scaled, nina_s, 3, 0, 2, 1.0, 20, 125);
            const int e_drain = EvalEnemyDrainDamage(scaled, nina_s, 3, 0, 2, 1.0, 20, 125);
            const int e_max = std::max({e_phys, e_magic, e_breath, e_drain});
            const bool p_wall = (p_dmg <= 1);
            const bool e_wall = (e_max <= 1);
            const bool ovf = (scaled.stats.hp > scaling::kEnemyHpSentinel);
            if (p_wall)
            {
                ++out_walls;
            }
            if (e_wall)
            {
                ++out_enemy_walls;
            }
            if (ovf)
            {
                ++out_overflows;
            }
            const bool row_pass = !p_wall && !e_wall && !ovf;
            if (!row_pass)
            {
                all_pass = false;
            }
            rows.push_back(LowLevelUpscaleRow{
                .enemy_name = enemy.name,
                .base_level = enemy.base_level,
                .preset = "MythicDT20",
                .world_tier = 20,
                .party_level = lv,
                .scaled_hp = scaled.stats.hp,
                .scaled_pwr = scaled.stats.pwr,
                .scaled_def = scaled.stats.def,
                .scaled_int = scaled.stats.intel,
                .phys_dmg = e_phys,
                .magic_dmg = e_magic,
                .breath_dmg = e_breath,
                .drain_dmg = e_drain,
                .htk =
                    static_cast<double>(scaled.stats.hp) / static_cast<double>(std::max(1, p_dmg)),
                .squishy_ttd =
                    static_cast<double>(nina_s.hp) / static_cast<double>(std::max(1, e_max)),
                .fairness_pass = row_pass,
            });
            ++permutations;
        }
    }
    return rows;
}

} // namespace

SweepResults RunBalanceSweep(const BalanceConfig& config, const CliOptions& options)
{
    const auto t0 = std::chrono::steady_clock::now();
    SweepResults results;
    results.threads_used = ResolveThreads(options.threads);

    if (WantsDomain(options.domain, "curves"))
    {
        results.curves = RunCurvesDomain(config, results.threads_used, results.permutations);
    }
    if (WantsDomain(options.domain, "dragons"))
    {
        results.dragons = RunDragonsDomain(config, results.permutations);
        results.dragon_threat =
            RunDragonThreatDomain(config, results.dt_monotonic_pass, results.permutations);
        if (!results.dt_monotonic_pass)
        {
            results.all_guardrails_pass = false;
        }
    }
    if (WantsDomain(options.domain, "spells"))
    {
        results.spells = RunSpellsDomain(config, results.permutations);
    }
    if (WantsDomain(options.domain, "masters"))
    {
        results.masters = RunMastersDomain(config, results.permutations);
    }
    if (WantsDomain(options.domain, "party"))
    {
        results.party = RunPartyDomain(config, options.preset_filter, results.permutations);
    }
    if (WantsDomain(options.domain, "enemies"))
    {
        results.enemies = RunEnemiesDomain(config, results.permutations);
        results.low_level_upscale = RunLowLevelUpscaleDomain(
            config, results.enemy_walls, results.one_dmg_walls, results.overflow_count,
            results.low_level_upscale_pass, results.permutations);
        if (!results.low_level_upscale_pass)
        {
            results.all_guardrails_pass = false;
        }
    }
    if (WantsDomain(options.domain, "sweetspot"))
    {
        results.sweetspots = RunSweetSpotsDomain(
            config, options.preset_filter, results.phases, results.overflow_count,
            results.one_dmg_walls, results.dragon_ap_underflows, results.permutations);
        for (const auto& r : results.sweetspots)
        {
            if (!r.fairness_pass)
            {
                results.all_guardrails_pass = false;
            }
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    results.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return results;
}

} // namespace balance_sim
