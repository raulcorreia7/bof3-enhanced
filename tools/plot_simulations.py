"""Generate pure-stdlib SVG charts from docs/simulations/scaling_matrix.csv."""

from __future__ import annotations

import csv
import html
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CSV_PATH = ROOT / "docs" / "simulations" / "scaling_matrix.csv"
ASSETS_DIR = ROOT / "docs" / "assets"

BG = "#0f172a"
PANEL = "#1e293b"
GRID = "#334155"
TEXT = "#e2e8f0"
MUTED = "#94a3b8"

CURVE_COLORS = {
    "Classic": "#94a3b8",
    "Balanced": "#38bdf8",
    "Dynamic": "#34d399",
    "Tactical": "#f59e0b",
    "Overdrive": "#f43f5e",
}

RNG_COLORS = {
    "Original": "#64748b",
    "Modern": "#38bdf8",
    "Lucky": "#34d399",
}


def _svg_open(width: int, height: int, title: str, subtitle: str) -> list[str]:
    return [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" role="img" aria-label="{html.escape(title)}">',
        "<style>text{font-family:ui-sans-serif,system-ui,-apple-system,sans-serif;}</style>",
        f'<rect width="{width}" height="{height}" rx="12" fill="{BG}"/>',
        f'<text x="32" y="38" fill="{TEXT}" font-size="20" font-weight="700">'
        f"{html.escape(title)}</text>",
        f'<text x="32" y="60" fill="{MUTED}" font-size="12.5">{html.escape(subtitle)}</text>',
    ]


def _load_sections() -> dict[str, list[dict[str, str]]]:
    sections: dict[str, list[dict[str, str]]] = {}
    with CSV_PATH.open(newline="", encoding="utf-8") as fh:
        for row in csv.DictReader(fh):
            sections.setdefault(row["section"], []).append(row)
    return sections


def _write_scaling_curves(rows: list[dict[str, str]]) -> None:
    width, height = 960, 480
    x0, y0, pw, ph = 72, 92, 720, 324
    levels = sorted({int(r["level"]) for r in rows})
    level_idx = {lv: i for i, lv in enumerate(levels)}
    max_htk = max(float(r["p_htk"]) for r in rows)
    y_max = max(25.0, ((int(max_htk) // 5) + 1) * 5.0)

    def px(lv: int) -> float:
        return x0 + (level_idx[lv] / max(1, len(levels) - 1)) * pw

    def py(val: float) -> float:
        return y0 + ph - (val / y_max) * ph

    out = _svg_open(
        width,
        height,
        "Scaling Curves vs Myria (Lv 3 to 255)",
        "Ryu with exact retail g_LevelGrowth + gear, Tiered Bosses, Modern RNG, DT=0. "
        "Solid: Overdrive Off, Dashed: Overdrive On.",
    )
    out.append(f'<rect x="{x0}" y="{y0}" width="{pw}" height="{ph}" rx="6" fill="{PANEL}"/>')

    for tick in range(0, int(y_max) + 1, 5):
        yy = py(float(tick))
        out.append(f'<line x1="{x0}" y1="{yy:.1f}" x2="{x0 + pw}" y2="{yy:.1f}" stroke="{GRID}"/>')
        out.append(
            f'<text x="{x0 - 10}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="11" '
            f'text-anchor="end">{tick}h</text>'
        )
    for lv in levels:
        xx = px(lv)
        out.append(
            f'<line x1="{xx:.1f}" y1="{y0}" x2="{xx:.1f}" y2="{y0 + ph}" stroke="{GRID}" '
            'stroke-opacity="0.45"/>'
        )
        out.append(
            f'<text x="{xx:.1f}" y="{y0 + ph + 20}" fill="{MUTED}" font-size="11" '
            f'text-anchor="middle">{lv}</text>'
        )
    out.append(
        f'<text x="{x0 + pw / 2:.1f}" y="{height - 20}" fill="{MUTED}" font-size="12" '
        f'text-anchor="middle">Party / Enemy Level Checkpoint</text>'
    )
    out.append(
        f'<text x="20" y="{y0 + ph / 2:.1f}" fill="{MUTED}" font-size="12" text-anchor="middle" '
        f'transform="rotate(-90 20 {y0 + ph / 2:.1f})">Hits to Kill (P -&gt; Myria)</text>'
    )

    series: dict[tuple[str, int], list[tuple[int, float]]] = {}
    for r in rows:
        key = (r["curve"], int(r["overdrive"]))
        series.setdefault(key, []).append((int(r["level"]), float(r["p_htk"])))

    legend_y = y0 + 18
    for curve, color in CURVE_COLORS.items():
        for od in (0, 1):
            pts = sorted(series.get((curve, od), []))
            if not pts:
                continue
            d = " ".join(
                f"{'M' if i == 0 else 'L'}{px(lv):.1f},{py(val):.1f}"
                for i, (lv, val) in enumerate(pts)
            )
            dash = ' stroke-dasharray="6,4"' if od else ""
            opacity = "0.78" if od else "1.0"
            out.append(
                f'<path d="{d}" fill="none" stroke="{color}" stroke-width="2.2" '
                f'stroke-opacity="{opacity}"{dash}/>'
            )
        out.append(
            f'<line x1="{x0 + pw + 22}" y1="{legend_y}" x2="{x0 + pw + 48}" y2="{legend_y}" '
            f'stroke="{color}" stroke-width="2.5"/>'
        )
        out.append(
            f'<text x="{x0 + pw + 56}" y="{legend_y + 4}" fill="{TEXT}" font-size="12">'
            f"{html.escape(curve)}</text>"
        )
        legend_y += 24

    legend_y += 12
    out.append(
        f'<line x1="{x0 + pw + 22}" y1="{legend_y}" x2="{x0 + pw + 48}" y2="{legend_y}" '
        f'stroke="{TEXT}" stroke-width="2"/>'
    )
    out.append(
        f'<text x="{x0 + pw + 56}" y="{legend_y + 4}" fill="{MUTED}" font-size="11.5">'
        "Overdrive Off</text>"
    )
    legend_y += 20
    out.append(
        f'<line x1="{x0 + pw + 22}" y1="{legend_y}" x2="{x0 + pw + 48}" y2="{legend_y}" '
        f'stroke="{TEXT}" stroke-width="2" stroke-dasharray="6,4"/>'
    )
    out.append(
        f'<text x="{x0 + pw + 56}" y="{legend_y + 4}" fill="{MUTED}" font-size="11.5">'
        "Overdrive On</text>"
    )
    out.append("</svg>\n")
    (ASSETS_DIR / "sim_scaling_curves.svg").write_text("\n".join(out), encoding="utf-8")


def _write_dragon_trials(rows: list[dict[str, str]]) -> None:
    l50 = sorted((r for r in rows if int(r["level"]) == 50), key=lambda r: int(r["world_tier"]))
    width, height = 960, 460
    out = _svg_open(
        width,
        height,
        "Dragon Trials (-5 to +16) vs Myria Lv 50",
        "Balanced curve, Ryu, Modern RNG. DEF scales slower than HP so player damage stays "
        "strong with zero 1-damage walls.",
    )

    # Left panel: Enemy HP (bars) and DEF (line)
    lx, ly, lw, lh = 68, 98, 386, 290
    out.append(f'<rect x="{lx}" y="{ly}" width="{lw}" height="{lh}" rx="6" fill="{PANEL}"/>')
    out.append(
        f'<text x="{lx + lw / 2:.1f}" y="{ly - 10}" fill="{TEXT}" font-size="13" '
        f'font-weight="600" text-anchor="middle">Enemy HP (bars) &amp; DEF (amber line)</text>'
    )
    max_hp = max(float(r["e_hp"]) for r in l50)
    max_def = max(float(r["e_def"]) for r in l50) * 1.15
    step = lw / len(l50)
    def_pts: list[str] = []
    for i in range(5):
        frac = i / 4.0
        yy = ly + lh - frac * lh
        out.append(f'<line x1="{lx}" y1="{yy:.1f}" x2="{lx + lw}" y2="{yy:.1f}" stroke="{GRID}"/>')
        out.append(
            f'<text x="{lx - 8}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="10.5" '
            f'text-anchor="end">{int(round(frac * max_hp / 1000.0))}k</text>'
        )
    for i, r in enumerate(l50):
        cx = lx + (i + 0.5) * step
        bw = step * 0.56
        bh = (float(r["e_hp"]) / max_hp) * (lh - 16)
        out.append(
            f'<rect x="{cx - bw / 2:.1f}" y="{ly + lh - bh:.1f}" width="{bw:.1f}" '
            f'height="{bh:.1f}" rx="3" fill="#38bdf8" fill-opacity="0.72"/>'
        )
        dy = ly + lh - (float(r["e_def"]) / max_def) * (lh - 16)
        def_pts.append(f"{'M' if i == 0 else 'L'}{cx:.1f},{dy:.1f}")
        out.append(
            f'<text x="{cx:.1f}" y="{ly + lh + 18}" fill="{MUTED}" font-size="11" '
            f'text-anchor="middle">DT {r["world_tier"]}</text>'
        )
        out.append(
            f'<text x="{cx:.1f}" y="{dy - 8:.1f}" fill="#fbbf24" font-size="10" '
            f'text-anchor="middle">{r["e_def"]}</text>'
        )
    out.append(f'<path d="{" ".join(def_pts)}" fill="none" stroke="#f59e0b" stroke-width="2.4"/>')

    # Right panel: Ryu Physical & Magic damage vs Enemy Hit (zero 1-dmg walls)
    rx, ry, rw, rh = 524, 98, 396, 290
    out.append(f'<rect x="{rx}" y="{ry}" width="{rw}" height="{rh}" rx="6" fill="{PANEL}"/>')
    out.append(
        f'<text x="{rx + rw / 2:.1f}" y="{ry - 10}" fill="{TEXT}" font-size="13" '
        f'font-weight="600" text-anchor="middle">Ryu Damage vs Enemy Hit (Zero 1-dmg Walls)</text>'
    )
    max_dmg = max(max(float(r["p_phys"]), float(r["p_magic"]), float(r["e_hit"])) for r in l50)
    d_max = ((int(max_dmg) // 50) + 1) * 50.0
    rstep = rw / len(l50)
    for i in range(5):
        frac = i / 4.0
        yy = ry + rh - frac * rh
        out.append(f'<line x1="{rx}" y1="{yy:.1f}" x2="{rx + rw}" y2="{yy:.1f}" stroke="{GRID}"/>')
        out.append(
            f'<text x="{rx - 8}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="10.5" '
            f'text-anchor="end">{int(round(frac * d_max))}</text>'
        )
    for col, color, label, offset in (
        ("p_phys", "#34d399", "Ryu Phys", 0),
        ("p_magic", "#38bdf8", "Ryu Magic", 104),
        ("e_hit", "#f43f5e", "Enemy Hit", 216),
    ):
        pts = []
        for i, r in enumerate(l50):
            cx = rx + (i + 0.5) * rstep
            yy = ry + rh - (float(r[col]) / d_max) * (rh - 16)
            pts.append(f"{'M' if i == 0 else 'L'}{cx:.1f},{yy:.1f}")
            out.append(f'<circle cx="{cx:.1f}" cy="{yy:.1f}" r="3.2" fill="{color}"/>')
        out.append(f'<path d="{" ".join(pts)}" fill="none" stroke="{color}" stroke-width="2.3"/>')
        out.append(
            f'<rect x="{rx + 28 + offset}" y="{ry + rh + 34}" width="12" height="4" fill="{color}"/>'
        )
        out.append(
            f'<text x="{rx + 46 + offset}" y="{ry + rh + 40}" fill="{TEXT}" font-size="11.5">'
            f"{html.escape(label)}</text>"
        )
    for i, r in enumerate(l50):
        cx = rx + (i + 0.5) * rstep
        out.append(
            f'<text x="{cx:.1f}" y="{ry + rh + 18}" fill="{MUTED}" font-size="11" '
            f'text-anchor="middle">DT {r["world_tier"]}</text>'
        )
    out.append("</svg>\n")
    (ASSETS_DIR / "sim_dragon_trials.svg").write_text("\n".join(out), encoding="utf-8")


def _write_hit_evade_matrix(rows: list[dict[str, str]]) -> None:
    chars = ["Ryu", "Nina", "Garr", "Teepo", "Rei", "Momo", "Peco"]
    rng_modes = ["Original", "Modern", "Lucky"]
    lookup = {(r["character"], r["rng_mode"]): r for r in rows}

    width, height = 960, 460
    out = _svg_open(
        width,
        height,
        "Hit% and Evade% Matrix Across All 7 Characters",
        "vs Myria Lv 50 (Balanced, DT=0) comparing Original, Modern, and Lucky RNG modes.",
    )

    for panel_idx, (col, title, y_max, px0) in enumerate(
        (
            ("p_hit", "Physical Hit Chance (%)", 100.0, 62),
            ("p_eva", "Physical Evade (%)", 40.0, 524),
        )
    ):
        py0, pw, ph = 98, 396, 286
        out.append(f'<rect x="{px0}" y="{py0}" width="{pw}" height="{ph}" rx="6" fill="{PANEL}"/>')
        out.append(
            f'<text x="{px0 + pw / 2:.1f}" y="{py0 - 10}" fill="{TEXT}" font-size="13" '
            f'font-weight="600" text-anchor="middle">{html.escape(title)}</text>'
        )
        steps = 5
        for i in range(steps + 1):
            frac = i / steps
            yy = py0 + ph - frac * ph
            out.append(
                f'<line x1="{px0}" y1="{yy:.1f}" x2="{px0 + pw}" y2="{yy:.1f}" stroke="{GRID}"/>'
            )
            out.append(
                f'<text x="{px0 - 8}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="10.5" '
                f'text-anchor="end">{int(round(frac * y_max))}%</text>'
            )
        group_w = pw / len(chars)
        bw = group_w * 0.23
        for ci, ch in enumerate(chars):
            gx = px0 + ci * group_w + group_w * 0.15
            for ri, rm in enumerate(rng_modes):
                val = float(lookup[(ch, rm)][col])
                bh = (val / y_max) * (ph - 8)
                xx = gx + ri * (bw + 2)
                out.append(
                    f'<rect x="{xx:.1f}" y="{py0 + ph - bh:.1f}" width="{bw:.1f}" '
                    f'height="{bh:.1f}" rx="2" fill="{RNG_COLORS[rm]}"/>'
                )
            out.append(
                f'<text x="{px0 + (ci + 0.5) * group_w:.1f}" y="{py0 + ph + 18}" fill="{MUTED}" '
                f'font-size="10.5" text-anchor="middle">{html.escape(ch)}</text>'
            )
        if panel_idx == 0:
            for ri, rm in enumerate(rng_modes):
                lx = 340 + ri * 105
                out.append(
                    f'<rect x="{lx}" y="422" width="14" height="10" rx="2" '
                    f'fill="{RNG_COLORS[rm]}"/>'
                )
                out.append(
                    f'<text x="{lx + 20}" y="431" fill="{TEXT}" font-size="12">'
                    f"{html.escape(rm)}</text>"
                )
    out.append("</svg>\n")
    (ASSETS_DIR / "sim_hit_evade_matrix.svg").write_text("\n".join(out), encoding="utf-8")


def _write_recovery_dragons(
    dragon_rows: list[dict[str, str]], recovery_rows: list[dict[str, str]]
) -> None:
    dragons = [r for r in dragon_rows if r["form"] != "Human"]
    rec50 = [r for r in recovery_rows if int(r["level"]) == 50]
    width, height = 960, 460
    out = _svg_open(
        width,
        height,
        "Dragon Form Uptime & Party Recovery (Lv 50, Balanced, DT=0)",
        "Left: 8 Dragon forms AP uptime turns (0 underflows). "
        "Right: Late-game Heal % of Max HP (min 41.8%, target >= 30%) & TTD.",
    )

    # Left panel: Dragon uptime turns
    lx, ly, lw, lh = 68, 98, 390, 286
    out.append(f'<rect x="{lx}" y="{ly}" width="{lw}" height="{lh}" rx="6" fill="{PANEL}"/>')
    out.append(
        f'<text x="{lx + lw / 2:.1f}" y="{ly - 10}" fill="{TEXT}" font-size="13" '
        f'font-weight="600" text-anchor="middle">Dragon Form Uptime Turns (Ryu Lv 50)</text>'
    )
    max_turns = max(10.0, float(max(int(r["dragon_turns"]) for r in dragons)))
    t_max = ((int(max_turns) // 20) + 1) * 20.0
    for i in range(5):
        frac = i / 4.0
        yy = ly + lh - frac * lh
        out.append(f'<line x1="{lx}" y1="{yy:.1f}" x2="{lx + lw}" y2="{yy:.1f}" stroke="{GRID}"/>')
        out.append(
            f'<text x="{lx - 8}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="10.5" '
            f'text-anchor="end">{int(round(frac * t_max))}</text>'
        )
    step = lw / len(dragons)
    bw = step * 0.58
    for i, r in enumerate(dragons):
        turns = int(r["dragon_turns"])
        cx = lx + (i + 0.5) * step
        bh = (turns / t_max) * (lh - 16)
        out.append(
            f'<rect x="{cx - bw / 2:.1f}" y="{ly + lh - bh:.1f}" width="{bw:.1f}" '
            f'height="{bh:.1f}" rx="3" fill="#38bdf8" fill-opacity="0.82"/>'
        )
        out.append(
            f'<text x="{cx:.1f}" y="{ly + lh - bh - 5:.1f}" fill="{TEXT}" font-size="10" '
            f'text-anchor="middle">{turns}</text>'
        )
        out.append(
            f'<text x="{cx:.1f}" y="{ly + lh + 18}" fill="{MUTED}" font-size="9.5" '
            f'text-anchor="middle">{html.escape(r["form"][:6])}</text>'
        )

    # Right panel: Heal % of Max HP (bars) and 30% floor line
    rx, ry, rw, rh = 524, 98, 396, 286
    out.append(f'<rect x="{rx}" y="{ry}" width="{rw}" height="{rh}" rx="6" fill="{PANEL}"/>')
    out.append(
        f'<text x="{rx + rw / 2:.1f}" y="{ry - 10}" fill="{TEXT}" font-size="13" '
        f'font-weight="600" text-anchor="middle">Restore Heal % of Max HP (vs 30% Floor)</text>'
    )
    h_max = max(100.0, ((int(max(float(r["heal_pct"]) for r in rec50)) // 20) + 1) * 20.0)
    for i in range(5):
        frac = i / 4.0
        yy = ry + rh - frac * rh
        out.append(f'<line x1="{rx}" y1="{yy:.1f}" x2="{rx + rw}" y2="{yy:.1f}" stroke="{GRID}"/>')
        out.append(
            f'<text x="{rx - 8}" y="{yy + 4:.1f}" fill="{MUTED}" font-size="10.5" '
            f'text-anchor="end">{int(round(frac * h_max))}%</text>'
        )
    rstep = rw / len(rec50)
    rbw = rstep * 0.56
    for i, r in enumerate(rec50):
        pct = float(r["heal_pct"])
        cx = rx + (i + 0.5) * rstep
        bh = (pct / h_max) * (rh - 16)
        out.append(
            f'<rect x="{cx - rbw / 2:.1f}" y="{ry + rh - bh:.1f}" width="{rbw:.1f}" '
            f'height="{bh:.1f}" rx="3" fill="#34d399" fill-opacity="0.82"/>'
        )
        out.append(
            f'<text x="{cx:.1f}" y="{ry + rh - bh - 5:.1f}" fill="{TEXT}" font-size="10" '
            f'text-anchor="middle">{pct:.0f}%</text>'
        )
        out.append(
            f'<text x="{cx:.1f}" y="{ry + rh + 18}" fill="{MUTED}" font-size="10.5" '
            f'text-anchor="middle">{html.escape(r["character"])}</text>'
        )
    floor_y = ry + rh - (30.0 / h_max) * (rh - 16)
    out.append(
        f'<line x1="{rx}" y1="{floor_y:.1f}" x2="{rx + rw}" y2="{floor_y:.1f}" '
        f'stroke="#f59e0b" stroke-width="2" stroke-dasharray="6,4"/>'
    )
    out.append(
        f'<text x="{rx + rw - 6}" y="{floor_y - 6:.1f}" fill="#fbbf24" font-size="10" '
        f'text-anchor="end">30% floor</text>'
    )
    out.append("</svg>\n")
    (ASSETS_DIR / "sim_recovery_dragons.svg").write_text("\n".join(out), encoding="utf-8")


def main() -> None:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    sections = _load_sections()
    _write_scaling_curves(sections["curves"])
    _write_dragon_trials(sections["dragon_trials"])
    _write_hit_evade_matrix(sections["hit_evade"])
    _write_recovery_dragons(sections["dragons"], sections["recovery"])
    print("Generated 4 SVG charts in docs/assets/")


if __name__ == "__main__":
    main()
