#include "config_loader.h"
#include "evaluator.h"
#include "model.h"
#include "report_writer.h"
#include "sweep_runner.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#ifndef BALANCE_SIM_CONFIG
  #define BALANCE_SIM_CONFIG "tools/balance_sim/config.toml"
#endif

namespace
{

void PrintUsage()
{
    std::cout
        << "Usage: balance-sim [options]\n"
        << "  --config <path>      TOML config path (default: tools/balance_sim/config.toml)\n"
        << "  --out <dir>          Output directory (default: build/balance-sim)\n"
        << "  --threads <n>        Worker threads (default: hardware_concurrency)\n"
        << "  --preset <name>      Filter preset rows\n"
        << "  --domain <name>      all|curves|dragons|spells|masters|party|enemies|sweetspot\n"
        << "  --format <list>      Comma-separated: json,csv,md\n"
        << "  --compare <a,b>      Include preset comparison section\n"
        << "  --self-test          Run built-in config, invariant, and #214 parity checks\n"
        << "  --quiet              Suppress summary output\n"
        << "  --help               Show this help\n";
}

bool RequireCheck(bool ok, const char* msg)
{
    if (!ok)
    {
        std::cerr << "balance-sim --self-test: FAILED: " << msg << '\n';
    }
    return ok;
}

bool CheckNonCompoundingInvariants()
{
    namespace rd = runtime::detail;
    bool ok = RequireCheck(rd::kCritAgiMaxBonusPct == 8.0, "lowered kCritAgiMaxBonusPct == 8.0");
    ok = ok && RequireCheck(rd::kSpellCritDefaultModern == 5, "lowered kSpellCritDefaultModern");
    ok = ok && RequireCheck(rd::kPartyEdgeHardCapPct == 15, "kPartyEdgeHardCapPct == 15");

    balance_sim::EnemySpec boss;
    boss.name = "SentinelTest";
    boss.tier = 4;
    boss.base_level = 40;
    boss.base.hp = rd::kEnemyHpSentinel;
    boss.base.ap = rd::kEnemyApSentinel;
    boss.base.pwr = 160;
    boss.base.def = 70;
    const balance_sim::ScaledEnemy scaled =
        balance_sim::ComputeScaledEnemy(boss, 99, 8, 2, 1, 125, 255);
    ok = ok && RequireCheck(scaled.stats.hp == rd::kEnemyHpSentinel, "HP sentinel preserved");
    ok = ok && RequireCheck(scaled.stats.ap == rd::kEnemyApSentinel, "AP sentinel preserved");

    balance_sim::StatBlock def_stats{};
    def_stats.def = 20;
    const int edge_neg = balance_sim::EvalEnemyHitDamage(scaled, def_stats, 1, 0, 2, 1.0, -25);
    const int edge_zero = balance_sim::EvalEnemyHitDamage(scaled, def_stats, 1, 0, 2, 1.0, 0);
    const int edge_cap = balance_sim::EvalEnemyHitDamage(scaled, def_stats, 1, 0, 2, 1.0, 15);
    const int edge_over = balance_sim::EvalEnemyHitDamage(scaled, def_stats, 1, 0, 2, 1.0, 50);
    ok = ok && RequireCheck(edge_neg == edge_zero, "negative party edge ignored");
    ok = ok && RequireCheck(edge_cap == edge_over, "party edge capped at 15%");
    ok = ok && RequireCheck(edge_cap < edge_zero, "party edge reduces enemy damage");

    balance_sim::StatBlock atk_stats{};
    atk_stats.pwr = 300;
    const int phys = balance_sim::EvalPlayerPhysicalDamage(atk_stats, scaled, 4, 0, 0, 100, false);
    const double base_raw = std::max(1.0, 300.0 - (static_cast<double>(scaled.stats.def) * 0.5));
    const double bonus =
        static_cast<double>(rd::EvalBoundedStatBonusPct(
            300, 99, rd::GetScaleCurveProfile(rd::ScaleCurve::Overdrive).skill_cap_pct,
            rd::kSkillPwrHalfK, 125, true, rd::ScaleCurve::Overdrive, false)) /
        100.0;
    const double opp = static_cast<double>(rd::EvalOpposedFactorPct(300, scaled.stats.def, 125,
                                                                    rd::ScaleCurve::Overdrive)) /
                       100.0;
    const double form =
        static_cast<double>(rd::EvalFormationCurveBonusPct(
            0, 0, true, rd::FormationBonusKind::Offense, rd::ScaleCurve::Overdrive)) /
        100.0;
    const double compounded = base_raw * bonus * opp * form;
    ok = ok && RequireCheck(static_cast<double>(phys) <= compounded + 1.0,
                            "additive physical damage does not compound above product");

    // AI Director closed-loop check: stomps increment active_tier & enemy target level,
    // struggles/wipes decrement them, and EvalDragonTrialTargetLevel is strictly monotonic.
    for (int lv : {5, 25, 50, 99, 200})
    {
        int prev_target = rd::EvalDragonTrialTargetLevel(lv, lv, 0);
        for (int t = 1; t <= rd::kWorldTierMax; ++t)
        {
            const int cur_target = rd::EvalDragonTrialTargetLevel(lv, lv, t);
            ok = ok && RequireCheck(cur_target > prev_target || cur_target == rd::kEnemyLevelCap,
                                    "EvalDragonTrialTargetLevel strictly monotonic across tiers");
            prev_target = cur_target;
        }
    }
    rd::DragonTrialDirectorState dir{};
    dir.baseline_tier = 2;
    dir.active_tier = 2;
    dir.phase = rd::DirectorPhase::Calibrating;
    const int lvl_before = rd::EvalDragonTrialTargetLevel(30, 30, dir.active_tier);
    const rd::DirectorBattleSample stomp{.turns = 1, .avg_party_hp_pct = 98, .ko_count = 0};
    for (int b = 0; b < 6; ++b)
    {
        rd::StepDragonTrialDirector(dir, rd::kDirectorStandard, stomp);
    }
    const int lvl_escalated = rd::EvalDragonTrialTargetLevel(30, 30, dir.active_tier);
    ok = ok && RequireCheck(dir.active_tier > 2, "Director stomps increment active_tier");
    ok = ok &&
         RequireCheck(lvl_escalated > lvl_before, "Director stomps increment enemy target level");
    const rd::DirectorBattleSample wipe{
        .turns = 12, .avg_party_hp_pct = 5, .ko_count = 3, .party_wiped = true};
    for (int b = 0; b < 4; ++b)
    {
        rd::StepDragonTrialDirector(dir, rd::kDirectorStandard, wipe);
    }
    const int lvl_relieved = rd::EvalDragonTrialTargetLevel(30, 30, dir.active_tier);
    ok =
        ok && RequireCheck(lvl_relieved < lvl_escalated,
                           "Director struggles/wipes decrement active_tier and enemy target level");
    return ok;
}

int RunSelfTests(const std::string& config_path)
{
    balance_sim::BalanceConfig cfg;
    std::string error;
    if (!RequireCheck(balance_sim::LoadBalanceConfig(config_path, cfg, error), error.c_str()))
    {
        return 1;
    }
    bool ok = RequireCheck(cfg.characters.size() == 7, "7 characters");
    ok = ok && RequireCheck(cfg.forms.size() == 9, "9 forms");
    ok = ok && RequireCheck(cfg.formations.size() == 6, "6 formations");
    ok = ok && RequireCheck(cfg.enemies.size() == 73, "73 enemies");
    ok = ok && RequireCheck(cfg.spells.size() == 64, "64 spells");
    ok = ok && RequireCheck(cfg.presets.size() == 5, "5 presets");
    ok = ok && CheckNonCompoundingInvariants();
    if (!ok)
    {
        return 1;
    }

    balance_sim::CliOptions opts;
    opts.config_path = config_path;
    opts.domain = "sweetspot";
    opts.formats = "json,csv,md";
    opts.out_dir = (std::filesystem::temp_directory_path() / "balance_sim_smoke").string();
    opts.threads = 2;
    const balance_sim::SweepResults res = balance_sim::RunBalanceSweep(cfg, opts);
    ok = RequireCheck(res.permutations > 0, "permutations > 0");
    ok = ok && RequireCheck(res.elapsed_ms < 100.0, "sweep < 100ms");
    ok = ok && RequireCheck(res.sweetspots.size() == cfg.presets.size(), "sweetspots size");
    ok = ok && RequireCheck(balance_sim::WriteSweepReports(res, opts, error), error.c_str());
    const std::filesystem::path out_dir(opts.out_dir);
    ok = ok && RequireCheck(std::filesystem::exists(out_dir / "summary.json"), "summary.json");
    ok = ok && RequireCheck(std::filesystem::exists(out_dir / "sweetspot.csv"), "sweetspot.csv");
    ok = ok && RequireCheck(std::filesystem::exists(out_dir / "report.md"), "report.md");
    std::filesystem::remove_all(out_dir);
    if (!ok)
    {
        return 1;
    }
    std::cout << "balance-sim --self-test: PASS (" << res.permutations << " perms, "
              << res.elapsed_ms << " ms)\n";
    return 0;
}

bool ParseArgs(int argc, char** argv, balance_sim::CliOptions& opts, std::string& error)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        auto next = [&]() -> const char*
        {
            if (i + 1 >= argc)
            {
                error = "missing value for " + arg;
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h")
        {
            opts.show_help = true;
            return true;
        }
        if (arg == "--self-test")
        {
            opts.self_test = true;
            continue;
        }
        if (arg == "--quiet")
        {
            opts.quiet = true;
        }
        else if (arg == "--config")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.config_path = v;
        }
        else if (arg == "--out")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.out_dir = v;
        }
        else if (arg == "--threads")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.threads = std::atoi(v);
        }
        else if (arg == "--preset")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.preset_filter = v;
        }
        else if (arg == "--domain")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.domain = v;
        }
        else if (arg == "--format")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.formats = v;
        }
        else if (arg == "--compare")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.compare_pair = v;
        }
        else
        {
            error = "unknown option: " + arg;
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    balance_sim::CliOptions opts;
    std::string error;
    if (!ParseArgs(argc, argv, opts, error))
    {
        std::cerr << "balance-sim: " << error << '\n';
        return 2;
    }
    if (opts.show_help)
    {
        PrintUsage();
        return 0;
    }
    if (opts.self_test)
    {
        const std::string cfg_path = (opts.config_path == "tools/balance_sim/config.toml" &&
                                      !std::filesystem::exists(opts.config_path))
                                         ? std::string(BALANCE_SIM_CONFIG)
                                         : opts.config_path;
        return RunSelfTests(cfg_path);
    }
    balance_sim::BalanceConfig config;
    if (!balance_sim::LoadBalanceConfig(opts.config_path, config, error))
    {
        std::cerr << "balance-sim: " << error << '\n';
        return 1;
    }
    const balance_sim::SweepResults results = balance_sim::RunBalanceSweep(config, opts);
    if (!balance_sim::WriteSweepReports(results, opts, error))
    {
        std::cerr << "balance-sim: " << error << '\n';
        return 1;
    }
    if (!opts.quiet)
    {
        std::cout << "balance-sim: permutations=" << results.permutations
                  << " elapsed_ms=" << results.elapsed_ms << " threads=" << results.threads_used
                  << " guardrails=" << (results.all_guardrails_pass ? "PASS" : "FAIL")
                  << " out=" << opts.out_dir << '\n';
    }
    return 0;
}
