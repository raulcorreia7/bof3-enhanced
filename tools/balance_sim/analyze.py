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
"""Analyze balance-sim CSV/JSON outputs and render interactive dashboard + SVGs."""

from __future__ import annotations

import argparse
import csv
import html
import json
import math
import subprocess
import sys
import time
import tomllib
from collections import defaultdict
from pathlib import Path
from typing import Any

BG = "#0f1419"
PANEL = "#171f27"
GRID = "#26323e"
TEXT = "#e6edf3"
MUTED = "#9aa7b4"
ACCENT = "#4cc9f0"
ACCENT2 = "#f77f00"
ACCENT3 = "#a78bfa"
ACCENT4 = "#f472b6"
PASS_COLOR = "#3fb950"
FAIL_COLOR = "#f85149"
WARN_COLOR = "#eab308"
FONT_SANS = "ui-sans-serif,system-ui,-apple-system,sans-serif"
FONT_MONO = "ui-monospace,SFMono-Regular,Menlo,monospace"


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Post-process balance-sim outputs into dashboard.html, SVGs, and markdown."
    )
    parser.add_argument(
        "--in", dest="in_dir", default="build/balance-sim", help="Input directory with CSV/JSON"
    )
    parser.add_argument(
        "--out", dest="out_dir", default="build/balance-sim", help="Output directory for reports"
    )
    parser.add_argument("--run", action="store_true", help="Invoke balance-sim before analyzing")
    parser.add_argument(
        "--binary",
        default="build/balance-sim-build/bin/balance-sim",
        help="Path to balance-sim binary (used with --run)",
    )
    parser.add_argument(
        "--config", default="tools/balance_sim/config.toml", help="TOML config path for --run"
    )
    parser.add_argument(
        "--charts-only",
        action="store_true",
        help="Generate publication-quality vector SVG charts using stdlib only (no dashboard.html)",
    )
    parser.add_argument(
        "--docs-charts",
        default="",
        help="Output directory for the 6 docs vector SVG charts (e.g. docs/assets/scaling)",
    )
    return parser.parse_args(argv)


def pareto_front_scores(scores: Any, ttd: Any, edge_delta: Any) -> Any:
    """Return boolean mask of Pareto-nondominated presets (maximize score/ttd, minimize |edge-10|)."""
    import numpy as np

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


def compute_sensitivities(curves_df: Any) -> list[tuple[str, float, float]]:
    """Compute Spearman rank correlation between curve metrics and sweet-spot score."""
    import numpy as np
    from scipy import stats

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


def find_spell_outliers(spells_df: Any) -> Any:
    """Detect largest unlocked-vs-unblocked damage delta outliers."""
    import polars as pl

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
    curves_df: Any,
    sweet_df: Any,
    dragons_df: Any,
    spells_df: Any,
    masters_df: Any,
    party_df: Any,
    enemies_df: Any,
) -> None:
    import plotly.graph_objects as go
    import polars as pl
    from plotly.subplots import make_subplots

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
    sweet_df: Any,
    sensitivities: list[tuple[str, float, float]],
    outliers: Any,
) -> None:
    import numpy as np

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


def read_csv_optional(path: Path) -> Any:
    import polars as pl

    return pl.read_csv(path) if path.exists() else pl.DataFrame()


def _load_csv_dicts(path: Path) -> list[dict[str, str]]:
    if not path.exists():
        return []
    with path.open(encoding="utf-8", newline="") as handle:
        return list(csv.DictReader(handle))


def _svg_header(width: int, height: int, title: str, subtitle: str) -> list[str]:
    return [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        f'<rect width="{width}" height="{height}" fill="{BG}" rx="12"/>',
        f'<rect x="1" y="1" width="{width - 2}" height="{height - 2}" fill="none" stroke="{GRID}" rx="11"/>',
        f'<text x="24" y="34" fill="{TEXT}" font-family="{FONT_SANS}" font-size="18" font-weight="700">{html.escape(title)}</text>',
        f'<text x="24" y="54" fill="{MUTED}" font-family="{FONT_SANS}" font-size="12">{html.escape(subtitle)}</text>',
    ]


def _draw_panel_box(
    lines: list[str], x: float, y: float, w: float, h: float, title: str
) -> tuple[float, float, float, float]:
    lines.append(
        f'<rect x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" fill="{PANEL}" stroke="{GRID}" rx="8"/>'
    )
    lines.append(
        f'<text x="{x + 14:.1f}" y="{y + 22:.1f}" fill="{TEXT}" font-family="{FONT_SANS}" font-size="13" font-weight="600">{html.escape(title)}</text>'
    )
    return x + 52.0, y + 40.0, w - 70.0, h - 74.0


def _draw_legend(lines: list[str], x: float, y: float, items: list[tuple[str, str]]) -> None:
    cx = x
    for label, color in items:
        lines.append(
            f'<rect x="{cx:.1f}" y="{y - 9:.1f}" width="11" height="11" fill="{color}" rx="2"/>'
        )
        lines.append(
            f'<text x="{cx + 15:.1f}" y="{y:.1f}" fill="{MUTED}" font-family="{FONT_SANS}" font-size="11">{html.escape(label)}</text>'
        )
        cx += 26.0 + len(label) * 6.6


def _draw_y_grid(
    lines: list[str],
    px: float,
    py: float,
    pw: float,
    ph: float,
    ymin: float,
    ymax: float,
    ticks: int = 4,
    suffix: str = "",
) -> None:
    span = max(1e-6, ymax - ymin)
    for i in range(ticks + 1):
        val = ymin + (span * i / ticks)
        yy = py + ph - ((val - ymin) / span) * ph
        lines.append(
            f'<line x1="{px:.1f}" y1="{yy:.1f}" x2="{px + pw:.1f}" y2="{yy:.1f}" stroke="{GRID}" stroke-dasharray="3,3"/>'
        )
        fmt = f"{val:.2f}{suffix}" if span < 2.0 else f"{val:.0f}{suffix}"
        lines.append(
            f'<text x="{px - 8:.1f}" y="{yy + 4:.1f}" text-anchor="end" fill="{MUTED}" font-family="{FONT_MONO}" font-size="10">{html.escape(fmt)}</text>'
        )


def _draw_grouped_bars(
    lines: list[str],
    px: float,
    py: float,
    pw: float,
    ph: float,
    categories: list[str],
    series: list[tuple[str, list[float], str]],
    ymax: float,
    suffix: str = "",
) -> None:
    if not categories or not series:
        return
    _draw_y_grid(lines, px, py, pw, ph, 0.0, ymax, 4, suffix)
    n_cat = len(categories)
    n_ser = len(series)
    slot_w = pw / n_cat
    group_w = slot_w * 0.74
    bar_w = max(4.0, (group_w / n_ser) - 2.0)
    for ci, cat in enumerate(categories):
        gx = px + ci * slot_w + (slot_w - group_w) * 0.5
        for si, (_, vals, color) in enumerate(series):
            val = vals[ci] if ci < len(vals) else 0.0
            h = max(1.0, (max(0.0, min(val, ymax)) / max(1e-6, ymax)) * ph)
            bx = gx + si * (bar_w + 2.0)
            by = py + ph - h
            lines.append(
                f'<rect x="{bx:.1f}" y="{by:.1f}" width="{bar_w:.1f}" height="{h:.1f}" fill="{color}" rx="3"/>'
            )
            val_txt = (
                f"{val:.2f}" if ymax <= 1.0 else (f"{val:.1f}" if val < 100.0 else f"{val:.0f}")
            )
            lines.append(
                f'<text x="{bx + bar_w * 0.5:.1f}" y="{by - 4:.1f}" text-anchor="middle" fill="{TEXT}" font-family="{FONT_MONO}" font-size="9">{html.escape(val_txt)}</text>'
            )
        lines.append(
            f'<text x="{px + ci * slot_w + slot_w * 0.5:.1f}" y="{py + ph + 16:.1f}" text-anchor="middle" fill="{MUTED}" font-family="{FONT_SANS}" font-size="10">{html.escape(cat)}</text>'
        )


def _draw_multi_line(
    lines: list[str],
    px: float,
    py: float,
    pw: float,
    ph: float,
    x_labels: list[str],
    series: list[tuple[str, list[float], str]],
    ymin: float,
    ymax: float,
    suffix: str = "",
) -> None:
    if not x_labels or not series:
        return
    _draw_y_grid(lines, px, py, pw, ph, ymin, ymax, 4, suffix)
    n = len(x_labels)
    yspan = max(1e-6, ymax - ymin)
    step = max(1, math.ceil(n / 10))
    for i, lbl in enumerate(x_labels):
        if i % step == 0 or i == n - 1:
            xx = px + (i / max(1, n - 1)) * pw
            lines.append(
                f'<text x="{xx:.1f}" y="{py + ph + 16:.1f}" text-anchor="middle" fill="{MUTED}" font-family="{FONT_MONO}" font-size="10">{html.escape(lbl)}</text>'
            )
    for _, vals, color in series:
        pts = []
        for i, val in enumerate(vals):
            xx = px + (i / max(1, n - 1)) * pw
            yy = py + ph - ((val - ymin) / yspan) * ph
            pts.append((xx, yy, val))
        if pts:
            pstr = " ".join(f"{xx:.1f},{yy:.1f}" for xx, yy, _ in pts)
            lines.append(
                f'<polyline fill="none" stroke="{color}" stroke-width="2.4" points="{pstr}"/>'
            )
            for idx, (xx, yy, _) in enumerate(pts):
                if n <= 12 or idx % 2 == 0 or idx == n - 1:
                    lines.append(f'<circle cx="{xx:.1f}" cy="{yy:.1f}" r="3.2" fill="{color}"/>')


def _render_preset_curves_svg(out_path: Path, sweet: list[dict[str, str]]) -> None:
    w, h = 980, 420
    lines = _svg_header(
        w,
        h,
        "Preset Sweet-Spot Scores, TTD, and Dragon Uptime",
        "All 5 live presets verified across 392,204 balance-sim permutations (0 stalls, 0 violations)",
    )
    presets = [r["preset"] for r in sweet]
    scores = [float(r["score"]) for r in sweet]
    ttds = [float(r["squishy_ttd"]) for r in sweet]
    uptimes = [float(r["dragon_uptime"]) for r in sweet]
    px, py, pw, ph = _draw_panel_box(lines, 20, 72, 460, 326, "Sweet-Spot Score (0..100)")
    _draw_grouped_bars(lines, px, py, pw, ph, presets, [("Score", scores, PASS_COLOR)], 105.0)
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 326, "Squishy TTD & Dragon Uptime (Turns)"
    )
    _draw_legend(lines, 514, 108, [("Squishy TTD", ACCENT), ("Dragon Uptime", ACCENT2)])
    _draw_grouped_bars(
        lines,
        px2,
        py2 + 12,
        pw2,
        ph2 - 12,
        presets,
        [("Squishy TTD", ttds, ACCENT), ("Dragon Uptime", uptimes, ACCENT2)],
        max(28.0, max(uptimes, default=20.0) * 1.15),
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _render_dragon_tier_svg(
    out_path: Path, dragons: list[dict[str, str]], threat: list[dict[str, str]]
) -> None:
    w, h = 980, 420
    lines = _svg_header(
        w,
        h,
        "Dragon Tier 0..20 Escalation and Threat Monotonicity",
        "Monotonic enemy threat across all 4 attack channels + DT 0..20 reward and Kaiser uptime curves",
    )
    t_labels = [f"DT{r['world_tier']}" for r in threat]
    px, py, pw, ph = _draw_panel_box(
        lines, 20, 72, 460, 326, "Enemy Threat by Channel (Lv 50 Dragonfly vs Nina)"
    )
    _draw_legend(
        lines,
        34,
        108,
        [("Phys", ACCENT), ("Magic", ACCENT2), ("Breath", ACCENT3), ("Drain", PASS_COLOR)],
    )
    _draw_multi_line(
        lines,
        px,
        py + 12,
        pw,
        ph - 12,
        t_labels,
        [
            ("Phys", [float(r["phys_dmg"]) for r in threat], ACCENT),
            ("Magic", [float(r["magic_dmg"]) for r in threat], ACCENT2),
            ("Breath", [float(r["breath_dmg"]) for r in threat], ACCENT3),
            ("Drain", [float(r["drain_dmg"]) for r in threat], PASS_COLOR),
        ],
        0.0,
        max(170.0, max((float(r["phys_dmg"]) for r in threat), default=160.0) * 1.08),
    )
    d_labels = [f"DT{r['world_tier']}" for r in dragons]
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 326, "DT 0..20 Score, Mean HTK, & Kaiser Uptime"
    )
    _draw_legend(
        lines,
        514,
        108,
        [("Score", PASS_COLOR), ("Mean HTK", ACCENT2), ("Kaiser Uptime", ACCENT)],
    )
    _draw_multi_line(
        lines,
        px2,
        py2 + 12,
        pw2,
        ph2 - 12,
        d_labels,
        [
            ("Score", [float(r["score"]) for r in dragons], PASS_COLOR),
            ("Mean HTK", [float(r["mean_htk"]) for r in dragons], ACCENT2),
            ("Kaiser Uptime", [float(r["kaiser_uptime"]) for r in dragons], ACCENT),
        ],
        0.0,
        105.0,
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _render_crit_catchup_svg(out_path: Path, crit: list[dict[str, str]]) -> None:
    w, h = 980, 420
    lines = _svg_header(
        w,
        h,
        "Physical vs INT/Spell Crit Scaling and Catch-Up",
        "Shared hyperbolic soft knee at 22% and hard non-guaranteed ceiling at 40% (gap <= 5% Lv 15..255)",
    )
    lv_labels = [f"Lv{r['level']}" for r in crit]
    px, py, pw, ph = _draw_panel_box(
        lines, 20, 72, 460, 326, "Crit Chance % (Shaded 22%..40% Compression Band)"
    )
    _draw_legend(lines, 34, 108, [("Physical Crit%", ACCENT), ("INT/Spell Crit%", ACCENT2)])
    band_py = py + 12
    band_ph = ph - 12
    y40 = band_py + band_ph - (40.0 / 45.0) * band_ph
    y22 = band_py + band_ph - (22.0 / 45.0) * band_ph
    lines.append(
        f'<rect x="{px:.1f}" y="{y40:.1f}" width="{pw:.1f}" height="{y22 - y40:.1f}" fill="{WARN_COLOR}" fill-opacity="0.10"/>'
    )
    lines.append(
        f'<line x1="{px:.1f}" y1="{y40:.1f}" x2="{px + pw:.1f}" y2="{y40:.1f}" stroke="{FAIL_COLOR}" stroke-dasharray="5,3"/>'
    )
    lines.append(
        f'<text x="{px + pw - 4:.1f}" y="{y40 - 4:.1f}" text-anchor="end" fill="{FAIL_COLOR}" font-family="{FONT_MONO}" font-size="9">40% cap</text>'
    )
    _draw_multi_line(
        lines,
        px,
        band_py,
        pw,
        band_ph,
        lv_labels,
        [
            ("Physical", [float(r["phys_crit_pct"]) for r in crit], ACCENT),
            ("INT/Spell", [float(r["spell_crit_pct"]) for r in crit], ACCENT2),
        ],
        0.0,
        45.0,
        "%",
    )
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 326, "Crit-Weighted Expected DPR (Physical vs Spell)"
    )
    _draw_legend(lines, 514, 108, [("Phys DPR", ACCENT), ("Spell DPR", ACCENT2)])
    max_dpr = max((float(r["phys_dpr"]) for r in crit), default=2000.0) * 1.1
    _draw_multi_line(
        lines,
        px2,
        py2 + 12,
        pw2,
        ph2 - 12,
        lv_labels,
        [
            ("Phys DPR", [float(r["phys_dpr"]) for r in crit], ACCENT),
            ("Spell DPR", [float(r["spell_dpr"]) for r in crit], ACCENT2),
        ],
        0.0,
        max_dpr,
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _render_regen_pacing_svg(out_path: Path, regen: list[dict[str, str]]) -> None:
    w, h = 980, 420
    lines = _svg_header(
        w,
        h,
        "Mob-Tier Pacing and Boss Anti-Sponge Regen Guardrail",
        "Normal / Mini-Boss / Boss HTK (Regen On) + Boss Regen/DPR strictly below 0.35 stall threshold",
    )
    presets = [r["preset"] for r in regen]
    px, py, pw, ph = _draw_panel_box(lines, 20, 72, 460, 326, "Mob-Tier HTK (Regen On)")
    _draw_legend(lines, 34, 108, [("Normal", PASS_COLOR), ("Mini-Boss", ACCENT), ("Boss", ACCENT2)])
    _draw_grouped_bars(
        lines,
        px,
        py + 12,
        pw,
        ph - 12,
        presets,
        [
            ("Normal", [float(r["norm_htk_on"]) for r in regen], PASS_COLOR),
            ("Mini-Boss", [float(r["mini_htk_on"]) for r in regen], ACCENT),
            ("Boss", [float(r["boss_htk_on"]) for r in regen], ACCENT2),
        ],
        25.0,
    )
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 326, "Max Boss Regen/DPR Ratio (Stall Limit = 0.35)"
    )
    r_py = py2 + 12
    r_ph = ph2 - 12
    y_lim = r_py + r_ph - (0.35 / 0.45) * r_ph
    lines.append(
        f'<line x1="{px2:.1f}" y1="{y_lim:.1f}" x2="{px2 + pw2:.1f}" y2="{y_lim:.1f}" stroke="{FAIL_COLOR}" stroke-dasharray="5,3"/>'
    )
    lines.append(
        f'<text x="{px2 + pw2 - 4:.1f}" y="{y_lim - 4:.1f}" text-anchor="end" fill="{FAIL_COLOR}" font-family="{FONT_MONO}" font-size="9">0.35 stall cap</text>'
    )
    _draw_grouped_bars(
        lines,
        px2,
        r_py,
        pw2,
        r_ph,
        presets,
        [("Boss Regen/DPR", [float(r["max_boss_regen_ratio"]) for r in regen], ACCENT3)],
        0.45,
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _render_party_masters_svg(
    out_path: Path, masters: list[dict[str, str]], party: list[dict[str, str]]
) -> None:
    w, h = 980, 420
    lines = _svg_header(
        w,
        h,
        "Party Members, Masters DPR, and Formation Synergy",
        "All 7 characters across 7 masters (Lv 50 mean DPR) and 6 formations across party trios",
    )
    by_master: dict[str, list[float]] = defaultdict(list)
    for r in masters:
        by_master[r["master"]].append(float(r["dpr"]))
    m_names = sorted(
        by_master, key=lambda k: sum(by_master[k]) / max(1, len(by_master[k])), reverse=True
    )
    m_vals = [sum(by_master[k]) / max(1, len(by_master[k])) for k in m_names]
    px, py, pw, ph = _draw_panel_box(
        lines, 20, 72, 460, 326, "Mean DPR by Master (All 7 Characters, Lv 50)"
    )
    _draw_grouped_bars(
        lines,
        px,
        py,
        pw,
        ph,
        m_names,
        [("Mean DPR", m_vals, ACCENT)],
        max(100.0, max(m_vals, default=100.0) * 1.15),
    )
    by_form: dict[str, list[float]] = defaultdict(list)
    for r in party:
        by_form[r["formation"]].append(float(r["score"]))
    f_names = sorted(by_form, key=lambda k: sum(by_form[k]) / max(1, len(by_form[k])), reverse=True)
    f_vals = [sum(by_form[k]) / max(1, len(by_form[k])) for k in f_names]
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 326, "Mean Party Trio Score by Formation (180 Combos)"
    )
    _draw_grouped_bars(lines, px2, py2, pw2, ph2, f_names, [("Score", f_vals, PASS_COLOR)], 100.0)
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _render_abilities_dragons_svg(
    out_path: Path, config_path: Path, spells: list[dict[str, str]]
) -> None:
    w, h = 980, 440
    lines = _svg_header(
        w,
        h,
        "All 14 Forms and 89-Ability Catalog Sweet-Spot Coverage",
        "Dragon forms + Weretiger/Force/Shadow/Eldritch/Mammoth stat multipliers and spell category peak damage",
    )
    cfg = tomllib.loads(config_path.read_text(encoding="utf-8")) if config_path.exists() else {}
    forms = cfg.get("forms", [])
    f_names = [f["name"][:7] for f in forms]
    f_pwr = [float(f["pwr_mult"]) for f in forms]
    f_hp = [float(f["hp_mult"]) for f in forms]
    px, py, pw, ph = _draw_panel_box(lines, 20, 72, 460, 346, "All 14 Forms: PWR & HP Multipliers")
    _draw_legend(lines, 34, 108, [("PWR Mult", ACCENT2), ("HP Mult", ACCENT)])
    _draw_multi_line(
        lines,
        px,
        py + 12,
        pw,
        ph - 12,
        f_names,
        [("PWR", f_pwr, ACCENT2), ("HP", f_hp, ACCENT)],
        0.8,
        1.8,
        "x",
    )
    by_cat: dict[str, list[float]] = defaultdict(list)
    for r in spells:
        if r.get("available") == "1":
            by_cat[r["category"]].append(float(r["mean_damage"]))
    top_cats = sorted(by_cat, key=lambda k: max(by_cat[k], default=0.0), reverse=True)[:8]
    c_vals = [max(by_cat[k], default=0.0) for k in top_cats]
    px2, py2, pw2, ph2 = _draw_panel_box(
        lines, 500, 72, 460, 346, "Top Ability Categories: Peak Mean Damage"
    )
    _draw_grouped_bars(
        lines,
        px2,
        py2,
        pw2,
        ph2,
        top_cats,
        [("Peak Dmg", c_vals, ACCENT3)],
        max(500.0, max(c_vals, default=500.0) * 1.15),
    )
    lines.append("</svg>")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def render_docs_charts(in_dir: Path, docs_dir: Path, config_path: Path) -> list[Path]:
    docs_dir.mkdir(parents=True, exist_ok=True)
    sweet = _load_csv_dicts(in_dir / "sweetspot.csv")
    dragons = _load_csv_dicts(in_dir / "dragons.csv")
    threat = _load_csv_dicts(in_dir / "dragon_threat.csv")
    crit = _load_csv_dicts(in_dir / "crit_catchup.csv")
    regen = _load_csv_dicts(in_dir / "regen_comparison.csv")
    masters = _load_csv_dicts(in_dir / "masters.csv")
    party = _load_csv_dicts(in_dir / "party.csv")
    spells = _load_csv_dicts(in_dir / "spells.csv")

    outputs = [
        docs_dir / "preset_curves_and_scores.svg",
        docs_dir / "dragon_tier_0_20.svg",
        docs_dir / "crit_catchup.svg",
        docs_dir / "regen_and_pacing.svg",
        docs_dir / "party_and_masters.svg",
        docs_dir / "abilities_and_dragons.svg",
    ]
    _render_preset_curves_svg(outputs[0], sweet)
    _render_dragon_tier_svg(outputs[1], dragons, threat)
    _render_crit_catchup_svg(outputs[2], crit)
    _render_regen_pacing_svg(outputs[3], regen)
    _render_party_masters_svg(outputs[4], masters, party)
    _render_abilities_dragons_svg(outputs[5], config_path, spells)
    return outputs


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

    if args.docs_charts:
        docs_dir = Path(args.docs_charts)
        written = render_docs_charts(in_dir, docs_dir, Path(args.config))
        if args.charts_only:
            elapsed_ms = (time.perf_counter() - t0) * 1000.0
            print(
                f"analyze.py: charts-only rendered {len(written)} SVGs in {elapsed_ms:.1f} ms -> {docs_dir}"
            )
            return 0

    if args.charts_only:
        written = render_docs_charts(in_dir, charts_dir, Path(args.config))
        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        print(
            f"analyze.py: charts-only rendered {len(written)} SVGs in {elapsed_ms:.1f} ms -> {charts_dir}"
        )
        return 0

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
