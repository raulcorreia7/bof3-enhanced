#include "config_loader.h"
#include "evaluator.h"
#include "report_writer.h"
#include "sweep_runner.h"

#include <doctest.h>
#include <filesystem>
#include <string>

#ifndef BOF3_BALANCE_SIM_CONFIG
  #define BOF3_BALANCE_SIM_CONFIG "tools/balance_sim/config.toml"
#endif

TEST_CASE("balance_sim loads authentic catalog and completes quick sweep under 100ms")
{
    balance_sim::BalanceConfig cfg;
    std::string error;
    REQUIRE_MESSAGE(balance_sim::LoadBalanceConfig(BOF3_BALANCE_SIM_CONFIG, cfg, error), error);
    CHECK(cfg.characters.size() == 7);
    CHECK(cfg.forms.size() == 9);
    CHECK(cfg.formations.size() == 6);
    CHECK(cfg.enemies.size() == 73);
    CHECK(cfg.spells.size() == 64);
    CHECK(cfg.presets.size() == 6);

    balance_sim::CliOptions opts;
    opts.config_path = BOF3_BALANCE_SIM_CONFIG;
    opts.domain = "sweetspot";
    opts.formats = "json,csv,md";
    opts.out_dir = (std::filesystem::temp_directory_path() / "bof3_balance_sim_smoke").string();
    opts.threads = 2;
    const balance_sim::SweepResults res = balance_sim::RunBalanceSweep(cfg, opts);
    CHECK(res.permutations > 0);
    CHECK(res.elapsed_ms < 100.0);
    CHECK(res.sweetspots.size() == cfg.presets.size());
    REQUIRE_MESSAGE(balance_sim::WriteSweepReports(res, opts, error), error);
    CHECK(std::filesystem::exists(std::filesystem::path(opts.out_dir) / "summary.json"));
    CHECK(std::filesystem::exists(std::filesystem::path(opts.out_dir) / "sweetspot.csv"));
    CHECK(std::filesystem::exists(std::filesystem::path(opts.out_dir) / "report.md"));
    std::filesystem::remove_all(opts.out_dir);
}

TEST_CASE("balance_sim preserves scaling_math.h invariants and sentinel caps")
{
    balance_sim::EnemySpec boss;
    boss.name = "SentinelTest";
    boss.tier = 4;
    boss.base_level = 40;
    boss.base.hp = runtime::detail::kEnemyHpSentinel;
    boss.base.ap = runtime::detail::kEnemyApSentinel;
    boss.base.pwr = 160;
    boss.base.def = 70;
    const balance_sim::ScaledEnemy scaled =
        balance_sim::ComputeScaledEnemy(boss, 99, 8, 2, 1, 125, 255);
    CHECK(scaled.stats.hp == runtime::detail::kEnemyHpSentinel);
    CHECK(scaled.stats.ap == runtime::detail::kEnemyApSentinel);
}
