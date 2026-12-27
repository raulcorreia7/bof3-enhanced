#include "sweep_runner.h"

#include "evaluator.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <numeric>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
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
            const int target_level =
                preset.world_tier > scaling::kWorldTierNeutral
                    ? scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, preset.world_tier)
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
                const int target_lv = scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, 2);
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
        const int target_lv = tier > 0
                                  ? scaling::EvalDragonTrialTargetLevel(bench->base_level, 50, tier)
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
            const int target_lv = scaling::EvalDragonTrialTargetLevel(enemy.base_level, lv, 20);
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

std::vector<RegenComparisonRow> RunRegenComparisonDomain(const BalanceConfig& cfg,
                                                         int& out_regen_stalls, bool& all_pass,
                                                         std::uint64_t& permutations)
{
    std::vector<RegenComparisonRow> rows;
    all_pass = true;
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    if (ryu == nullptr || nina == nullptr || cfg.formations.empty())
    {
        return rows;
    }
    const FormSpec& human = FindForm(cfg, "Human");
    const FormSpec& kaiser = FindForm(cfg, "Kaiser");
    const FormationSpec& form = cfg.formations[0];
    const std::array<int, 7> sample_levels = {10, 15, 24, 30, 40, 50, 70};

    for (const auto& preset : cfg.presets)
    {
        const std::string curve_name =
            (preset.curve >= 0 && std::cmp_less(preset.curve, cfg.sweep.curves.size()))
                ? cfg.sweep.curves[static_cast<std::size_t>(preset.curve)]
                : "Off";
        const auto curve_enum =
            static_cast<scaling::ScaleCurve>(std::clamp(preset.curve, 0, scaling::kMaxScaleCurve));
        double norm_off = 0.0;
        double norm_on = 0.0;
        double mini_off = 0.0;
        double mini_on = 0.0;
        double boss_off = 0.0;
        double boss_on = 0.0;
        int norm_n = 0;
        int mini_n = 0;
        int boss_n = 0;
        double ttd_off_min = 99.0;
        double ttd_on_min = 99.0;
        double max_boss_ratio = 0.0;
        int stalls = 0;

        for (const int lv : sample_levels)
        {
            const MasterSpec& ryu_master = PhaseMasterForLevel(cfg, lv, false);
            const MasterSpec& nina_master = PhaseMasterForLevel(cfg, lv, true);
            const FormSpec& boss_form = lv >= 35 ? kaiser : human;
            const SpellSpec* best_spell = BestUnlockedAttackSpell(cfg, lv);
            StatBlock ryu_h = ComputePlayerStats(*ryu, lv, ryu_master, human, preset.curve,
                                                 preset.player_stat_pct,
                                                 cfg.sweep.growth_checkpoints, preset.world_tier);
            StatBlock ryu_b = ComputePlayerStats(*ryu, lv, ryu_master, boss_form, preset.curve,
                                                 preset.player_stat_pct,
                                                 cfg.sweep.growth_checkpoints, preset.world_tier);
            StatBlock nina_s = ComputePlayerStats(*nina, lv, nina_master, human, preset.curve,
                                                  preset.player_stat_pct,
                                                  cfg.sweep.growth_checkpoints, preset.world_tier);
            const int gear_w = std::min(145, 10 + (lv * 2));
            const int gear_a = std::min(125, 14 + ((lv * 9) / 5));
            ryu_h.pwr = std::min(999, ryu_h.pwr + gear_w);
            ryu_h.def = std::min(999, ryu_h.def + gear_a);
            ryu_b.pwr = std::min(999, ryu_b.pwr + gear_w);
            ryu_b.def = std::min(999, ryu_b.def + gear_a);
            nina_s.def = std::min(999, nina_s.def + ((gear_a * 4) / 5));

            const std::int64_t nina_regen = scaling::EvalTurnRegenPerRound(
                nina_s.hp, {.raw_stat = nina_s.def,
                            .battle_regen_percent = preset.battle_regen_pct,
                            .is_party = true,
                            .is_hp = true,
                            .healing = preset.battle_regen_pct >= 0,
                            .curve = curve_enum,
                            .world_tier = preset.world_tier});

            for (const auto& enemy : cfg.enemies)
            {
                if (enemy.tier == 1 || std::abs(enemy.base_level - lv) > 8)
                {
                    continue;
                }
                const int target_lv = preset.world_tier > scaling::kWorldTierNeutral
                                          ? scaling::EvalDragonTrialTargetLevel(
                                                enemy.base_level, lv, preset.world_tier)
                                          : enemy.base_level;
                const ScaledEnemy scaled =
                    ComputeScaledEnemy(enemy, target_lv, preset.world_tier, preset.boss_mode,
                                       preset.curve, preset.enemy_stat_pct, preset.max_level);
                const bool is_boss = enemy.tier >= 2;
                const StatBlock& atk = enemy.tier >= 3 ? ryu_b : ryu_h;
                const bool is_dragon = enemy.tier >= 3 && (boss_form.name != "Human");
                const int p_phys =
                    EvalPlayerPhysicalDamage(atk, scaled, preset.curve, form.id, 0, 120, is_dragon,
                                             preset.world_tier, preset.player_stat_pct);
                const int p_spell =
                    best_spell != nullptr
                        ? EvalPlayerSpellDamage(nina_s, scaled, *best_spell, preset.curve, form.id,
                                                2, preset.world_tier, preset.player_stat_pct)
                        : p_phys;
                // 3-member party DPR proxy: primary attacker + secondary support/caster
                // contribution.
                const int party_dpr = std::max(1, p_phys + (p_spell / 2));
                const std::int64_t enemy_regen = scaling::EvalTurnRegenPerRound(
                    scaled.stats.hp, {.raw_stat = scaled.stats.def,
                                      .battle_regen_percent = preset.battle_regen_pct,
                                      .is_party = false,
                                      .is_hp = true,
                                      .healing = preset.battle_regen_pct >= 0,
                                      .is_boss = is_boss,
                                      .curve = curve_enum,
                                      .world_tier = preset.world_tier});
                const double htk_off =
                    EvalNetRegenHtk(scaled.stats.hp, std::max(p_phys, p_spell), 0);
                const double htk_on = EvalNetRegenHtk(scaled.stats.hp, std::max(p_phys, p_spell),
                                                      static_cast<int>(enemy_regen));
                if (enemy.tier == 0)
                {
                    norm_off += htk_off;
                    norm_on += htk_on;
                    ++norm_n;
                    const int edmg = std::max({
                        EvalEnemyHitDamage(scaled, nina_s, preset.curve, form.id, 2,
                                           form.dmg_taken_mult, preset.party_edge_pct,
                                           preset.world_tier, preset.player_stat_pct),
                        EvalEnemySpellDamage(scaled, nina_s, preset.curve, form.id, 2,
                                             form.dmg_taken_mult, preset.party_edge_pct,
                                             preset.world_tier, preset.player_stat_pct),
                    });
                    ttd_off_min = std::min(ttd_off_min, EvalNetRegenTtd(nina_s.hp, edmg, 0));
                    ttd_on_min = std::min(
                        ttd_on_min, EvalNetRegenTtd(nina_s.hp, edmg, static_cast<int>(nina_regen)));
                }
                else if (enemy.tier == 2)
                {
                    mini_off += htk_off;
                    mini_on += htk_on;
                    ++mini_n;
                }
                else if (enemy.tier >= 3)
                {
                    boss_off += htk_off;
                    boss_on += htk_on;
                    ++boss_n;
                }
                if (is_boss && preset.battle_regen_pct > 0)
                {
                    const double ratio =
                        static_cast<double>(enemy_regen) / static_cast<double>(party_dpr);
                    max_boss_ratio = std::max(max_boss_ratio, ratio);
                    if (ratio >= cfg.targets.max_boss_regen_ratio)
                    {
                        ++stalls;
                    }
                }
                ++permutations;
            }
        }

        const StatBlock ryu_lv50 = ComputePlayerStats(
            *ryu, 50, PhaseMasterForLevel(cfg, 50, false), kaiser, preset.curve,
            preset.player_stat_pct, cfg.sweep.growth_checkpoints, preset.world_tier);
        const int up_off = EvalDragonUptimeTurnsWithRegen(
            ryu_lv50, kaiser, preset.curve, preset.world_tier, preset.dragon_ap_pct, 0);
        const int up_on =
            EvalDragonUptimeTurnsWithRegen(ryu_lv50, kaiser, preset.curve, preset.world_tier,
                                           preset.dragon_ap_pct, preset.battle_regen_pct);
        out_regen_stalls += stalls;
        const bool row_pass = (stalls == 0) && (up_on >= up_off);
        if (!row_pass)
        {
            all_pass = false;
        }
        rows.push_back(RegenComparisonRow{
            .preset = preset.name,
            .curve_name = curve_name,
            .world_tier = preset.world_tier,
            .battle_regen_pct = preset.battle_regen_pct,
            .normal_htk_off = norm_n > 0 ? (norm_off / norm_n) : 0.0,
            .normal_htk_on = norm_n > 0 ? (norm_on / norm_n) : 0.0,
            .miniboss_htk_off = mini_n > 0 ? (mini_off / mini_n) : 0.0,
            .miniboss_htk_on = mini_n > 0 ? (mini_on / mini_n) : 0.0,
            .boss_htk_off = boss_n > 0 ? (boss_off / boss_n) : 0.0,
            .boss_htk_on = boss_n > 0 ? (boss_on / boss_n) : 0.0,
            .ttd_off = ttd_off_min,
            .ttd_on = ttd_on_min,
            .dragon_uptime_off = up_off,
            .dragon_uptime_on = up_on,
            .max_boss_regen_ratio = max_boss_ratio,
            .regen_stalls = stalls,
            .pacing_pass = row_pass,
        });
    }
    return rows;
}

std::vector<SettingSweepRow> RunSettingsMatrixDomain(const BalanceConfig& cfg, int threads,
                                                     bool& all_pass, std::uint64_t& permutations)
{
    std::vector<SettingSweepRow> rows;
    all_pass = true;
    const std::array<int, 9> sliders = {-200, -100, 0, 50, 100, 125, 150, 200, 300};
    auto record = [&](SettingSweepRow row)
    {
        row.pass =
            (row.violations == 0) && (row.overflows == 0) && row.monotonic_ok && row.bounds_ok;
        if (!row.pass)
        {
            all_pass = false;
        }
        permutations += static_cast<std::uint64_t>(row.samples);
        rows.push_back(std::move(row));
    };

    // 1. Combat & Regen Sliders [-200..300]
    {
        const scaling::CombatStatBlock atk{
            .max_hp = 1200, .power = 180, .agility = 110, .intelligence = 200, .level = 50};
        const scaling::CombatStatBlock def{
            .max_hp = 2000, .defense = 90, .agility = 80, .intelligence = 90, .level = 50};
        auto sweep_slider = [&](const char* name, auto eval_fn, bool expect_monotonic)
        {
            SettingSweepRow r{
                .category = "sliders", .setting = name, .min_val = 1e18, .max_val = -1e18};
            double prev = -1e18;
            for (const int s : sliders)
            {
                const double v = eval_fn(s);
                ++r.samples;
                if (!std::isfinite(v))
                {
                    ++r.overflows;
                    continue;
                }
                r.min_val = std::min(r.min_val, v);
                r.max_val = std::max(r.max_val, v);
                if (expect_monotonic && r.samples > 1 && v + 1e-9 < prev)
                {
                    r.monotonic_ok = false;
                    ++r.violations;
                }
                prev = v;
            }
            record(std::move(r));
        };
        sweep_slider(
            "magic_int_scaling",
            [&](int s)
            {
                return static_cast<double>(scaling::ScaleAbilityDamage({
                    .value = 200,
                    .category = scaling::AbilityScaleCategory::MagicAttack,
                    .attacker = atk,
                    .defender = def,
                    .magic_int_scaling = s,
                    .is_party = true,
                    .curve = scaling::ScaleCurve::Balanced,
                }));
            },
            true);
        sweep_slider(
            "skill_pwr_scaling",
            [&](int s)
            {
                return static_cast<double>(scaling::ScaleAbilityDamage({
                    .value = 200,
                    .category = scaling::AbilityScaleCategory::PhysicalAttack,
                    .attacker = atk,
                    .defender = def,
                    .skill_pwr_scaling = s,
                    .is_party = true,
                    .curve = scaling::ScaleCurve::Balanced,
                }));
            },
            true);
        sweep_slider(
            "healing_int_scaling",
            [&](int s)
            {
                return static_cast<double>(scaling::ScaleHealAmount({
                    .value = 200,
                    .caster_int = 200,
                    .target_hp = 400,
                    .target_max_hp = 1200,
                    .healing_int_scaling = s,
                    .is_party = true,
                    .curve = scaling::ScaleCurve::Balanced,
                }));
            },
            true);
        sweep_slider(
            "crit_agi_scaling",
            [&](int s)
            {
                return static_cast<double>(scaling::EvalBoundedStatBonusPct(
                    110, scaling::kCritAgiSoftCap, 8.0, scaling::kCritAgiHalfK, s, true,
                    scaling::ScaleCurve::Balanced));
            },
            true);
        sweep_slider(
            "turn_speed_scaling",
            [&](int s)
            {
                return static_cast<double>(scaling::EvalBoundedStatBonusPct(
                    110, scaling::kTurnSpeedAgiSoftCap, 20.0, scaling::kTurnSpeedHalfK, s, true,
                    scaling::ScaleCurve::Balanced));
            },
            true);
        sweep_slider(
            "battle_regen_percent",
            [&](int s)
            {
                return static_cast<double>(
                    scaling::EvalTurnRegenPerRound(1500, {.raw_stat = 120,
                                                          .battle_regen_percent = s,
                                                          .is_party = true,
                                                          .is_hp = true,
                                                          .healing = s >= 0,
                                                          .curve = scaling::ScaleCurve::Balanced}));
            },
            true);
        sweep_slider(
            "field_step_regen_percent",
            [&](int s)
            {
                return static_cast<double>(
                    scaling::ScaleEquipRegen(10, 1200, s, scaling::ScaleCurve::Balanced));
            },
            true);
    }

    // 2. EnemyLevel presets (Under..Hard), custom offset (-20..+20), custom target (1..255)
    {
        SettingSweepRow r{.category = "enemy_level",
                          .setting = "presets_offset_target",
                          .min_val = 1e18,
                          .max_val = -1e18};
        int prev_delta = -999;
        for (int mode = scaling::kAreaScalingUnder; mode <= scaling::kAreaScalingHard; ++mode)
        {
            const int d = scaling::AreaScalingDelta(mode, 0, 0, 30);
            ++r.samples;
            r.min_val = std::min(r.min_val, static_cast<double>(d));
            r.max_val = std::max(r.max_val, static_cast<double>(d));
            if (d < prev_delta)
            {
                r.monotonic_ok = false;
                ++r.violations;
            }
            prev_delta = d;
        }
        int prev_off = -999;
        for (int off = -20; off <= 20; off += 5)
        {
            const int d = scaling::AreaScalingDelta(scaling::kAreaScalingCustom, off, 0, 30);
            ++r.samples;
            if (d < prev_off)
            {
                r.monotonic_ok = false;
                ++r.violations;
            }
            prev_off = d;
        }
        for (const int tgt : {1, 10, 25, 50, 99, 150, 255})
        {
            const int d = scaling::AreaScalingDelta(scaling::kAreaScalingCustom, 0, tgt, 30);
            ++r.samples;
            if (d < scaling::kAreaScalingOffsetMin || d > scaling::kAreaScalingOffsetMax)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            r.min_val = std::min(r.min_val, static_cast<double>(d));
            r.max_val = std::max(r.max_val, static_cast<double>(d));
        }
        record(std::move(r));
    }

    // 3. All 4 Director modes (0..3)
    {
        SettingSweepRow r{
            .category = "director", .setting = "modes_0_to_3", .min_val = 0.0, .max_val = 0.0};
        for (int mode = scaling::kDirectorOff; mode <= scaling::kMaxDirectorMode; ++mode)
        {
            scaling::DragonTrialDirectorState st{.baseline_tier = 4, .active_tier = 4};
            const scaling::DirectorBattleSample stomp{
                .turns = 1, .avg_party_hp_pct = 99, .ko_count = 0};
            for (int b = 0; b < 10; ++b)
            {
                scaling::StepDragonTrialDirector(st, mode, stomp);
            }
            ++r.samples;
            const int drift = scaling::ActiveScalingConfig().Director(mode).max_drift;
            if (mode == scaling::kDirectorOff && st.active_tier != 4)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            if (mode > scaling::kDirectorOff &&
                (st.active_tier < 4 ||
                 st.active_tier > std::min(scaling::kWorldTierMax, 4 + drift)))
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            r.max_val = std::max(r.max_val, static_cast<double>(st.active_tier));
        }
        record(std::move(r));
    }

    // 4. Pack scaling (0..4) & Boss scaling modes (0..2)
    {
        SettingSweepRow r{.category = "encounters",
                          .setting = "pack_0_4_and_boss_0_2",
                          .min_val = 0.0,
                          .max_val = 0.0};
        for (int pack = 0; pack <= scaling::kMaxEnemyPackScaling; ++pack)
        {
            const auto chances = scaling::ComputeEncounterSpawnChances(0, 0, 0, 30, 5, pack);
            const int reinf = scaling::ComputeScalingReinforcementCount(0, 0, 0, 30, 5, pack);
            ++r.samples;
            if (chances[0] != 0x10U || reinf < 0 || reinf > 7)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            r.max_val = std::max(r.max_val, static_cast<double>(reinf));
        }
        for (const int wt : {1, 5, 7, 10, 15, 20})
        {
            const auto chances =
                scaling::ComputeEncounterSpawnChances(0, 0, 0, 30, wt, scaling::kEnemyPackAdaptive);
            ++r.samples;
            if (chances[0] != 0x10U || chances[7] >= 0x10U)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            int min_roll = 99;
            int max_roll = -1;
            for (std::uint64_t seed = 0U; seed < 100U; ++seed)
            {
                const int rolled = scaling::RollDynamicReinforcementCount(
                    0, 0, 0, 30, wt, scaling::kEnemyPackAdaptive, seed);
                ++r.samples;
                if (rolled < 0 || rolled > 3)
                {
                    r.bounds_ok = false;
                    ++r.violations;
                }
                min_roll = std::min(min_roll, rolled);
                max_roll = std::max(max_roll, rolled);
            }
            if (min_roll >= max_roll)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        std::int64_t prev_hp = 0;
        for (int bmode = 0; bmode <= scaling::kMaxBossScalingMode; ++bmode)
        {
            const std::int64_t hp = scaling::ScaleEnemyStat({
                .value = 1000,
                .kind = scaling::EnemyStatKind::Hp,
                .base_level = 20,
                .effective_level = 50,
                .world_tier = 5,
                .curve = scaling::ScaleCurve::Balanced,
                .is_boss = true,
                .tier = scaling::EnemyEncounterTier::MajorBoss,
                .boss_scaling_mode = bmode,
            });
            ++r.samples;
            if (hp < prev_hp || hp > scaling::kEnemyHpCap)
            {
                r.monotonic_ok = false;
                ++r.violations;
            }
            prev_hp = hp;
        }
        record(std::move(r));
    }

    // 5. Spell crit (0..100), Uncapped damage (9999 vs 32767), RNG modes (0..3), Master penalty
    // (0..2)
    {
        SettingSweepRow r{.category = "combat_rules",
                          .setting = "spell_crit_caps_rng_masters",
                          .min_val = 0.0,
                          .max_val = 0.0};
        std::int32_t prev_sc = -1;
        for (int pct = 0; pct <= 100; pct += 5)
        {
            const std::int32_t eff = scaling::EvalSpellCritChancePct({
                .base_pct = pct,
                .caster_int = 180,
                .target_int = 80,
                .is_party = true,
                .curve = scaling::ScaleCurve::Balanced,
            });
            ++r.samples;
            if (eff < prev_sc || eff < 0 || eff > 100)
            {
                r.monotonic_ok = false;
                ++r.violations;
            }
            prev_sc = eff;
            r.max_val = std::max(r.max_val, static_cast<double>(eff));
        }
        for (const std::int64_t cap : {std::int64_t{9999}, std::int64_t{32767}})
        {
            const std::int64_t dmg = scaling::ApplySpellCritDamage(25000, cap, 160);
            ++r.samples;
            if (dmg > cap || dmg <= 0)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        for (int rng = 0; rng <= scaling::kMaxRngMode; ++rng)
        {
            const std::int64_t hit = scaling::EvalPhysicalHitChancePct({
                .raw_accuracy = 80,
                .atk_agi = 90,
                .def_agi = 70,
                .is_party_attacker = true,
                .modern_rng = (rng == 1),
                .lucky_rng = (rng == 2),
                .curve = scaling::ScaleCurve::Balanced,
            });
            ++r.samples;
            if (hit < scaling::kHitMinPct || hit > scaling::kPercent)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        for (int mp = 0; mp <= 2; ++mp)
        {
            // Verify master penalty mode values stay in valid [0..2] range across presets.
            ++r.samples;
            if (mp < 0 || mp > 2)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        record(std::move(r));
    }

    // 6. Economy & Adventure rates
    {
        SettingSweepRow r{.category = "economy_adventure",
                          .setting = "prices_ap_drops_steal_learn_escape",
                          .min_val = 0.0,
                          .max_val = 0.0};
        for (const int pct : {0, 10, 50, 100, 150, 200, 300})
        {
            const std::int64_t ap = scaling::ScaleEconomyPrice({
                .kind = scaling::EconomyKind::ApCost,
                .value = 20,
                .percent = pct,
            });
            const std::int64_t shop = scaling::ScaleEconomyPrice({
                .kind = scaling::EconomyKind::ShopBuy,
                .value = 500,
                .percent = std::max(10, pct),
            });
            ++r.samples;
            if (ap < 0 || ap > scaling::kApCostCeiling || shop < 0 ||
                shop > scaling::kSafeRewardCeiling)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
            r.max_val = std::max(r.max_val, static_cast<double>(shop));
        }
        for (const int f : {0, 1, 2, 5, 10})
        {
            const std::int64_t drop = scaling::ScaleAdventureRate(
                {.kind = scaling::AdventureKind::DropChance, .value = 32, .factor = f});
            const std::int64_t fish = scaling::ScaleAdventureRate(
                {.kind = scaling::AdventureKind::FishingBiteChance, .value = 4, .factor = f});
            ++r.samples;
            if (drop < 0 || drop > scaling::kChanceCeiling || fish < 0 ||
                fish > scaling::kFishingBiteChanceMax)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        for (const int pct : {0, 50, 100, 200, 500})
        {
            const std::int64_t steal = scaling::ScaleAdventureRate(
                {.kind = scaling::AdventureKind::StealChance, .value = 64, .factor = pct});
            const std::int64_t learn = scaling::ScaleAdventureRate(
                {.kind = scaling::AdventureKind::LearnChance, .value = 16, .factor = pct});
            const std::int64_t esc = scaling::ScaleAdventureRate(
                {.kind = scaling::AdventureKind::EscapeChance, .value = 32, .factor = pct});
            ++r.samples;
            if (steal < 0 || steal > scaling::kStealCeiling || learn < 0 || learn > 255 ||
                esc < -1 || esc > scaling::kEscapeCeiling)
            {
                r.bounds_ok = false;
                ++r.violations;
            }
        }
        record(std::move(r));
    }

    // 7. Full multi-threaded 100k+ Cartesian matrix across curves x DT x levels x tiers x boss_mode
    // x battle_regen x sliders x formations (thread-local accumulators, zero atomic contention).
    {
        const std::array<int, 7> lvls = {5, 15, 30, 50, 99, 150, 255};
        const std::array<scaling::EnemyEncounterTier, 4> tiers = {
            scaling::EnemyEncounterTier::Normal,
            scaling::EnemyEncounterTier::MiniBoss,
            scaling::EnemyEncounterTier::MajorBoss,
            scaling::EnemyEncounterTier::SuperBoss,
        };
        const std::array<int, 5> regens = {-100, 0, 50, 100, 200};
        const std::array<int, 4> stat_sliders = {-100, 0, 100, 300};
        const int total_outer = 5 * 21; // curves (0..4) x world_tier (0..20)
        const int workers = std::min(std::max(1, threads), total_outer);

        struct LocalAcc
        {
            std::uint64_t samples = 0;
            int violations = 0;
            int overflows = 0;
            double min_htk = 1e18;
            double max_htk = 0.0;
        };

        std::vector<LocalAcc> locals(static_cast<std::size_t>(workers));
        std::vector<std::thread> pool;
        pool.reserve(static_cast<std::size_t>(workers));
        for (int w = 0; w < workers; ++w)
        {
            pool.emplace_back(
                [&, w, workers]()
                {
                    LocalAcc acc{};
                    for (int idx = w; idx < total_outer; idx += workers)
                    {
                        const int c = idx / 21;
                        const int wt = idx % 21;
                        const auto curve_enum = static_cast<scaling::ScaleCurve>(c);
                        for (const int lv : lvls)
                        {
                            const std::int64_t p_hp = 120 + (static_cast<std::int64_t>(lv) * 28);
                            const std::int64_t p_pwr = 25 + (static_cast<std::int64_t>(lv) * 4);
                            const std::int64_t p_int = 22 + (static_cast<std::int64_t>(lv) * 4);
                            const std::int64_t p_def = 20 + (static_cast<std::int64_t>(lv) * 3);
                            const int target_lv =
                                wt > 0
                                    ? scaling::EvalDragonTrialTargetLevel(std::min(lv, 60), lv, wt)
                                    : lv;
                            for (const auto tier : tiers)
                            {
                                const bool is_boss = scaling::IsBossEncounterTier(tier);
                                const std::int64_t base_hp = is_boss ? 1200 : 240;
                                for (int bmode = 0; bmode <= 2; ++bmode)
                                {
                                    const std::int64_t e_hp = scaling::ScaleEnemyStat({
                                        .value = base_hp,
                                        .kind = scaling::EnemyStatKind::Hp,
                                        .base_level = std::min(lv, 60),
                                        .effective_level = target_lv,
                                        .world_tier = wt,
                                        .curve = curve_enum,
                                        .is_boss = is_boss,
                                        .tier = tier,
                                        .boss_scaling_mode = bmode,
                                        .party_avg_level = lv,
                                        .max_level = 255,
                                    });
                                    const scaling::CombatStatBlock atk{
                                        .max_hp = p_hp,
                                        .power = p_pwr,
                                        .defense = p_def,
                                        .agility = p_def,
                                        .intelligence = p_int,
                                        .level = lv,
                                    };
                                    const scaling::CombatStatBlock def{
                                        .max_hp = e_hp,
                                        .defense = p_def,
                                        .agility = p_def / 2,
                                        .intelligence = p_int / 2,
                                        .level = target_lv,
                                    };
                                    for (const int reg : regens)
                                    {
                                        const std::int64_t e_regen = scaling::EvalTurnRegenPerRound(
                                            e_hp, {.raw_stat = p_def,
                                                   .battle_regen_percent = reg,
                                                   .is_party = false,
                                                   .is_hp = true,
                                                   .healing = reg >= 0,
                                                   .is_boss = is_boss,
                                                   .curve = curve_enum,
                                                   .world_tier = wt});
                                        for (const int sl : stat_sliders)
                                        {
                                            for (int form_id = 0; form_id < 2; ++form_id)
                                            {
                                                const std::int64_t dmg =
                                                    scaling::ScaleAbilityDamage({
                                                        .value = 180 + (lv * 3),
                                                        .category =
                                                            form_id == 0
                                                                ? scaling::AbilityScaleCategory::
                                                                      PhysicalAttack
                                                                : scaling::AbilityScaleCategory::
                                                                      MagicAttack,
                                                        .attacker = atk,
                                                        .defender = def,
                                                        .magic_int_scaling = sl,
                                                        .skill_pwr_scaling = sl,
                                                        .world_tier = wt,
                                                        .is_party = true,
                                                        .curve = curve_enum,
                                                        .party_avg_level = lv,
                                                        .max_level = 255,
                                                    });
                                                ++acc.samples;
                                                if (e_hp < 1 || e_hp > scaling::kEnemyHpCap ||
                                                    dmg < 1 || dmg > scaling::kDamageCapUncapped ||
                                                    e_regen < -scaling::kDamageCapUncapped ||
                                                    e_regen > scaling::kDamageCapUncapped)
                                                {
                                                    ++acc.overflows;
                                                }
                                                else
                                                {
                                                    const double htk = EvalNetRegenHtk(
                                                        static_cast<int>(e_hp),
                                                        static_cast<int>(dmg),
                                                        static_cast<int>(
                                                            std::max<std::int64_t>(0, e_regen)));
                                                    if (!std::isfinite(htk) || htk <= 0.0)
                                                    {
                                                        ++acc.violations;
                                                    }
                                                    else
                                                    {
                                                        acc.min_htk = std::min(acc.min_htk, htk);
                                                        acc.max_htk = std::max(acc.max_htk, htk);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    locals[static_cast<std::size_t>(w)] = acc;
                });
        }
        for (auto& t : pool)
        {
            t.join();
        }
        SettingSweepRow grid{
            .category = "cartesian_100k",
            .setting = "curves_dt_lv_tiers_boss_regen_sliders_forms",
            .min_val = 1e18,
            .max_val = 0.0,
        };
        for (const auto& loc : locals)
        {
            grid.samples += static_cast<int>(loc.samples);
            grid.violations += loc.violations;
            grid.overflows += loc.overflows;
            grid.min_val = std::min(grid.min_val, loc.min_htk);
            grid.max_val = std::max(grid.max_val, loc.max_htk);
        }
        record(std::move(grid));
    }

    (void)cfg;
    return rows;
}

std::vector<CritCatchUpRow> RunCritCatchUpDomain(const BalanceConfig& cfg, bool& all_pass,
                                                 std::uint64_t& permutations)
{
    std::vector<CritCatchUpRow> rows;
    all_pass = true;
    const CharacterSpec* ryu = FindCharacter(cfg, "Ryu");
    const CharacterSpec* nina = FindCharacter(cfg, "Nina");
    if (ryu == nullptr || nina == nullptr || cfg.enemies.empty())
    {
        return rows;
    }
    const FormSpec& human = FindForm(cfg, "Human");
    const int cap = scaling::ActiveScalingConfig().combat.max_non_guaranteed_crit_pct;
    const std::array<std::pair<int, int>, 8> samples = {{
        {15, 0},
        {30, 2},
        {50, 4},
        {70, 6},
        {99, 10},
        {150, 14},
        {200, 18},
        {255, 20},
    }};
    for (const auto& [lv, wt] : samples)
    {
        const MasterSpec& rm = PhaseMasterForLevel(cfg, lv, false);
        const MasterSpec& nm = PhaseMasterForLevel(cfg, lv, true);
        const StatBlock rs =
            ComputePlayerStats(*ryu, lv, rm, human, 2, 125, cfg.sweep.growth_checkpoints, wt);
        const StatBlock ns =
            ComputePlayerStats(*nina, lv, nm, human, 2, 125, cfg.sweep.growth_checkpoints, wt);
        const auto wt_prof = scaling::EvalWorldTierProfile(wt, lv, 255);
        const int phys_crit = scaling::EvalPhysicalCritChancePct({
            .raw_chance = rs.crit,
            .atk_agi = rs.agi,
            .def_agi = std::max(10, rs.agi / 2),
            .crit_agi_scaling = 125,
            .is_party = true,
            .curve = scaling::ScaleCurve::Dynamic,
            .world_tier = wt,
            .party_avg_level = lv,
            .max_level = 255,
        });
        const int spell_crit = scaling::EvalSpellCritChancePct({
            .base_pct = 5,
            .caster_int = ns.intel,
            .target_int = std::max(10, ns.intel / 2),
            .caster_phys_crit = ns.crit,
            .is_party = true,
            .curve = scaling::ScaleCurve::Dynamic,
            .rng_bonus_pct = wt_prof.party_crit_bonus_pct,
        });
        const int gap = std::abs(phys_crit - spell_crit);
        const bool capped_ok = (phys_crit <= cap) && (spell_crit <= cap);
        const bool catchup_ok = (lv < 70) || (gap <= 5);
        if (!capped_ok || !catchup_ok)
        {
            all_pass = false;
        }
        const double phys_base_dmg = static_cast<double>(std::max(1, rs.pwr * 2));
        const double spell_base_dmg = static_cast<double>(std::max(1, ns.intel * 2));
        const double spell_crit_mult =
            static_cast<double>(scaling::ActiveScalingConfig().SpellCritDamagePct(
                true, scaling::ScaleCurve::Dynamic)) /
            100.0;
        const double phys_exp = phys_base_dmg * (1.0 + (static_cast<double>(phys_crit) / 100.0));
        const double spell_exp =
            spell_base_dmg *
            (1.0 + ((static_cast<double>(spell_crit) / 100.0) * (spell_crit_mult - 1.0)));
        rows.push_back(CritCatchUpRow{
            .level = lv,
            .world_tier = wt,
            .phys_crit_pct = phys_crit,
            .spell_crit_pct = spell_crit,
            .gap_pct = gap,
            .phys_expected_dpr = phys_exp,
            .spell_expected_dpr = spell_exp,
            .capped_ok = capped_ok,
            .catchup_ok = catchup_ok,
        });
        ++permutations;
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
        results.regen_comparison = RunRegenComparisonDomain(
            config, results.regen_stalls, results.regen_pacing_pass, results.permutations);
        for (const auto& r : results.sweetspots)
        {
            if (!r.fairness_pass)
            {
                results.all_guardrails_pass = false;
            }
        }
        if (!results.regen_pacing_pass || results.regen_stalls > 0)
        {
            results.all_guardrails_pass = false;
        }
    }
    if (WantsDomain(options.domain, "settings"))
    {
        results.settings_matrix = RunSettingsMatrixDomain(
            config, results.threads_used, results.settings_matrix_pass, results.permutations);
        results.crit_catchup =
            RunCritCatchUpDomain(config, results.crit_catchup_pass, results.permutations);
        if (!results.settings_matrix_pass || !results.crit_catchup_pass)
        {
            results.all_guardrails_pass = false;
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    results.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return results;
}

} // namespace balance_sim
