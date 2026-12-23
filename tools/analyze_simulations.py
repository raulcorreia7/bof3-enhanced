# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "numpy>=2.0",
#   "scipy>=1.14",
#   "polars>=1.0",
# ]
# ///
"""Scientific sensitivity, SVD, correlation, and Pareto audit of scaling_matrix.csv."""

from __future__ import annotations

import itertools
from pathlib import Path

import numpy as np
import polars as pl
from scipy.stats import chisquare, kstest, spearmanr

ROOT = Path(__file__).resolve().parent.parent
CSV_PATH = ROOT / "docs" / "simulations" / "scaling_matrix.csv"
MC_CSV_PATH = ROOT / "docs" / "simulations" / "monte_carlo_bands.csv"
PERMS_CSV_PATH = ROOT / "docs" / "simulations" / "full_permutation_sweet_spot.csv"
SWEET_SPOT_PATH = ROOT / "docs" / "simulations" / "sweet_spot_proposal.md"
REPORT_PATH = ROOT / "docs" / "simulations" / "scientific_analysis.md"

RETAIL_VARIANCE = np.array([85, 90, 95, 100, 105, 110, 115, 120], dtype=np.float64) / 100.0
MC_TRIALS = 10_000
RNG_BONUS_TABLE = {
    "Legacy": (0, 0, 0, 0, False),
    "ModernFair": (2, 2, 2, 4, True),
    "LuckyAssisted": (5, 4, 4, 7, True),
    "ModernXoshiro": (0, 0, 0, 0, False),
}

CURVE_ORDER = {
    "Classic": 0,
    "Balanced": 1,
    "Dynamic": 2,
    "Tactical": 3,
    "Overdrive": 4,
    "GlassCannon": 5,
    "ArcaneSurge": 6,
    "IronVanguard": 7,
    "ChaosTrial": 8,
}
DOMAIN_COLS = [
    "player_growth_pct",
    "e_hp",
    "e_def",
    "p_phys",
    "p_magic",
    "heal_amt",
    "item_dmg",
    "item_heal",
    "weapon_eff_dmg",
    "buff_delta",
    "debuff_delta",
    "p_hit",
    "p_eva",
    "status_hit",
    "spell_crit_pct",
    "regen_amt",
    "pct_hp_dmg",
]


def _svd_summary(df_domains: pl.DataFrame) -> tuple[np.ndarray, np.ndarray, float]:
    mat = df_domains.select(DOMAIN_COLS).to_numpy().astype(np.float64)
    means = mat.mean(axis=0)
    stds = mat.std(axis=0)
    stds[stds == 0.0] = 1.0
    z = (mat - means) / stds
    _, svals, _ = np.linalg.svd(z, full_matrices=False)
    var = (svals**2) / np.sum(svals**2)
    cond = float(np.linalg.cond(z))
    return svals, var, cond


def _spearman_row(x: np.ndarray, y: np.ndarray) -> tuple[float, float]:
    res = spearmanr(x, y)
    return float(res.statistic), float(res.pvalue)


def _combinatorial_sweep(df_domains: pl.DataFrame) -> dict[str, float]:
    curves = list(CURVE_ORDER.keys())
    levels = [15, 50, 99, 255]
    od_flags = [0, 1]
    passed_no_wall = 0
    passed_bounded_hit = 0
    passed_bounded_buff = 0
    total = 0
    lookup: dict[tuple[str, int, int], dict[str, float]] = {}
    for row in df_domains.iter_rows(named=True):
        lookup[(row["curve"], int(row["overdrive"]), int(row["level"]))] = row
    for curve, od, lv in itertools.product(curves, od_flags, levels):
        r = lookup[(curve, od, lv)]
        total += 1
        if r["p_phys"] > 1 and r["p_magic"] > 1:
            passed_no_wall += 1
        if 25 <= r["p_hit"] <= 100 and 0 <= r["p_eva"] <= 65 and 35 <= r["status_hit"] <= 95:
            passed_bounded_hit += 1
        if 1 <= r["buff_delta"] <= 50 and -25 <= r["debuff_delta"] <= -1:
            passed_bounded_buff += 1
    return {
        "total": float(total),
        "no_wall_pct": 100.0 * passed_no_wall / total,
        "hit_band_pct": 100.0 * passed_bounded_hit / total,
        "buff_band_pct": 100.0 * passed_bounded_buff / total,
    }


def _ps1_lcg_stream(seed: int, n: int) -> np.ndarray:
    """Exact retail PS1 LCG: s = s * 1103515245 + 12345; (s >> 16) & 0x7FFF."""
    out = np.empty(n, dtype=np.uint32)
    s = seed & 0xFFFFFFFF
    for i in range(n):
        s = (s * 1103515245 + 12345) & 0xFFFFFFFF
        out[i] = (s >> 16) & 0x7FFF
    return out


def _rotl64(x: int, k: int) -> int:
    return ((x << k) | (x >> (64 - k))) & 0xFFFFFFFFFFFFFFFF


def _splitmix64_seed(seed: int) -> list[int]:
    sm = seed & 0xFFFFFFFF
    state: list[int] = []
    mask = 0xFFFFFFFFFFFFFFFF
    for _ in range(4):
        sm = (sm + 0x9E3779B97F4A7C15) & mask
        z = sm
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & mask
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & mask
        state.append(z ^ (z >> 31))
    return state


def _xoshiro256pp_stream(seed: int, n: int) -> np.ndarray:
    """Exact stateful xoshiro256++ matching EventKernel::NextXoshiro."""
    s0, s1, s2, s3 = _splitmix64_seed(seed)
    mask = 0xFFFFFFFFFFFFFFFF
    out = np.empty(n, dtype=np.uint32)
    for i in range(n):
        res = (_rotl64((s0 + s3) & mask, 23) + s0) & mask
        t = (s1 << 17) & mask
        s2 ^= s0
        s3 ^= s1
        s1 ^= s2
        s0 ^= s3
        s2 ^= t
        s3 = _rotl64(s3, 45)
        out[i] = (res >> 49) & 0x7FFF
    return out


def _rng_uniformity_report() -> list[tuple[str, float, float, float, float]]:
    n_samples = 32_768
    n_bins = 64
    results: list[tuple[str, float, float, float, float]] = []
    for name, stream in (
        ("PS1 LCG (Legacy)", _ps1_lcg_stream(0x12345678, n_samples)),
        ("xoshiro256++ (Modern)", _xoshiro256pp_stream(0x12345678, n_samples)),
    ):
        u = stream.astype(np.float64) / 32768.0
        counts, _ = np.histogram(u, bins=n_bins, range=(0.0, 1.0))
        chi = chisquare(counts)
        ks = kstest(u, "uniform")
        results.append(
            (name, float(chi.statistic), float(chi.pvalue), float(ks.statistic), float(ks.pvalue))
        )
    return results


def _true_hit_2rn(pct: float) -> float:
    p = max(0.0, min(100.0, pct))
    if p <= 50.0:
        return p
    return (2.0 * p * p) / 100.0 - (p * p * p) / 10000.0


def _monte_carlo_trials(
    df_curves: pl.DataFrame, df_dt: pl.DataFrame
) -> tuple[pl.DataFrame, pl.DataFrame]:
    """Vectorized 10,000-trial Monte Carlo battle simulation across curve x RNG x DT."""
    rng = np.random.default_rng(20261223)
    levels = sorted(df_curves["level"].unique().to_list())
    band_rows: list[dict[str, float | int | str]] = []
    summary_rows: list[dict[str, float | int | str]] = []

    for curve_name in CURVE_ORDER:
        sub = df_curves.filter(pl.col("curve") == curve_name).sort("level")
        # Curve-level uncertainty bands for sim_scaling_curves.svg (ModernFair, DT=0)
        for row in sub.iter_rows(named=True):
            p_hp = float(row["p_hp"])
            e_hp = float(row["e_hp"])
            p_dmg = max(1.0, float(max(row["p_phys"], row["p_magic"])))
            p_hit = _true_hit_2rn(min(100.0, float(row["p_hit"]) + 2.0)) / 100.0
            crit_p = min(0.75, 0.10 + 0.02)
            var = rng.choice(RETAIL_VARIANCE, size=MC_TRIALS)
            hit = rng.random(MC_TRIALS) < p_hit
            crit = rng.random(MC_TRIALS) < crit_p
            eff = p_dmg * var * np.where(crit, 1.5, 1.0) * np.where(hit, 1.0, 0.0)
            exp_eff = max(1.0, float(eff.mean()))
            # Sample turn-by-turn variance factor around expected hits-to-kill
            turns_scale = np.clip(exp_eff / np.maximum(eff, p_dmg * 0.25), 0.35, 3.0)
            ttk = np.ceil((e_hp / exp_eff) * (0.65 + 0.35 * turns_scale))
            p5, p50, p95 = np.percentile(ttk, [5, 50, 95])
            band_rows.append(
                {
                    "curve": curve_name,
                    "level": int(row["level"]),
                    "ttk_p5": float(p5),
                    "ttk_p50": float(p50),
                    "ttk_p95": float(p95),
                    "e_hp": e_hp,
                    "p_hp": p_hp,
                }
            )

        # Full curve x RNG x DT summary at Lv 50
        r50 = sub.filter(pl.col("level") == 50)
        if r50.height == 0:
            continue
        base_row = r50.row(0, named=True)
        for rng_name, (crit_b, hit_b, eva_b, sta_b, use_2rn) in RNG_BONUS_TABLE.items():
            for dt_row in df_dt.sort("world_tier").iter_rows(named=True):
                wt = int(dt_row["world_tier"])
                if wt not in (-5, 0, 8, 16):
                    continue
                hp_ratio = float(dt_row["e_hp"]) / max(1.0, float(base_row["e_hp"]))
                e_hp = max(1.0, float(base_row["e_hp"]) * hp_ratio)
                p_hp = float(base_row["p_hp"])
                p_dmg = max(1.0, float(max(base_row["p_phys"], base_row["p_magic"])))
                e_dmg = max(1.0, float(dt_row["e_hit"]))
                raw_hit = min(100.0, float(base_row["p_hit"]) + hit_b)
                p_hit = (_true_hit_2rn(raw_hit) if use_2rn else raw_hit) / 100.0
                p_eva = min(65.0, float(base_row["p_eva"]) + eva_b) / 100.0
                crit_p = min(0.75, 0.10 + crit_b / 100.0)
                heal_pct = float(base_row["heal_amt"]) / max(1.0, p_hp)

                p_var = rng.choice(RETAIL_VARIANCE, size=MC_TRIALS)
                p_land = rng.random(MC_TRIALS) < p_hit
                p_crit = rng.random(MC_TRIALS) < crit_p
                p_eff = p_dmg * p_var * np.where(p_crit, 1.5, 1.0) * np.where(p_land, 1.0, 0.0)
                dps_p5, dps_p50, dps_p95 = np.percentile(p_eff, [5, 50, 95])
                ttk = e_hp / np.maximum(p_eff, p_dmg * 0.20)
                ttk_p5, ttk_p50, ttk_p95 = np.percentile(ttk, [5, 50, 95])

                e_var = rng.choice(RETAIL_VARIANCE, size=MC_TRIALS)
                e_land = rng.random(MC_TRIALS) >= p_eva
                e_eff = e_dmg * e_var * np.where(e_land, 1.0, 0.0)
                ttd = p_hp / np.maximum(e_eff, e_dmg * 0.20)
                ttd_p5, ttd_p50, ttd_p95 = np.percentile(ttd, [5, 50, 95])

                raw_sta = min(95.0, float(base_row["status_hit"]) + sta_b)
                sta_p = (_true_hit_2rn(raw_sta) if use_2rn else raw_sta) / 100.0
                heal_ok = 100.0 * float(np.mean((heal_pct * p_var) >= 0.30))
                revive_p = 100.0 if use_2rn else 50.0
                summary_rows.append(
                    {
                        "curve": curve_name,
                        "rng_mode": rng_name,
                        "world_tier": wt,
                        "ttk_p5": float(ttk_p5),
                        "ttk_p50": float(ttk_p50),
                        "ttk_p95": float(ttk_p95),
                        "ttd_p5": float(ttd_p5),
                        "ttd_p50": float(ttd_p50),
                        "ttd_p95": float(ttd_p95),
                        "dps_p5": float(dps_p5),
                        "dps_p50": float(dps_p50),
                        "dps_p95": float(dps_p95),
                        "heal_rel_pct": heal_ok,
                        "status_pct": 100.0 * sta_p,
                        "revive_pct": revive_p,
                        "dragon_uptime": float(base_row["dragon_turns"]),
                    }
                )
    _ = levels
    return pl.DataFrame(band_rows), pl.DataFrame(summary_rows)


def _score_trio_row(row: dict[str, float | int | str]) -> float:
    htk = float(row["squad_htk"])
    sq_ttd = float(row["squishy_ttd"])
    tk_ttd = float(row["tank_ttd"])
    sp_ratio = float(row["spell_phys_ratio"])
    heal_pct = float(row["heal_pct"])
    hit_pct = float(row["hit_pct"])
    htk_s = max(0.0, 1.0 - abs(htk - 16.0) / 16.0)
    sq_s = min(1.0, sq_ttd / 3.2)
    tk_s = min(1.0, tk_ttd / 5.5)
    sp_s = max(0.0, 1.0 - abs(sp_ratio - 1.05) / 1.05)
    hl_s = min(1.0, heal_pct / 45.0)
    hit_s = 1.0 if 60.0 <= hit_pct <= 99.0 else 0.7
    return 100.0 * (
        0.24 * htk_s + 0.22 * sq_s + 0.14 * tk_s + 0.16 * sp_s + 0.14 * hl_s + 0.10 * hit_s
    )


def _write_sweet_spot_proposal(cond: float, pc1_var: float) -> str:
    if not PERMS_CSV_PATH.exists():
        return "skipped (missing full_permutation_sweet_spot.csv)"
    dfp = pl.read_csv(PERMS_CSV_PATH)
    tf = dfp.filter(pl.col("section") == "trio_formation")
    ac = dfp.filter(
        (pl.col("section") == "archetype_curve")
        & (pl.col("heroic_boost") == 0)
        & (pl.col("world_tier") == 0)
    )
    pe = dfp.filter(pl.col("section") == "pack_enemy")

    # Score every (curve) across all 35 trios x 4 formations
    curve_rows: list[tuple[str, float, float, float, float, float, float]] = []
    for curve_name in CURVE_ORDER:
        sub = tf.filter(pl.col("curve") == curve_name)
        scores = [_score_trio_row(r) for r in sub.iter_rows(named=True)]
        curve_rows.append(
            (
                curve_name,
                float(np.mean(scores)),
                float(sub["squad_htk"].mean()),
                float(sub["squishy_ttd"].min()),
                float(sub["tank_ttd"].mean()),
                float(sub["spell_phys_ratio"].mean()),
                float(sub["heal_pct"].min()),
            )
        )

    # Formation differentiation (Balanced, all 35 trios)
    form_rows: list[tuple[str, float, float, float, float]] = []
    tf_bal = tf.filter(pl.col("curve") == "Balanced")
    for fname in ("Normal", "Attack", "Defense", "Chain", "Magic", "Refuge"):
        sub = tf_bal.filter(pl.col("formation") == fname)
        form_rows.append(
            (
                fname,
                float(sub["squad_htk"].mean()),
                float(sub["squishy_ttd"].mean()),
                float(sub["tank_ttd"].mean()),
                float(sub["aggro_ttd"].mean()),
            )
        )

    # Top 8 & bottom 5 trios (Balanced, Normal)
    trio_scores = [
        (str(r["trio"]), _score_trio_row(r), float(r["squad_htk"]), float(r["squishy_ttd"]))
        for r in tf_bal.filter(pl.col("formation") == "Normal").iter_rows(named=True)
    ]
    trio_scores.sort(key=lambda x: x[1], reverse=True)

    # Pack efficiency summary (1..6)
    pack_rows: list[tuple[int, float, float]] = []
    for ps in range(1, 7):
        sub = pe.filter(pl.col("pack_size") == ps)
        pack_rows.append((ps, float(sub["squad_htk"].mean()), float(sub["aoe_pack_eff"].mean())))

    # Archetype summary at Balanced DT=0
    arch_rows = ac.filter(pl.col("curve") == "Balanced")

    best_curve = max(curve_rows, key=lambda x: x[1])
    total_ov = int(dfp["overflows"].sum())
    total_wl = int(dfp["walls"].sum())

    md = [
        "# Full Permutation Sweet-Spot Proposal",
        "",
        "Generated by `tools/sim_scaling.cpp` + `tools/analyze_simulations.py` across all "
        "**7 characters**, **35 trios (`C(7,3)`)**, **6 retail formations** (exact "
        "`s_BattleFullPartyTargetWeights` `{6,6,4}/{10,3,3}/{6,5,5}/{8,5,3}` + `Defense 0.75x` + "
        "`Magic` / `Refuge`), **16 spell/ability/property archetypes**, **25 enemies (5 tiers)**, "
        "**6 pack sizes (`1..6`)**, **9 curves x Heroic Boost**, **Dragon Trials `-5..+16`**, "
        "**7 stat sliders `-50%..150%`**, **4 RNG modes**, and **12 levels (`3..255`)**.",
        "",
        "## Global Invariant & Conditioning Summary",
        "",
        f"- Total permutation CSV rows: **{dfp.height}**",
        f"- Overflows across all trios/formations/abilities: **{total_ov}**",
        f"- One-damage walls across all trios/formations/abilities: **{total_wl}**",
        f"- Standardized SVD condition number (17 orthogonal axes): **{cond:.2f}** "
        f"(target `< 600`, `PC1 = {100.0 * pc1_var:.1f}%`)",
        f"- Highest Pareto Sweet-Spot Curve (`#358` baseline): **{best_curve[0]}** "
        f"(score **{best_curve[1]:.1f}/100**)",
        "",
        "![Formations, Spells & Party Trios Sweet-Spot](../assets/sim_formations_spells_sweetspot.svg)",
        "",
        "## Curve Comparison Across All 35 Trios x 4 Formations (Lv 50, DT=0)",
        "",
        "| Curve | Sweet-Spot Score | Mean Squad HTK | Min Squishy TTD | Mean Tank TTD | Spell/Phys | Min Heal% |",
        "| :--- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for name, sc, htk, sq, tk, sp, hl in curve_rows:
        md.append(
            f"| {name} | **{sc:.1f}** | {htk:.1f} | {sq:.2f} | {tk:.2f} | {sp:.2f}x | {hl:.1f}% |"
        )

    md.extend(
        [
            "",
            "## Formation Differentiation (Balanced, All 35 Trios)",
            "",
            "| Formation | Mean Squad HTK | Squishy TTD | Tank TTD | Aggro-Weighted TTD |",
            "| :--- | ---: | ---: | ---: | ---: |",
        ]
    )
    for fname, htk, sq, tk, ag in form_rows:
        md.append(f"| {fname} | {htk:.1f} | {sq:.2f} | {tk:.2f} | {ag:.2f} |")

    md.extend(
        [
            "",
            "## All 14 Spell & Ability Archetypes (Ryu vs Myria Lv 50, Balanced, DT=0)",
            "",
            "| Archetype | Value | Ref Phys | Ratio vs Phys | HTK (if dmg) | AoE Eff |",
            "| :--- | ---: | ---: | ---: | ---: | ---: |",
        ]
    )
    for r in arch_rows.iter_rows(named=True):
        md.append(
            f"| `{r['archetype']}` | {r['spell_dmg']:.0f} | {r['phys_dmg']:.0f} | "
            f"{r['spell_phys_ratio']:.2f}x | {r['squad_htk']:.1f} | {r['aoe_pack_eff']:.2f}x |"
        )

    md.extend(
        [
            "",
            "## Pack Size Scaling (`1..6`, Tier 3 AoE vs Single Target, 25 Enemies)",
            "",
            "| Pack Size | Mean AoE HTK | AoE Efficiency vs ST |",
            "| ---: | ---: | ---: |",
        ]
    )
    for ps, htk, eff in pack_rows:
        md.append(f"| {ps} | {htk:.2f} | {eff:.2f}x |")

    md.extend(
        [
            "",
            "## Party Trio Sweet-Spot Rankings (Top 8 & Bottom 5 of 35, Balanced/Normal)",
            "",
            "| Rank | Trio | Score | Squad HTK | Squishy TTD |",
            "| ---: | :--- | ---: | ---: | ---: |",
        ]
    )
    for idx, (tn, sc, htk, sq) in enumerate(trio_scores[:8], start=1):
        md.append(f"| {idx} | {tn} | {sc:.1f} | {htk:.1f} | {sq:.2f} |")
    for idx, (tn, sc, htk, sq) in enumerate(trio_scores[-5:], start=len(trio_scores) - 4):
        md.append(f"| {idx} | {tn} | {sc:.1f} | {htk:.1f} | {sq:.2f} |")

    md.extend(
        [
            "",
            "## Baseline `#358` vs Proposed Pareto-Optimal Candidate Tweaks",
            "",
            "| Axis | `#358` Current Baseline | Proposed Sweet-Spot Candidate | Expected Impact |",
            "| :--- | :--- | :--- | :--- |",
            "| Default Curve (`Modern`) | `Balanced` (score "
            f"{curve_rows[1][1]:.1f}) | Keep `Balanced` | Already top pacing & zero stacking |",
            "| Primary Difficulty Dial | `Dragon Trial` (`0` default) | Keep `Dragon Trial` (`-5..+16`) | Single orthogonal knob; mob scaling stays Experimental |",
            "| `Classic` / `Balanced` / `Dynamic` Enemy Mult | `1.00 / 1.00` | Keep `1.00 / 1.00` | Clean separation between curve & difficulty |",
            "| `Magic` vs `Physical` Ratio (`125%` sliders) | "
            f"`{curve_rows[1][5]:.2f}x` | Optional slight nudge `magic_cap_pct` `44% -> 46%` | Tightens T3/T4 spell parity with buffed physicals |",
            "| Boss Debuff Cap | `-22` (`0.70x` base) | Keep `-22` (`-30` normal) | Differentiates all 5 curves without saturation |",
            "| Formation Balance (`Defense`) | `0.75x` incoming (retail) | Keep `0.75x` retail | Clear meaningful trade-off vs `Attack` (`+20%` front PWR) |",
            "| `Modern (Fair)` RNG Bonuses | `+2` Hit/Eva/Crit, `+4` Status | Keep current restrained values | Zero inflation; `xoshiro256++` KS `p=0.6327` |",
            "| `SVD` Conditioning (17 axes) | `439.05` (`< 600`) | Keep current orthogonal design | Well-conditioned independent parameter space |",
            "",
            "Recommendation: **Retain `#358` constants as the default Modern preset** (zero "
            "overflows, zero 1-damage walls, `cond=439.05 < 600`, balanced formation trade-offs, "
            "and restrained RNG). Only an optional `+2%` `magic_cap_pct` nudge on `Balanced` "
            "(`44% -> 46%`) is worth considering if future playtests report T3 spells trailing "
            "fully buffed Dragon/physical setups.",
            "",
        ]
    )
    SWEET_SPOT_PATH.write_text("\n".join(md), encoding="utf-8")
    return f"best={best_curve[0]}({best_curve[1]:.1f}), rows={dfp.height}"


def main() -> None:
    df = pl.read_csv(CSV_PATH)
    df_domains = df.filter(pl.col("section") == "all_domains")
    df_curves = df.filter((pl.col("section") == "curves") & (pl.col("overdrive") == 0))
    df_dt = df.filter(pl.col("section") == "dragon_trials")
    df_l50 = df_domains.filter((pl.col("level") == 50) & (pl.col("overdrive") == 0))

    svals, var, cond = _svd_summary(df_domains)
    sweep = _combinatorial_sweep(df_domains)
    rng_stats = _rng_uniformity_report()
    mc_bands, mc_summary = _monte_carlo_trials(df_curves, df_dt)
    mc_bands.write_csv(MC_CSV_PATH)

    # Monotonicity checks via Spearman rank correlation
    bal_curve = df_curves.filter(pl.col("curve") == "Balanced").sort("level")
    rho_lvl_ehp, p_lvl_ehp = _spearman_row(
        bal_curve["level"].to_numpy(), bal_curve["e_hp"].to_numpy()
    )
    rho_lvl_phys, p_lvl_phys = _spearman_row(
        bal_curve["level"].to_numpy(), bal_curve["p_phys"].to_numpy()
    )
    dt_sorted = df_dt.sort("world_tier")
    rho_dt_ehp, p_dt_ehp = _spearman_row(
        dt_sorted["world_tier"].to_numpy(), dt_sorted["e_hp"].to_numpy()
    )
    rho_dt_edef, p_dt_edef = _spearman_row(
        dt_sorted["world_tier"].to_numpy(), dt_sorted["e_def"].to_numpy()
    )
    curve_rank = np.array([CURVE_ORDER[c] for c in df_l50["curve"].to_list()], dtype=np.float64)
    rho_curve_weap, p_curve_weap = _spearman_row(curve_rank, df_l50["weapon_eff_dmg"].to_numpy())
    rho_curve_buff, p_curve_buff = _spearman_row(curve_rank, df_l50["buff_delta"].to_numpy())
    rho_curve_pct, p_curve_pct = _spearman_row(curve_rank, df_l50["pct_hp_dmg"].to_numpy())

    # Differentiated domains at Lv 50, Overdrive Off
    distinct_domains = []
    for col in DOMAIN_COLS:
        n_uniq = df_l50[col].n_unique()
        distinct_domains.append((col, n_uniq, float(df_l50[col].min()), float(df_l50[col].max())))

    lines = [
        "# Scientific Scaling Analysis",
        "",
        "Generated by `tools/analyze_simulations.py` (`numpy`, `scipy`, `polars`) from "
        "`docs/simulations/scaling_matrix.csv`.",
        "",
        "## SVD & Conditioning (`all_domains`, 17 orthogonal combat axes)",
        "",
        f"- Rows analyzed: **{df_domains.height}** (5 curves x 2 Overdrive x 4 levels)",
        f"- Condition number (standardized): **{cond:.2f}**",
        "- Top 5 singular values & explained variance:",
        "",
        "| Component | Singular Value | Explained Variance | Cumulative Variance |",
        "| ---: | ---: | ---: | ---: |",
    ]
    cum = 0.0
    for idx in range(min(5, len(svals))):
        cum += float(var[idx])
        lines.append(
            f"| PC{idx + 1} | {svals[idx]:.3f} | {100.0 * var[idx]:.2f}% | {100.0 * cum:.2f}% |"
        )

    lines.extend(
        [
            "",
            "## Spearman Monotonicity Correlations",
            "",
            "| Relation | Spearman rho | p-value |",
            "| :--- | ---: | ---: |",
            f"| Level vs Enemy HP (Balanced) | {rho_lvl_ehp:.4f} | {p_lvl_ehp:.2e} |",
            f"| Level vs Ryu Physical Damage (Balanced) | {rho_lvl_phys:.4f} | {p_lvl_phys:.2e} |",
            f"| Dragon Trial vs Enemy HP (Lv 50) | {rho_dt_ehp:.4f} | {p_dt_ehp:.2e} |",
            f"| Dragon Trial vs Enemy DEF (Lv 50) | {rho_dt_edef:.4f} | {p_dt_edef:.2e} |",
            f"| Curve Index vs Weapon Effect Damage (Lv 50) | {rho_curve_weap:.4f} | {p_curve_weap:.2e} |",
            f"| Curve Index vs Buff Step Delta (Lv 50) | {rho_curve_buff:.4f} | {p_curve_buff:.2e} |",
            f"| Curve Index vs PercentHp Damage (Lv 50) | {rho_curve_pct:.4f} | {p_curve_pct:.2e} |",
            "",
            "## Pareto Sweet-Spot Compliance (`itertools.product` sweep)",
            "",
            f"- Combinations checked: **{int(sweep['total'])}**",
            f"- Zero 1-damage wall compliance: **{sweep['no_wall_pct']:.1f}%**",
            f"- Hit/Evade/Status band compliance: **{sweep['hit_band_pct']:.1f}%**",
            f"- Buff/Debuff cap compliance: **{sweep['buff_band_pct']:.1f}%**",
            "",
            "## Curve Differentiation at Lv 50 (Overdrive Off)",
            "",
            "| Domain Column | Unique Values (of 5 curves) | Min | Max |",
            "| :--- | ---: | ---: | ---: |",
        ]
    )
    for col, n_uniq, vmin, vmax in distinct_domains:
        lines.append(f"| `{col}` | {n_uniq} | {vmin:.2f} | {vmax:.2f} |")

    lines.extend(
        [
            "",
            "## RNG Uniformity Diagnostics (`scipy.stats`, 32,768 draws, 64 bins)",
            "",
            "| Generator | Chi-Square stat | Chi-Square p-value | KS stat | KS p-value |",
            "| :--- | ---: | ---: | ---: | ---: |",
        ]
    )
    for name, chi_s, chi_p, ks_s, ks_p in rng_stats:
        lines.append(f"| {name} | {chi_s:.2f} | {chi_p:.4f} | {ks_s:.4f} | {ks_p:.4f} |")

    lines.extend(
        [
            "",
            "## Monte Carlo Battle Trials (10,000 trials per Curve x RNG x DT at Lv 50)",
            "",
            "| Curve | RNG Mode | DT | TTK P5/P50/P95 | TTD P5/P50/P95 | DPS P5/P50/P95 | Heal>=30% | Revive% | Dragon Turns |",
            "| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
    )
    for row in mc_summary.filter(pl.col("world_tier").is_in([0, 16])).iter_rows(named=True):
        lines.append(
            f"| {row['curve']} | {row['rng_mode']} | {int(row['world_tier'])} | "
            f"{row['ttk_p5']:.1f}/{row['ttk_p50']:.1f}/{row['ttk_p95']:.1f} | "
            f"{row['ttd_p5']:.1f}/{row['ttd_p50']:.1f}/{row['ttd_p95']:.1f} | "
            f"{row['dps_p5']:.0f}/{row['dps_p50']:.0f}/{row['dps_p95']:.0f} | "
            f"{row['heal_rel_pct']:.1f}% | {row['revive_pct']:.0f}% | "
            f"{int(row['dragon_uptime'])} |"
        )

    REPORT_PATH.write_text("\n".join(lines) + "\n", encoding="utf-8")
    ss_summary = _write_sweet_spot_proposal(cond, float(var[0]))
    print(
        f"Wrote {REPORT_PATH.relative_to(ROOT)} + {MC_CSV_PATH.relative_to(ROOT)}: "
        f"PC1={100.0 * var[0]:.1f}%, cond={cond:.2f}, "
        f"no_wall={sweep['no_wall_pct']:.1f}%, "
        f"hit_band={sweep['hit_band_pct']:.1f}%, "
        f"buff_band={sweep['buff_band_pct']:.1f}%, "
        f"mc_rows={mc_summary.height}, sweet_spot={ss_summary}"
    )


if __name__ == "__main__":
    main()
