# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "numpy>=2.0",
#   "polars>=1.0",
#   "matplotlib>=3.9",
# ]
# ///
"""Generate 5 dark-themed vector SVG charts from docs/simulations/scaling_matrix.csv."""

from __future__ import annotations

from pathlib import Path

import matplotlib

matplotlib.use("svg")
import matplotlib.pyplot as plt
import numpy as np
import polars as pl

ROOT = Path(__file__).resolve().parent.parent
CSV_PATH = ROOT / "docs" / "simulations" / "scaling_matrix.csv"
MC_CSV_PATH = ROOT / "docs" / "simulations" / "monte_carlo_bands.csv"
ASSETS_DIR = ROOT / "docs" / "assets"

BG = "#0f172a"
PANEL = "#1e293b"
GRID = "#334155"
TEXT = "#e2e8f0"
MUTED = "#94a3b8"

CURVE_ORDER = ["Classic", "Balanced", "Dynamic", "Tactical", "Overdrive"]
CURVE_COLORS = {
    "Classic": "#94a3b8",
    "Balanced": "#38bdf8",
    "Dynamic": "#34d399",
    "Tactical": "#f59e0b",
    "Overdrive": "#f43f5e",
}
RNG_COLORS = {
    "Legacy": "#64748b",
    "ModernFair": "#38bdf8",
    "LuckyAssisted": "#34d399",
    "ModernXoshiro": "#a78bfa",
}


def _style_axis(ax: plt.Axes, title: str, xlabel: str = "", ylabel: str = "") -> None:
    ax.set_facecolor(PANEL)
    ax.set_title(title, color=TEXT, fontsize=11.5, fontweight="bold", pad=10)
    if xlabel:
        ax.set_xlabel(xlabel, color=MUTED, fontsize=9.5)
    if ylabel:
        ax.set_ylabel(ylabel, color=MUTED, fontsize=9.5)
    ax.tick_params(colors=MUTED, labelsize=8.5)
    ax.grid(color=GRID, linestyle="-", linewidth=0.6, alpha=0.7)
    for spine in ax.spines.values():
        spine.set_color(GRID)


def _save_svg(fig: plt.Figure, filename: str) -> None:
    fig.patch.set_facecolor(BG)
    fig.savefig(
        ASSETS_DIR / filename, format="svg", facecolor=BG, bbox_inches="tight", pad_inches=0.25
    )
    plt.close(fig)


def _plot_scaling_curves(df: pl.DataFrame) -> None:
    sub = df.filter(pl.col("section") == "curves")
    mc = pl.read_csv(MC_CSV_PATH) if MC_CSV_PATH.exists() else None
    levels = sorted(sub["level"].unique().to_list())
    x = np.arange(len(levels))

    fig, ax = plt.subplots(figsize=(9.6, 4.8))
    _style_axis(
        ax,
        "Scaling Curves vs Myria (Lv 3..255): Solid=OD Off, Dashed=OD On, Band=MC P5..P95",
        "Party / Enemy Level Checkpoint",
        "Hits to Kill (Ryu -> Myria)",
    )
    for curve in CURVE_ORDER:
        color = CURVE_COLORS[curve]
        if mc is not None:
            mrow = mc.filter(pl.col("curve") == curve).sort("level")
            if mrow.height == len(levels):
                ax.fill_between(
                    x,
                    mrow["ttk_p5"].to_numpy(),
                    mrow["ttk_p95"].to_numpy(),
                    color=color,
                    alpha=0.12,
                )
        for od in (0, 1):
            rows = sub.filter((pl.col("curve") == curve) & (pl.col("overdrive") == od)).sort(
                "level"
            )
            ax.plot(
                x,
                rows["p_htk"].to_numpy(),
                color=color,
                linewidth=2.2,
                linestyle="--" if od else "-",
                alpha=0.78 if od else 1.0,
                label=curve if od == 0 else None,
            )
    ax.set_xticks(x, [str(lv) for lv in levels])
    ax.legend(facecolor=PANEL, edgecolor=GRID, labelcolor=TEXT, fontsize=9, loc="upper right")
    _save_svg(fig, "sim_scaling_curves.svg")


def _plot_dragon_trials(df: pl.DataFrame) -> None:
    sub = df.filter(pl.col("section") == "dragon_trials").sort("world_tier")
    dts = sub["world_tier"].to_list()
    labels = [f"DT {dt}" for dt in dts]
    x = np.arange(len(dts))

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10.2, 4.6))
    _style_axis(ax1, "Enemy HP (bars) & DEF (amber line)", "", "Enemy HP")
    ax1.bar(x, sub["e_hp"].to_numpy(), width=0.58, color="#38bdf8", alpha=0.75, label="Enemy HP")
    ax1_r = ax1.twinx()
    ax1_r.plot(x, sub["e_def"].to_numpy(), color="#f59e0b", marker="o", linewidth=2.2, label="DEF")
    ax1_r.set_ylabel("Enemy DEF", color="#fbbf24", fontsize=9.5)
    ax1_r.tick_params(colors="#fbbf24", labelsize=8.5)
    ax1_r.spines["right"].set_color(GRID)
    ax1_r.spines["top"].set_color(GRID)
    ax1.set_xticks(x, labels)

    _style_axis(ax2, "Ryu Damage vs Enemy Hit (Zero 1-dmg Walls)", "", "Damage")
    ax2.plot(
        x, sub["p_phys"].to_numpy(), color="#34d399", marker="o", linewidth=2.2, label="Ryu Phys"
    )
    ax2.plot(
        x, sub["p_magic"].to_numpy(), color="#38bdf8", marker="o", linewidth=2.2, label="Ryu Magic"
    )
    ax2.plot(
        x, sub["e_hit"].to_numpy(), color="#f43f5e", marker="o", linewidth=2.2, label="Enemy Hit"
    )
    ax2.set_xticks(x, labels)
    ax2.legend(facecolor=PANEL, edgecolor=GRID, labelcolor=TEXT, fontsize=8.5)
    fig.suptitle(
        "Dragon Trials (-5 to +16) vs Myria Lv 50 (Balanced, Ryu, Modern RNG)",
        color=TEXT,
        fontsize=13,
        fontweight="bold",
        y=1.01,
    )
    _save_svg(fig, "sim_dragon_trials.svg")


def _plot_hit_evade_matrix(df: pl.DataFrame) -> None:
    sub = df.filter(pl.col("section") == "hit_evade")
    chars = ["Ryu", "Nina", "Garr", "Teepo", "Rei", "Momo", "Peco"]
    rng_modes = ["Legacy", "ModernFair", "LuckyAssisted", "ModernXoshiro"]
    x = np.arange(len(chars))
    w = 0.20

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10.6, 4.6))
    _style_axis(ax1, "Physical Hit Chance (%)", "", "Hit %")
    _style_axis(ax2, "Physical Evade Chance (%)", "", "Evade %")
    for idx, rm in enumerate(rng_modes):
        offset = (idx - 1.5) * w
        hits = [
            float(sub.filter((pl.col("character") == ch) & (pl.col("rng_mode") == rm))["p_hit"][0])
            for ch in chars
        ]
        evas = [
            float(sub.filter((pl.col("character") == ch) & (pl.col("rng_mode") == rm))["p_eva"][0])
            for ch in chars
        ]
        ax1.bar(x + offset, hits, width=w * 0.9, color=RNG_COLORS[rm], label=rm)
        ax2.bar(x + offset, evas, width=w * 0.9, color=RNG_COLORS[rm], label=rm)
    ax1.set_xticks(x, chars)
    ax2.set_xticks(x, chars)
    ax1.set_ylim(0, 108)
    ax2.set_ylim(0, 42)
    ax1.legend(facecolor=PANEL, edgecolor=GRID, labelcolor=TEXT, fontsize=8.5, loc="lower right")
    fig.suptitle(
        "Hit% and Evade% Matrix Across All 7 Characters (Myria Lv 50, Balanced, DT=0)",
        color=TEXT,
        fontsize=13,
        fontweight="bold",
        y=1.01,
    )
    _save_svg(fig, "sim_hit_evade_matrix.svg")


def _plot_recovery_dragons(df: pl.DataFrame) -> None:
    dragons = df.filter((pl.col("section") == "dragons") & (pl.col("form") != "Human"))
    rec = df.filter((pl.col("section") == "recovery") & (pl.col("level") == 50))

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10.2, 4.6))
    _style_axis(ax1, "Dragon Form Uptime Turns (Ryu Lv 50)", "", "Turns before Revert")
    dx = np.arange(dragons.height)
    turns = dragons["dragon_turns"].to_numpy()
    ax1.bar(dx, turns, width=0.58, color="#38bdf8", alpha=0.85)
    for i, val in enumerate(turns):
        ax1.text(i, float(val) + 1.5, str(int(val)), color=TEXT, ha="center", fontsize=8.5)
    ax1.set_xticks(dx, [f[:6] for f in dragons["form"].to_list()])

    _style_axis(ax2, "Restore Heal % of Max HP (vs 30% Floor)", "", "Heal % Max HP")
    rx = np.arange(rec.height)
    hpct = rec["heal_pct"].to_numpy()
    ax2.bar(rx, hpct, width=0.58, color="#34d399", alpha=0.85)
    ax2.axhline(30.0, color="#f59e0b", linestyle="--", linewidth=1.8, label="30% floor")
    for i, val in enumerate(hpct):
        ax2.text(i, float(val) + 2.0, f"{val:.0f}%", color=TEXT, ha="center", fontsize=8.5)
    ax2.set_xticks(rx, rec["character"].to_list())
    ax2.legend(facecolor=PANEL, edgecolor=GRID, labelcolor=TEXT, fontsize=8.5)
    fig.suptitle(
        "Dragon Form Uptime & Party Recovery (Lv 50, Balanced, DT=0)",
        color=TEXT,
        fontsize=13,
        fontweight="bold",
        y=1.01,
    )
    _save_svg(fig, "sim_recovery_dragons.svg")


def _plot_all_domains_heatmap(df: pl.DataFrame) -> None:
    sub = df.filter(
        (pl.col("section") == "all_domains") & (pl.col("level") == 50) & (pl.col("overdrive") == 0)
    )
    domains = [
        ("player_growth_pct", "Growth"),
        ("e_hp", "Enemy HP"),
        ("e_def", "Enemy DEF"),
        ("p_phys", "Phys Dmg"),
        ("p_magic", "Magic Dmg"),
        ("heal_amt", "Heal Spell"),
        ("item_dmg", "Item Dmg"),
        ("item_heal", "Item Heal"),
        ("weapon_eff_dmg", "Weapon Eff"),
        ("armor_eff_heal", "Armor Eff"),
        ("buff_delta", "Buff Step"),
        ("debuff_delta", "Debuff |d|"),
        ("p_hit", "Hit %"),
        ("p_eva", "Evade %"),
        ("status_hit", "Status %"),
        ("spell_crit_pct", "Spell Crit"),
        ("regen_amt", "Regen"),
        ("pct_hp_dmg", "PercentHp"),
    ]
    mat = np.zeros((len(domains), len(CURVE_ORDER)), dtype=np.float64)
    raw = np.zeros_like(mat)
    for ci, curve in enumerate(CURVE_ORDER):
        row = sub.filter(pl.col("curve") == curve)
        for ri, (col, _) in enumerate(domains):
            val = float(row[col][0])
            raw[ri, ci] = val
            mat[ri, ci] = abs(val)
    # Normalize each row relative to Classic = 1.00x
    base = np.where(mat[:, 0:1] == 0.0, 1.0, mat[:, 0:1])
    rel = mat / base

    fig, ax = plt.subplots(figsize=(9.8, 7.2))
    im = ax.imshow(rel, aspect="auto", cmap="viridis", vmin=0.90, vmax=1.55)
    ax.set_facecolor(PANEL)
    ax.set_xticks(np.arange(len(CURVE_ORDER)), CURVE_ORDER, color=TEXT, fontsize=10)
    ax.set_yticks(np.arange(len(domains)), [lbl for _, lbl in domains], color=TEXT, fontsize=9)
    for ri in range(len(domains)):
        for ci in range(len(CURVE_ORDER)):
            ax.text(
                ci,
                ri,
                f"{raw[ri, ci]:.0f} ({rel[ri, ci]:.2f}x)",
                ha="center",
                va="center",
                color=BG if rel[ri, ci] > 1.28 else TEXT,
                fontsize=7.2,
                fontweight="bold",
            )
    cbar = fig.colorbar(im, ax=ax, fraction=0.03, pad=0.02)
    cbar.set_label("Relative Multiplier vs Classic (1.00x)", color=MUTED, fontsize=9.5)
    cbar.ax.tick_params(colors=MUTED, labelsize=8.5)
    ax.set_title(
        "All-Domain Curve Comparison Heatmap (Ryu vs Myria Lv 50, Overdrive Off)",
        color=TEXT,
        fontsize=12.5,
        fontweight="bold",
        pad=12,
    )
    _save_svg(fig, "sim_all_domains_curves.svg")


def main() -> None:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    df = pl.read_csv(CSV_PATH)
    _plot_scaling_curves(df)
    _plot_dragon_trials(df)
    _plot_hit_evade_matrix(df)
    _plot_recovery_dragons(df)
    _plot_all_domains_heatmap(df)
    print("Generated 5 vector SVG charts in docs/assets/")


if __name__ == "__main__":
    main()
