#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.12"
# dependencies = [
#     "polars>=1.0",
#     "numpy>=2.0",
#     "scipy>=1.13",
#     "plotly>=5.24",
# ]
# ///
"""Analyze bof3-balance-sim CSV/JSON outputs and render interactive dashboard + SVGs."""

from __future__ import annotations

import argparse
import html
import json
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np
import plotly.graph_objects as go
import polars as pl
from plotly.subplots import make_subplots
from scipy import stats

BG = "#0f1419"
PANEL = "#171f27"
GRID = "#26323e"
TEXT = "#e6edf3"
MUTED = "#9aa7b4"
ACCENT = "#4cc9f0"
ACCENT2 = "#f77f00"
PASS_COLOR = "#3fb950"
FAIL_COLOR = "#f85149"


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Post-process bof3-balance-sim outputs into dashboard.html, SVGs, and markdown."
    )
    parser.add_argument(
        "--in", dest="in_dir", default="build/balance-sim", help="Input directory with CSV/JSON"
    )
    parser.add_argument(
        "--out", dest="out_dir", default="build/balance-sim", help="Output directory for reports"
    )
    parser.add_argument(
        "--run", action="store_true", help="Invoke bof3-balance-sim before analyzing"
    )
    parser.add_argument(
        "--binary",
        default="build/balance-sim-build/bin/bof3-balance-sim",
        help="Path to bof3-balance-sim binary (used with --run)",
    )
    parser.add_argument(
        "--config", default="tools/balance_sim/config.toml", help="TOML config path for --run"
    )
    return parser.parse_args(argv)


def pareto_front_scores(scores: np.ndarray, ttd: np.ndarray, edge_delta: np.ndarray) -> np.ndarray:
    """Return boolean mask of Pareto-nondominated presets (maximize score/ttd, minimize |edge-10|)."""
    n = len(scores)
    mask = np.ones(n, dtype=bool)
    for i in range(n):
        for j in range(n):
            if i == j:
                continue
            better_or_eq = (
                scores[j] >= scores[i] and ttd[j] >= ttd[i] and edge_delta[j] <= edge_delta[i]
            )
            strictly_better = (
                scores[j] > scores[i] or ttd[j] > ttd[i] or edge_delta[j] < edge_delta[i]
            )
            if better_or_eq and strictly_better:
                mask[i] = False
                break
    return mask


def compute_sensitivities(curves_df: pl.DataFrame) -> list[tuple[str, float, float]]:
    """Compute Spearman rank correlation between curve metrics and sweet-spot score."""
    if curves_df.is_empty() or curves_df.height < 3:
        return []
    score = curves_df["score"].to_numpy()
    metrics = ("mean_htk", "mean_ttd", "p50_dmg", "p95_dmg", "mean_heal_pct", "edge_pct")
    ranked: list[tuple[str, float, float]] = []
    for col in metrics:
        if col not in curves_df.columns:
            continue
        vals = curves_df[col].to_numpy()
        if np.all(vals == vals[0]):
            continue
        res = stats.spearmanr(vals, score)
        rho = float(np.nan_to_num(res.statistic, nan=0.0))
        pval = float(np.nan_to_num(res.pvalue, nan=1.0))
        ranked.append((col, rho, pval))
    ranked.sort(key=lambda item: abs(item[1]), reverse=True)
    return ranked


def find_spell_outliers(spells_df: pl.DataFrame) -> pl.DataFrame:
    """Detect largest unlocked-vs-unblocked damage delta outliers."""
    if spells_df.is_empty():
        return pl.DataFrame()
    grouped = (
        spells_df.filter(pl.col("available") == 1)
        .group_by(["spell", "level"])
        .agg(
            pl.col("mean_damage").max().alias("mean_dmg"),
            pl.col("max_damage").max().alias("max_dmg"),
            pl.col("unblocked").min().alias("min_unblocked"),
        )
        .with_columns((pl.col("max_dmg") / pl.max_horizontal(pl.col("mean_dmg"), 1)).alias("ratio"))
        .sort("max_dmg", descending=True)
        .head(12)
    )
    return grouped


def write_bar_svg(
    out_path: Path, title: str, labels: list[str], values: list[float], unit: str, color: str
) -> None:
    """Write a clean dark-themed horizontal bar SVG with zero external image libraries."""
    width = 760
    row_h = 30
    top = 54
    left = 155
    right = 90
    height = top + max(1, len(labels)) * row_h + 24
    max_val = max((abs(v) for v in values), default=1.0) or 1.0
    chart_w = width - left - right
    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        f'<rect width="{width}" height="{height}" fill="{BG}" rx="10"/>',
        f'<text x="20" y="32" fill="{TEXT}" font-family="ui-sans-serif,system-ui,sans-serif" font-size="16" font-weight="600">{html.escape(title)}</text>',
    ]
    for idx, (label, val) in enumerate(zip(labels, values, strict=False)):
        y = top + idx * row_h
        bar_w = max(2.0, (abs(val) / max_val) * chart_w)
        bar_col = color if val >= 0 else FAIL_COLOR
        lines.append(
            f'<text x="{left - 10}" y="{y + 17}" text-anchor="end" fill="{MUTED}" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">{html.escape(label)}</text>'
        )
        lines.append(
            f'<rect x="{left}" y="{y + 4}" width="{chart_w}" height="18" fill="{PANEL}" rx="4"/>'
        )
        lines.append(
            f'<rect x="{left}" y="{y + 4}" width="{bar_w:.1f}" height="18" fill="{bar_col}" rx="4"/>'
        )
        lines.append(
            f'<text x="{left + chart_w + 8}" y="{y + 17}" fill="{TEXT}" font-family="ui-monospace,monospace" font-size="11">{val:.2f}{html.escape(unit)}</text>'
        )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_line_svg(
    out_path: Path, title: str, xs: list[float], ys: list[float], x_label: str, y_label: str
) -> None:
    """Write a clean dark-themed line SVG chart."""
    width = 760
    height = 300
    pad_l, pad_r, pad_t, pad_b = 64, 28, 50, 44
    cw = width - pad_l - pad_r
    ch = height - pad_t - pad_b
    xmin, xmax = (min(xs), max(xs)) if xs else (0.0, 1.0)
    ymin, ymax = (min(ys), max(ys)) if ys else (0.0, 1.0)
    xspan = max(1e-6, xmax - xmin)
    yspan = max(1e-6, ymax - ymin)
    pts = [
        f"{pad_l + ((x - xmin) / xspan) * cw:.1f},{pad_t + ch - ((y - ymin) / yspan) * ch:.1f}"
        for x, y in zip(xs, ys, strict=False)
    ]
    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        f'<rect width="{width}" height="{height}" fill="{BG}" rx="10"/>',
        f'<text x="20" y="30" fill="{TEXT}" font-family="ui-sans-serif,system-ui,sans-serif" font-size="16" font-weight="600">{html.escape(title)}</text>',
        f'<rect x="{pad_l}" y="{pad_t}" width="{cw}" height="{ch}" fill="{PANEL}" stroke="{GRID}"/>',
    ]
    if pts:
        lines.append(
            f'<polyline fill="none" stroke="{ACCENT}" stroke-width="2.5" points="{" ".join(pts)}"/>'
        )
        for p in pts:
            cx, cy = p.split(",")
            lines.append(f'<circle cx="{cx}" cy="{cy}" r="3.5" fill="{ACCENT2}"/>')
    lines.append(
        f'<text x="{pad_l + cw / 2:.1f}" y="{height - 12}" text-anchor="middle" fill="{MUTED}" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">{html.escape(x_label)}</text>'
    )
    lines.append(
        f'<text x="16" y="{pad_t + ch / 2:.1f}" transform="rotate(-90 16 {pad_t + ch / 2:.1f})" text-anchor="middle" fill="{MUTED}" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">{html.escape(y_label)}</text>'
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def build_dashboard(
    out_path: Path,
    curves_df: pl.DataFrame,
    sweet_df: pl.DataFrame,
    dragons_df: pl.DataFrame,
    spells_df: pl.DataFrame,
    masters_df: pl.DataFrame,
    party_df: pl.DataFrame,
    enemies_df: pl.DataFrame,
) -> None:
    fig = make_subplots(
        rows=4,
        cols=2,
        subplot_titles=(
            "Curve Balance Edge vs Classic (%)",
            "Preset Sweet-Spot Scores",
            "Dragon Trial Sweet-Spot Score",
            "Dragon Trial Kaiser AP Uptime (Turns)",
            "Spell Damage Outliers (Top 12)",
            "Master Build DPR Spread (Lv 50)",
            "Party Trio & Formation Scores",
            "Enemy Scaled HP (Lv 50 vs Lv 99)",
        ),
        vertical_spacing=0.09,
        horizontal_spacing=0.08,
    )
    if not curves_df.is_empty():
        fig.add_trace(
            go.Bar(
                x=curves_df["name"].to_list(),
                y=curves_df["edge_pct"].to_list(),
                name="Edge %",
                marker_color=ACCENT,
            ),
            row=1,
            col=1,
        )
    if not sweet_df.is_empty():
        colors = [PASS_COLOR if p == "PASS" else FAIL_COLOR for p in sweet_df["pass"].to_list()]
        fig.add_trace(
            go.Bar(
                x=sweet_df["preset"].to_list(),
                y=sweet_df["score"].to_list(),
                name="Preset Score",
                marker_color=colors,
            ),
            row=1,
            col=2,
        )
    if not dragons_df.is_empty():
        fig.add_trace(
            go.Scatter(
                x=dragons_df["world_tier"].to_list(),
                y=dragons_df["score"].to_list(),
                mode="lines+markers",
                name="DT Score",
                line={"color": ACCENT},
            ),
            row=2,
            col=1,
        )
        fig.add_trace(
            go.Bar(
                x=dragons_df["world_tier"].to_list(),
                y=dragons_df["kaiser_uptime"].to_list(),
                name="Kaiser Uptime",
                marker_color=ACCENT2,
            ),
            row=2,
            col=2,
        )
    if not spells_df.is_empty():
        outliers = find_spell_outliers(spells_df)
        if not outliers.is_empty():
            labels = [
                f"{sp} L{lv}"
                for sp, lv in zip(
                    outliers["spell"].to_list(), outliers["level"].to_list(), strict=False
                )
            ]
            fig.add_trace(
                go.Bar(
                    x=labels,
                    y=outliers["max_dmg"].to_list(),
                    name="Max Spell Dmg",
                    marker_color=ACCENT2,
                ),
                row=3,
                col=1,
            )
    if not masters_df.is_empty():
        agg = (
            masters_df.group_by("master")
            .agg(pl.col("dpr").mean().alias("mean_dpr"))
            .sort("mean_dpr", descending=True)
        )
        fig.add_trace(
            go.Bar(
                x=agg["master"].to_list(),
                y=agg["mean_dpr"].to_list(),
                name="Master DPR",
                marker_color=ACCENT,
            ),
            row=3,
            col=2,
        )
    if not party_df.is_empty():
        agg = (
            party_df.group_by("formation")
            .agg(pl.col("score").mean().alias("mean_score"))
            .sort("mean_score", descending=True)
        )
        fig.add_trace(
            go.Bar(
                x=agg["formation"].to_list(),
                y=agg["mean_score"].to_list(),
                name="Formation Score",
                marker_color=PASS_COLOR,
            ),
            row=4,
            col=1,
        )
    if not enemies_df.is_empty():
        top_e = enemies_df.sort("hp_lv99", descending=True).head(12)
        fig.add_trace(
            go.Bar(
                x=top_e["name"].to_list(),
                y=top_e["hp_lv50"].to_list(),
                name="HP Lv50",
                marker_color=ACCENT,
            ),
            row=4,
            col=2,
        )
        fig.add_trace(
            go.Bar(
                x=top_e["name"].to_list(),
                y=top_e["hp_lv99"].to_list(),
                name="HP Lv99",
                marker_color=ACCENT2,
            ),
            row=4,
            col=2,
        )
    fig.update_layout(
        title="BOF3 Balance Simulator Dashboard",
        template="plotly_dark",
        paper_bgcolor=BG,
        plot_bgcolor=PANEL,
        height=1500,
        barmode="group",
        showlegend=True,
    )
    fig.write_html(str(out_path), include_plotlyjs="cdn", full_html=True)


def write_tuning_summary(
    out_path: Path,
    summary: dict[str, Any],
    sweet_df: pl.DataFrame,
    sensitivities: list[tuple[str, float, float]],
    outliers: pl.DataFrame,
) -> None:
    lines = [
        "# BOF3 Balance Tuning Summary",
        "",
        f"- Engine permutations: {summary.get('permutations', 0)}",
        f"- C++23 sweep time: {summary.get('elapsed_ms', 0.0):.2f} ms",
        f"- Guardrails: {'PASS' if summary.get('all_guardrails_pass') else 'FAIL'}",
        "",
        "## Pareto Sweet-Spot Frontier",
        "",
        "| Preset | Curve | Edge % | Score | Squishy TTD | Dragon Uptime | Status | Pareto |",
        "| --- | --- | ---: | ---: | ---: | ---: | --- | --- |",
    ]
    if not sweet_df.is_empty():
        scores = sweet_df["score"].to_numpy()
        ttd = sweet_df["squishy_ttd"].to_numpy()
        edge_delta = np.abs(sweet_df["edge_pct"].to_numpy() - 10.0)
        pareto = pareto_front_scores(scores, ttd, edge_delta)
        for idx, row in enumerate(sweet_df.iter_rows(named=True)):
            lines.append(
                f"| {row['preset']} | {row['curve_name']} | {row['edge_pct']:.2f} | {row['score']:.2f} | "
                f"{row['squishy_ttd']:.2f} | {row['dragon_uptime']} | {row['pass']} | {'YES' if pareto[idx] else 'NO'} |"
            )
    lines.extend(["", "## Metric Sensitivity vs Sweet-Spot Score (Spearman)", ""])
    lines.append("| Metric | Spearman rho | p-value |")
    lines.append("| --- | ---: | ---: |")
    for name, rho, pval in sensitivities:
        lines.append(f"| `{name}` | {rho:+.3f} | {pval:.3f} |")
    if not outliers.is_empty():
        lines.extend(["", "## Top Unlocked-vs-Unblocked Spell Outliers", ""])
        lines.append("| Spell | Level | Mean Dmg | Max Dmg | Unblocked Flag |")
        lines.append("| --- | ---: | ---: | ---: | ---: |")
        for row in outliers.iter_rows(named=True):
            lines.append(
                f"| {row['spell']} | {row['level']} | {row['mean_dmg']} | {row['max_dmg']} | {row['min_unblocked']} |"
            )
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def read_csv_optional(path: Path) -> pl.DataFrame:
    return pl.read_csv(path) if path.exists() else pl.DataFrame()


def main(argv: list[str] | None = None) -> int:
    t0 = time.perf_counter()
    args = parse_args(argv)
    in_dir = Path(args.in_dir)
    out_dir = Path(args.out_dir)
    charts_dir = out_dir / "charts"
    charts_dir.mkdir(parents=True, exist_ok=True)

    if args.run:
        cmd = [args.binary, "--config", args.config, "--out", str(in_dir)]
        subprocess.run(cmd, check=True)

    summary_path = in_dir / "summary.json"
    summary: dict[str, Any] = (
        json.loads(summary_path.read_text(encoding="utf-8")) if summary_path.exists() else {}
    )
    curves_df = read_csv_optional(in_dir / "curves.csv")
    sweet_df = read_csv_optional(in_dir / "sweetspot.csv")
    dragons_df = read_csv_optional(in_dir / "dragons.csv")
    spells_df = read_csv_optional(in_dir / "spells.csv")
    masters_df = read_csv_optional(in_dir / "masters.csv")
    party_df = read_csv_optional(in_dir / "party.csv")
    enemies_df = read_csv_optional(in_dir / "enemies.csv")

    sensitivities = compute_sensitivities(curves_df)
    outliers = find_spell_outliers(spells_df)

    build_dashboard(
        out_dir / "dashboard.html",
        curves_df,
        sweet_df,
        dragons_df,
        spells_df,
        masters_df,
        party_df,
        enemies_df,
    )
    if not curves_df.is_empty():
        write_bar_svg(
            charts_dir / "curve_edge.svg",
            "Curve Balance Edge vs Classic (%)",
            curves_df["name"].to_list(),
            curves_df["edge_pct"].to_list(),
            "%",
            ACCENT,
        )
    if not sweet_df.is_empty():
        write_bar_svg(
            charts_dir / "preset_scores.svg",
            "Preset Sweet-Spot Scores",
            sweet_df["preset"].to_list(),
            sweet_df["score"].to_list(),
            "",
            PASS_COLOR,
        )
    if not dragons_df.is_empty():
        write_line_svg(
            charts_dir / "dragon_trial_scores.svg",
            "Dragon Trial Sweet-Spot Score",
            [float(x) for x in dragons_df["world_tier"].to_list()],
            [float(y) for y in dragons_df["score"].to_list()],
            "Dragon Trial Tier",
            "Sweet-Spot Score",
        )
    write_tuning_summary(out_dir / "tuning_summary.md", summary, sweet_df, sensitivities, outliers)

    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    print(f"analyze.py: elapsed_ms={elapsed_ms:.1f} out={out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
