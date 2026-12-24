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

struct MetricsAccum
{
    double htk_sum = 0.0;
    double ttd_min = 999.0;
    double heal_pct_sum = 0.0;
    int count = 0;
    int walls = 0;
    int overflows = 0;
    std::vector<double> damages;
};

MetricsAccum EvaluatePresetSlice(const BalanceConfig& cfg, const PresetSpec& preset,
                                 const std::vector<int>& levels, int formation_id)
{
    MetricsAccum acc;
    const FormSpec& human = FindForm(cfg, "Human");
    const MasterSpec& none = FindMaster(cfg, "None");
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
        const StatBlock ryu_s =
            ComputePlayerStats(*ryu, lv, none, human, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints);
        const StatBlock nina_s =
            ComputePlayerStats(*nina, lv, none, human, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints);
        const int heal = EvalHealAmount(nina_s, 90, preset.curve, form.id, 2);
        const double heal_pct =
            100.0 * static_cast<double>(heal) / static_cast<double>(std::max(1, nina_s.hp));
        for (const auto& enemy : cfg.enemies)
        {
            if (enemy.tier == 1)
            {
                continue;
            }
            if (preset.boss_mode == 0 && enemy.base_level > lv + 8)
            {
                continue;
            }
            const ScaledEnemy scaled =
                ComputeScaledEnemy(enemy, lv, preset.world_tier, preset.boss_mode, preset.curve,
                                   preset.enemy_stat_pct, preset.max_level);
            const int dmg =
                EvalPlayerPhysicalDamage(ryu_s, scaled, preset.curve, form.id, 0, 120, false);
            const int edmg = EvalEnemyHitDamage(scaled, nina_s, preset.curve, form.id, 2,
                                                form.dmg_taken_mult, preset.party_edge_pct);
            acc.damages.push_back(static_cast<double>(dmg));
            acc.htk_sum +=
                static_cast<double>(scaled.stats.hp) / static_cast<double>(std::max(1, dmg));
            acc.ttd_min = std::min(acc.ttd_min, static_cast<double>(nina_s.hp) /
                                                    static_cast<double>(std::max(1, edmg)));
            acc.heal_pct_sum += heal_pct;
            acc.walls += (dmg <= 1 && enemy.base.hp > 50) ? 1 : 0;
            acc.overflows += (scaled.stats.hp > runtime::detail::kEnemyHpSentinel) ? 1 : 0;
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
    for (const int tier : cfg.sweep.dragon_trials)
    {
        double best_score = -1.0;
        DragonTierRow best_row;
        const auto wt = runtime::detail::EvalWorldTierProfile(tier, 50, 255);
        for (int c = 0; c < static_cast<int>(cfg.sweep.curves.size()); ++c)
        {
            PresetSpec p;
            p.curve = c;
            p.world_tier = tier;
            p.boss_mode = 2;
            p.max_level = 255;
            const auto acc = EvaluatePresetSlice(cfg, p, {50}, 0);
            const double denom = static_cast<double>(std::max(1, acc.count));
            const double htk = acc.htk_sum / denom;
            const double heal_pct = acc.heal_pct_sum / denom;
            const double score =
                EvalSweetSpotScore(htk, cfg.targets.target_htk_boss, acc.ttd_min,
                                   cfg.targets.hardcore_min_ttd, heal_pct, 10.0, cfg.targets);
            if (score > best_score)
            {
                best_score = score;
                best_row = DragonTierRow{
                    .world_tier = tier,
                    .best_curve = cfg.sweep.curves[static_cast<std::size_t>(c)],
                    .sweet_spot_score = score,
                    .mean_htk = htk,
                    .squishy_ttd = acc.ttd_min,
                    .mean_heal_pct = heal_pct,
                    .reward_mult = wt.exp_mult,
                    .pack_delta = wt.pack_delta,
                    .kaiser_uptime_turns = EvalDragonUptimeTurns(ryu50, kaiser, c),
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
                const ScaledEnemy scaled = ComputeScaledEnemy(enemy, lv, 0, 2, 1, 125, 255);
                const int dmg = EvalPlayerSpellDamage(caster, scaled, sp, 1, 4, 2);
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
            .hit_cap = (e99.stats.hp == runtime::detail::kEnemyHpCap),
        });
        permutations += 2;
    }
    return rows;
}

std::vector<SweetSpotRow> RunSweetSpotsDomain(const BalanceConfig& cfg,
                                              const std::string& preset_filter, int& overflows,
                                              int& walls, int& dragon_underflows,
                                              std::uint64_t& permutations)
{
    std::vector<SweetSpotRow> rows;
    const FormSpec& kaiser = FindForm(cfg, "Kaiser");
    const MasterSpec& none = FindMaster(cfg, "None");
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    double classic_htk = 1.0;

    for (const auto& preset : cfg.presets)
    {
        if (!preset_filter.empty() && preset.name != preset_filter && preset.name != "Classic")
        {
            continue;
        }
        const auto acc = EvaluatePresetSlice(cfg, preset, cfg.sweep.levels, 0);
        const double denom = static_cast<double>(std::max(1, acc.count));
        const double htk = acc.htk_sum / denom;
        const double heal = acc.heal_pct_sum / denom;
        if (preset.name == "Classic" && htk > 0.0)
        {
            classic_htk = htk;
        }
        const double edge_pct = 100.0 * ((classic_htk / std::max(0.01, htk)) - 1.0);
        const StatBlock ryu50 =
            ComputePlayerStats(*ryu, 50, none, kaiser, preset.curve, preset.player_stat_pct,
                               cfg.sweep.growth_checkpoints);
        const int uptime = EvalDragonUptimeTurns(ryu50, kaiser, preset.curve);
        const double min_ttd =
            (preset.name == "Modern") ? cfg.targets.modern_min_ttd : cfg.targets.hardcore_min_ttd;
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
        rows.push_back(SweetSpotRow{
            .preset = preset.name,
            .curve = preset.curve,
            .curve_name = cname,
            .world_tier = preset.world_tier,
            .mean_htk = htk,
            .squishy_ttd = acc.ttd_min,
            .mean_heal_pct = heal,
            .edge_vs_classic_pct = edge_pct,
            .sweet_spot_score = EvalSweetSpotScore(htk, cfg.targets.target_htk_boss, acc.ttd_min,
                                                   min_ttd, heal, edge_pct, cfg.targets),
            .dragon_uptime_turns = uptime,
            .fairness_pass = pass,
        });
        permutations += static_cast<std::uint64_t>(acc.count);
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
    }
    if (WantsDomain(options.domain, "sweetspot"))
    {
        results.sweetspots = RunSweetSpotsDomain(
            config, options.preset_filter, results.overflow_count, results.one_dmg_walls,
            results.dragon_ap_underflows, results.permutations);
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
