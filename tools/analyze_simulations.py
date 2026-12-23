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
REPORT_PATH = ROOT / "docs" / "simulations" / "scientific_analysis.md"

RETAIL_VARIANCE = np.array([85, 90, 95, 100, 105, 110, 115, 120], dtype=np.float64) / 100.0
MC_TRIALS = 10_000
RNG_BONUS_TABLE = {
    "Legacy": (0, 0, 0, 0, False),
    "ModernFair": (2, 2, 2, 4, True),
    "LuckyAssisted": (5, 4, 4, 7, True),
    "ModernXoshiro": (0, 0, 0, 0, False),
}

CURVE_ORDER = {"Classic": 0, "Balanced": 1, "Dynamic": 2, "Tactical": 3, "Overdrive": 4}
DOMAIN_COLS = [
    "player_growth_pct",
    "e_hp",
    "e_pwr",
    "e_def",
    "p_phys",
    "p_magic",
    "heal_amt",
    "item_dmg",
    "item_heal",
    "weapon_eff_dmg",
    "armor_eff_heal",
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
    curves = ["Classic", "Balanced", "Dynamic", "Tactical", "Overdrive"]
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
        "## SVD & Conditioning (`all_domains`, 19 combat axes)",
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
    print(
        f"Wrote {REPORT_PATH.relative_to(ROOT)} + {MC_CSV_PATH.relative_to(ROOT)}: "
        f"PC1={100.0 * var[0]:.1f}%, cond={cond:.2f}, "
        f"no_wall={sweep['no_wall_pct']:.1f}%, "
        f"hit_band={sweep['hit_band_pct']:.1f}%, "
        f"buff_band={sweep['buff_band_pct']:.1f}%, "
        f"mc_rows={mc_summary.height}"
    )


if __name__ == "__main__":
    main()
