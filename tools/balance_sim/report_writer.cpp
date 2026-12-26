#include "report_writer.h"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace balance_sim
{
namespace
{

bool HasFormat(const std::string& formats, const char* needle)
{
    return formats.find(needle) != std::string::npos;
}

bool WriteTextFile(const std::filesystem::path& path, const std::string& body, std::string& error)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "failed to open output file: " + path.string();
        return false;
    }
    out << body;
    return out.good();
}

std::string BuildSummaryJson(const SweepResults& r)
{
    std::ostringstream s;
    s << std::fixed << std::setprecision(2);
    s << "{\n"
      << "  \"elapsed_ms\": " << r.elapsed_ms << ",\n"
      << "  \"permutations\": " << r.permutations << ",\n"
      << "  \"threads_used\": " << r.threads_used << ",\n"
      << "  \"overflow_count\": " << r.overflow_count << ",\n"
      << "  \"one_dmg_walls\": " << r.one_dmg_walls << ",\n"
      << "  \"enemy_walls\": " << r.enemy_walls << ",\n"
      << "  \"dragon_ap_underflows\": " << r.dragon_ap_underflows << ",\n"
      << "  \"regen_stalls\": " << r.regen_stalls << ",\n"
      << "  \"dt_monotonic_pass\": " << (r.dt_monotonic_pass ? "true" : "false") << ",\n"
      << "  \"low_level_upscale_pass\": " << (r.low_level_upscale_pass ? "true" : "false") << ",\n"
      << "  \"regen_pacing_pass\": " << (r.regen_pacing_pass ? "true" : "false") << ",\n"
      << "  \"settings_matrix_pass\": " << (r.settings_matrix_pass ? "true" : "false") << ",\n"
      << "  \"crit_catchup_pass\": " << (r.crit_catchup_pass ? "true" : "false") << ",\n"
      << "  \"all_guardrails_pass\": " << (r.all_guardrails_pass ? "true" : "false") << ",\n"
      << "  \"sweetspots\": [\n";
    for (std::size_t i = 0; i < r.sweetspots.size(); ++i)
    {
        const auto& row = r.sweetspots[i];
        s << "    {\"preset\": \"" << row.preset << "\", \"curve\": \"" << row.curve_name
          << "\", \"mean_htk\": " << row.mean_htk << ", \"squishy_ttd\": " << row.squishy_ttd
          << ", \"mean_heal_pct\": " << row.mean_heal_pct
          << ", \"edge_vs_classic_pct\": " << row.edge_vs_classic_pct
          << ", \"score\": " << row.sweet_spot_score
          << ", \"dragon_uptime\": " << row.dragon_uptime_turns
          << ", \"pass\": " << (row.fairness_pass ? "true" : "false") << "}";
        s << (i + 1 < r.sweetspots.size() ? ",\n" : "\n");
    }
    s << "  ]\n}\n";
    return s.str();
}

bool WriteCsvDomains(const std::filesystem::path& dir, const SweepResults& r, std::string& error)
{
    if (!r.curves.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "curve,name,mean_htk,mean_ttd,p50_dmg,p95_dmg,mean_heal_pct,edge_pct,score,overflows,"
             "walls\n";
        for (const auto& c : r.curves)
        {
            s << c.curve << ',' << c.curve_name << ',' << c.mean_htk << ',' << c.mean_ttd << ','
              << c.p50_dmg << ',' << c.p95_dmg << ',' << c.mean_heal_pct << ','
              << c.edge_vs_classic_pct << ',' << c.sweet_spot_score << ',' << c.overflow_count
              << ',' << c.one_dmg_walls << '\n';
        }
        if (!WriteTextFile(dir / "curves.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.dragons.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "world_tier,best_curve,score,mean_htk,squishy_ttd,mean_heal_pct,reward_mult,pack_"
             "delta,kaiser_uptime,pass\n";
        for (const auto& d : r.dragons)
        {
            s << d.world_tier << ',' << d.best_curve << ',' << d.sweet_spot_score << ','
              << d.mean_htk << ',' << d.squishy_ttd << ',' << d.mean_heal_pct << ','
              << d.reward_mult << ',' << d.pack_delta << ',' << d.kaiser_uptime_turns << ','
              << (d.fairness_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "dragons.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.spells.empty())
    {
        std::ostringstream s;
        s << "spell,category,level,curve,unblocked,available,mean_damage,max_damage\n";
        for (const auto& sp : r.spells)
        {
            s << sp.spell_name << ',' << sp.category << ',' << sp.level << ',' << sp.curve << ','
              << (sp.unblocked ? 1 : 0) << ',' << (sp.available ? 1 : 0) << ',' << sp.mean_damage
              << ',' << sp.max_damage << '\n';
        }
        if (!WriteTextFile(dir / "spells.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.masters.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(1)
          << "character,master,level,hp,ap,pwr,def,agi,int,dpr\n";
        for (const auto& m : r.masters)
        {
            s << m.character << ',' << m.master << ',' << m.level << ',' << m.hp << ',' << m.ap
              << ',' << m.pwr << ',' << m.def << ',' << m.agi << ',' << m.intel << ',' << m.dpr
              << '\n';
        }
        if (!WriteTextFile(dir / "masters.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.party.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "trio,formation,preset,mean_htk,squishy_ttd,mean_heal_pct,score\n";
        for (const auto& p : r.party)
        {
            s << p.trio << ',' << p.formation << ',' << p.preset << ',' << p.mean_htk << ','
              << p.squishy_ttd << ',' << p.mean_heal_pct << ',' << p.score << '\n';
        }
        if (!WriteTextFile(dir / "party.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.enemies.empty())
    {
        std::ostringstream s;
        s << "name,tier,base_level,hp_lv50,hp_lv99,pwr_lv50,exp_lv50,zenny_lv50,hit_cap\n";
        for (const auto& e : r.enemies)
        {
            s << '"' << e.name << '"' << ',' << e.tier << ',' << e.base_level << ','
              << e.scaled_hp_lv50 << ',' << e.scaled_hp_lv99 << ',' << e.scaled_pwr_lv50 << ','
              << e.scaled_exp_lv50 << ',' << e.scaled_zenny_lv50 << ',' << (e.hit_cap ? 1 : 0)
              << '\n';
        }
        if (!WriteTextFile(dir / "enemies.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.sweetspots.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "preset,curve,curve_name,world_tier,mean_htk,squishy_ttd,mean_heal_pct,edge_pct,score,"
             "dragon_uptime,pass\n";
        for (const auto& ss : r.sweetspots)
        {
            s << ss.preset << ',' << ss.curve << ',' << ss.curve_name << ',' << ss.world_tier << ','
              << ss.mean_htk << ',' << ss.squishy_ttd << ',' << ss.mean_heal_pct << ','
              << ss.edge_vs_classic_pct << ',' << ss.sweet_spot_score << ','
              << ss.dragon_uptime_turns << ',' << (ss.fairness_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "sweetspot.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.phases.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "phase,preset,world_tier,normal_htk,boss_htk,squishy_ttd,mean_heal_pct,walls,"
             "enemy_walls,overflows,pass\n";
        for (const auto& ph : r.phases)
        {
            s << ph.phase << ',' << ph.preset << ',' << ph.world_tier << ',' << ph.normal_htk << ','
              << ph.boss_htk << ',' << ph.squishy_ttd << ',' << ph.mean_heal_pct << ',' << ph.walls
              << ',' << ph.enemy_walls << ',' << ph.overflows << ','
              << (ph.fairness_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "phases.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.dragon_threat.empty())
    {
        std::ostringstream s;
        s << "world_tier,phys_dmg,magic_dmg,breath_dmg,drain_dmg,monotonic_pass\n";
        for (const auto& d : r.dragon_threat)
        {
            s << d.world_tier << ',' << d.phys_dmg << ',' << d.magic_dmg << ',' << d.breath_dmg
              << ',' << d.drain_dmg << ',' << (d.monotonic_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "dragon_threat.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.low_level_upscale.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "enemy,base_level,preset,dt,party_level,hp,pwr,def,int,phys,magic,breath,drain,htk,"
             "ttd,pass\n";
        for (const auto& u : r.low_level_upscale)
        {
            s << '"' << u.enemy_name << '"' << ',' << u.base_level << ',' << u.preset << ','
              << u.world_tier << ',' << u.party_level << ',' << u.scaled_hp << ',' << u.scaled_pwr
              << ',' << u.scaled_def << ',' << u.scaled_int << ',' << u.phys_dmg << ','
              << u.magic_dmg << ',' << u.breath_dmg << ',' << u.drain_dmg << ',' << u.htk << ','
              << u.squishy_ttd << ',' << (u.fairness_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "low_level_upscale.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.regen_comparison.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "preset,curve,dt,regen_pct,norm_htk_off,norm_htk_on,mini_htk_off,mini_htk_on,"
             "boss_htk_off,boss_htk_on,ttd_off,ttd_on,uptime_off,uptime_on,max_boss_regen_ratio,"
             "stalls,pass\n";
        for (const auto& rc : r.regen_comparison)
        {
            s << rc.preset << ',' << rc.curve_name << ',' << rc.world_tier << ','
              << rc.battle_regen_pct << ',' << rc.normal_htk_off << ',' << rc.normal_htk_on << ','
              << rc.miniboss_htk_off << ',' << rc.miniboss_htk_on << ',' << rc.boss_htk_off << ','
              << rc.boss_htk_on << ',' << rc.ttd_off << ',' << rc.ttd_on << ','
              << rc.dragon_uptime_off << ',' << rc.dragon_uptime_on << ','
              << rc.max_boss_regen_ratio << ',' << rc.regen_stalls << ','
              << (rc.pacing_pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "regen_comparison.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.settings_matrix.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(2)
          << "category,setting,samples,violations,overflows,min_val,max_val,monotonic,bounds,"
             "pass\n";
        for (const auto& sm : r.settings_matrix)
        {
            s << sm.category << ',' << sm.setting << ',' << sm.samples << ',' << sm.violations
              << ',' << sm.overflows << ',' << sm.min_val << ',' << sm.max_val << ','
              << (sm.monotonic_ok ? "PASS" : "FAIL") << ',' << (sm.bounds_ok ? "PASS" : "FAIL")
              << ',' << (sm.pass ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "settings_matrix.csv", s.str(), error))
        {
            return false;
        }
    }
    if (!r.crit_catchup.empty())
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision(1)
          << "level,world_tier,phys_crit_pct,spell_crit_pct,gap_pct,phys_dpr,spell_dpr,capped,"
             "catchup\n";
        for (const auto& cc : r.crit_catchup)
        {
            s << cc.level << ',' << cc.world_tier << ',' << cc.phys_crit_pct << ','
              << cc.spell_crit_pct << ',' << cc.gap_pct << ',' << cc.phys_expected_dpr << ','
              << cc.spell_expected_dpr << ',' << (cc.capped_ok ? "PASS" : "FAIL") << ','
              << (cc.catchup_ok ? "PASS" : "FAIL") << '\n';
        }
        if (!WriteTextFile(dir / "crit_catchup.csv", s.str(), error))
        {
            return false;
        }
    }
    return true;
}

std::string BuildMarkdownReport(const SweepResults& r, const std::string& compare_pair)
{
    std::ostringstream s;
    s << std::fixed << std::setprecision(2);
    const double perms_per_sec =
        r.elapsed_ms > 0.0 ? (static_cast<double>(r.permutations) * 1000.0 / r.elapsed_ms) : 0.0;
    int setting_violations = 0;
    for (const auto& sm : r.settings_matrix)
    {
        setting_violations += sm.violations + sm.overflows;
    }
    s << "# BOF3 Balance Simulation Report\n\n"
      << "- Elapsed: " << r.elapsed_ms << " ms\n"
      << "- Permutations: " << r.permutations << " (" << static_cast<std::uint64_t>(perms_per_sec)
      << " perms/sec)\n"
      << "- Threads: " << r.threads_used << "\n"
      << "- Regen Stalls: " << r.regen_stalls << "\n"
      << "- Setting Violations: " << setting_violations << "\n"
      << "- Guardrails: " << (r.all_guardrails_pass ? "PASS" : "FAIL") << "\n\n";

    if (!r.sweetspots.empty())
    {
        s << "## Presets & Sweet Spots\n\n"
          << "| Preset | Curve | DT | Norm HTK | Boss HTK | Squishy TTD | Heal% | Edge% | Score | "
             "Dragon Uptime | Status |\n"
          << "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |\n";
        for (const auto& ss : r.sweetspots)
        {
            s << "| " << ss.preset << " | " << ss.curve_name << " | " << ss.world_tier << " | "
              << ss.normal_htk << " | " << ss.boss_htk << " | " << ss.squishy_ttd << " | "
              << ss.mean_heal_pct << " | " << ss.edge_vs_classic_pct << " | " << ss.sweet_spot_score
              << " | " << ss.dragon_uptime_turns << " | " << (ss.fairness_pass ? "PASS" : "FAIL")
              << " |\n";
        }
        s << '\n';
    }
    if (!r.phases.empty())
    {
        s << "## Per-Phase Breakdown\n\n"
          << "| Phase | Preset | DT | Norm HTK | Boss HTK | Squishy TTD | Heal% | Walls | Status "
             "|\n"
          << "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |\n";
        for (const auto& ph : r.phases)
        {
            s << "| " << ph.phase << " | " << ph.preset << " | " << ph.world_tier << " | "
              << ph.normal_htk << " | " << ph.boss_htk << " | " << ph.squishy_ttd << " | "
              << ph.mean_heal_pct << " | " << ph.walls << " | "
              << (ph.fairness_pass ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';
    }
    if (!r.dragon_threat.empty())
    {
        s << "## Dragon Tier Enemy Threat Monotonicity (Lv 50 Dragonfly vs Nina)\n\n"
          << "| DT | Phys | Magic | Breath | Drain | Monotonic |\n"
          << "| ---: | ---: | ---: | ---: | ---: | --- |\n";
        for (const auto& d : r.dragon_threat)
        {
            s << "| " << d.world_tier << " | " << d.phys_dmg << " | " << d.magic_dmg << " | "
              << d.breath_dmg << " | " << d.drain_dmg << " | "
              << (d.monotonic_pass ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';
    }
    if (!r.low_level_upscale.empty())
    {
        s << "## Low-Level Enemy Upscaling Sample (Dynamic DT 2)\n\n"
          << "| Enemy | Base Lv | Party Lv | HP | PWR | DEF | INT | Phys | Magic | Breath | Drain "
             "| HTK | TTD | Status |\n"
          << "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | "
             "---: | --- |\n";
        for (const auto& u : r.low_level_upscale)
        {
            if (u.preset != "Dynamic")
            {
                continue;
            }
            s << "| " << u.enemy_name << " | " << u.base_level << " | " << u.party_level << " | "
              << u.scaled_hp << " | " << u.scaled_pwr << " | " << u.scaled_def << " | "
              << u.scaled_int << " | " << u.phys_dmg << " | " << u.magic_dmg << " | "
              << u.breath_dmg << " | " << u.drain_dmg << " | " << u.htk << " | " << u.squishy_ttd
              << " | " << (u.fairness_pass ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';
    }
    if (!r.regen_comparison.empty())
    {
        s << "## Regen-Off vs Regen-On Pacing\n\n"
          << "| Preset | DT | Regen% | TTD Off | TTD On | Dragon Uptime Off | Dragon Uptime On | "
             "Max Boss Regen/DPR | Stalls | Status |\n"
          << "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |\n";
        for (const auto& rc : r.regen_comparison)
        {
            s << "| " << rc.preset << " | " << rc.world_tier << " | " << rc.battle_regen_pct
              << " | " << rc.ttd_off << " | " << rc.ttd_on << " | " << rc.dragon_uptime_off << " | "
              << rc.dragon_uptime_on << " | " << rc.max_boss_regen_ratio << " | " << rc.regen_stalls
              << " | " << (rc.pacing_pass ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';

        s << "## Mob-Tier Pacing (Normal / Mini-Boss / Boss HTK)\n\n"
          << "| Preset | Normal Off | Normal On | Mini-Boss Off | Mini-Boss On | Boss Off | Boss "
             "On "
             "|\n"
          << "| --- | ---: | ---: | ---: | ---: | ---: | ---: |\n";
        for (const auto& rc : r.regen_comparison)
        {
            s << "| " << rc.preset << " | " << rc.normal_htk_off << " | " << rc.normal_htk_on
              << " | " << rc.miniboss_htk_off << " | " << rc.miniboss_htk_on << " | "
              << rc.boss_htk_off << " | " << rc.boss_htk_on << " |\n";
        }
        s << '\n';
    }
    if (!r.crit_catchup.empty())
    {
        s << "## Physical vs INT/Spell Crit Scaling & Catch-Up\n\n"
          << "| Level | DT | Phys Crit% | INT/Spell Crit% | Gap% | Phys Exp DPR | Spell Exp DPR | "
             "Capped <=40% | Catch-Up |\n"
          << "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |\n";
        for (const auto& cc : r.crit_catchup)
        {
            s << "| " << cc.level << " | " << cc.world_tier << " | " << cc.phys_crit_pct << " | "
              << cc.spell_crit_pct << " | " << cc.gap_pct << " | " << cc.phys_expected_dpr << " | "
              << cc.spell_expected_dpr << " | " << (cc.capped_ok ? "PASS" : "FAIL") << " | "
              << (cc.catchup_ok ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';
    }
    if (!r.settings_matrix.empty())
    {
        s << "## All-Settings Matrix\n\n"
          << "| Category | Setting | Samples | Violations | Overflows | Min | Max | Monotonic | "
             "Bounds | Status |\n"
          << "| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- | --- |\n";
        for (const auto& sm : r.settings_matrix)
        {
            s << "| " << sm.category << " | " << sm.setting << " | " << sm.samples << " | "
              << sm.violations << " | " << sm.overflows << " | " << sm.min_val << " | "
              << sm.max_val << " | " << (sm.monotonic_ok ? "PASS" : "FAIL") << " | "
              << (sm.bounds_ok ? "PASS" : "FAIL") << " | " << (sm.pass ? "PASS" : "FAIL") << " |\n";
        }
        s << '\n';
    }
    if (!compare_pair.empty() && r.sweetspots.size() >= 2)
    {
        const auto comma = compare_pair.find(',');
        if (comma != std::string::npos)
        {
            const std::string a = compare_pair.substr(0, comma);
            const std::string b = compare_pair.substr(comma + 1);
            s << "## Comparison: " << a << " vs " << b << "\n\n"
              << "See `sweetspot.csv` and `summary.json` for side-by-side metrics.\n\n";
        }
    }
    return s.str();
}

} // namespace

bool WriteSweepReports(const SweepResults& results, const CliOptions& options, std::string& error)
{
    const std::filesystem::path dir(options.out_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
        error = "failed to create output directory: " + dir.string() + " (" + ec.message() + ")";
        return false;
    }
    if (HasFormat(options.formats, "json") &&
        !WriteTextFile(dir / "summary.json", BuildSummaryJson(results), error))
    {
        return false;
    }
    if (HasFormat(options.formats, "csv") && !WriteCsvDomains(dir, results, error))
    {
        return false;
    }
    if (HasFormat(options.formats, "md") &&
        !WriteTextFile(dir / "report.md", BuildMarkdownReport(results, options.compare_pair),
                       error))
    {
        return false;
    }
    return true;
}

} // namespace balance_sim
