#!/usr/bin/env python3
"""Run repeatable gameplay benchmarks against a local build and summarise the metrics.

The runner drives the game binary with deterministic frame limits, captures the
engine's JSON report plus process CPU/wall/RSS figures, and writes one JSON file
per run plus a summary table. It is meant to be run on the machine being tuned;
no environment variables are required. The --disc option (or the make variable
DISC) supplies the user's own disc image.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

try:
    import resource
except ImportError:
    resource = None

DEFAULT_BINARY = Path("build/linux-x64/bin/bof3-enhanced")
DEFAULT_OUT = Path("build/linux-x64/bench")


@dataclass(frozen=True)
class Scenario:
    name: str
    args: tuple[str, ...]
    description: str


SCENARIOS: tuple[Scenario, ...] = (
    Scenario("headless-1x", ("--headless",), "unpaced simulation cost at 1x"),
    Scenario("offscreen-1x", ("--offscreen",), "windowed host loop at 1x without a display"),
    Scenario("offscreen-turbo4", ("--offscreen", "--turbo", "4"), "fast-forward 4x"),
    Scenario("offscreen-turbo16", ("--offscreen", "--turbo", "16"), "fast-forward 16x"),
    Scenario("offscreen-unthrottled", ("--offscreen", "--unthrottled"), "uncapped fast-forward"),
)


def scenario_by_name(name: str) -> Scenario:
    for scenario in SCENARIOS:
        if scenario.name == name:
            return scenario
    raise KeyError(name)


def build_command(
    binary: Path,
    scenario: Scenario,
    disc: Path | None,
    frames: int,
    report_path: Path,
    extra_args: list[str] | None = None,
) -> list[str]:
    cmd = [str(binary)]
    if disc is not None:
        cmd.extend(["--disc", str(disc)])
    cmd.extend(["--frames", str(frames), "--fast-cd-load", "--report", str(report_path)])
    cmd.extend(scenario.args)
    if extra_args:
        cmd.extend(extra_args)
    return cmd


def _read_report(path: Path) -> dict[str, Any]:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def _child_usage() -> tuple[float, float, float]:
    if resource is None:
        return 0.0, 0.0, 0.0
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime, usage.ru_stime, float(usage.ru_maxrss)


def _run_one(
    binary: Path,
    scenario: Scenario,
    disc: Path | None,
    frames: int,
    out_dir: Path,
    extra_args: list[str] | None = None,
) -> dict[str, Any]:
    out_dir = out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    report_path = out_dir / f"{scenario.name}.report.json"
    log_path = out_dir / f"{scenario.name}.log"
    cmd = build_command(binary.resolve(), scenario, disc, frames, report_path, extra_args)
    before_user, before_sys, _ = _child_usage()
    started = time.monotonic()
    with log_path.open("wb") as log:
        completed = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
    wall_s = time.monotonic() - started
    after_user, after_sys, max_rss_kb = _child_usage()
    user_s = after_user - before_user
    sys_s = after_sys - before_sys
    cpu_percent = (user_s + sys_s) / wall_s * 100.0 if wall_s > 0.0 else 0.0
    result = {
        "schema": 1,
        "scenario": scenario.name,
        "description": scenario.description,
        "command": cmd,
        "exit_code": completed.returncode,
        "wall_s": round(wall_s, 3),
        "user_s": round(user_s, 3),
        "sys_s": round(sys_s, 3),
        "cpu_percent": round(cpu_percent, 1),
        "max_rss_mb": round(max_rss_kb / 1024.0, 1),
        "report_path": str(report_path),
        "log_path": str(log_path),
        "report": _read_report(report_path),
    }
    result_path = out_dir / f"{scenario.name}.json"
    result_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


def _percentile(report: dict[str, Any], section: str, key: str) -> float | None:
    value = report.get("frametime", {}).get(section, {}).get(key)
    return float(value) if isinstance(value, (int, float)) else None


def _table_number(value: Any, digits: int = 1) -> str:
    if isinstance(value, (int, float)):
        return f"{value:.{digits}f}"
    return "-"


def summarize(results: list[dict[str, Any]]) -> str:
    lines = [
        "| Scenario | Exit | Wall s | CPU % | RSS MB | frame p50 ms | frame p99 ms | sim p50 ms | presents/s |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for result in results:
        report = result.get("report", {})
        fps = report.get("frametime", {}).get("host_presents_per_second")
        lines.append(
            "| "
            + " | ".join(
                [
                    result["scenario"],
                    str(result["exit_code"]),
                    _table_number(result.get("wall_s"), 2),
                    _table_number(result.get("cpu_percent"), 0),
                    _table_number(result.get("max_rss_mb"), 0),
                    _table_number(_percentile(report, "wall_ms_per_presented_frame", "p50")),
                    _table_number(_percentile(report, "wall_ms_per_presented_frame", "p99")),
                    _table_number(_percentile(report, "sim_ms_per_vblank", "p50"), 3),
                    _table_number(fps, 1),
                ]
            )
            + " |"
        )
    return "\n".join(lines)


def compare_results(
    baseline: list[dict[str, Any]], current: list[dict[str, Any]], max_regression: float | None
) -> str:
    base_by_name = {item["scenario"]: item for item in baseline}
    lines = ["| Scenario | frame p50 ms base -> now | CPU s base -> now | RSS MB base -> now |"]
    lines.append("| --- | --- | --- | --- |")
    failed = False
    for item in current:
        name = item["scenario"]
        base = base_by_name.get(name)
        if base is None:
            continue
        base_p50 = _percentile(base.get("report", {}), "wall_ms_per_presented_frame", "p50")
        now_p50 = _percentile(item.get("report", {}), "wall_ms_per_presented_frame", "p50")
        base_cpu = base.get("user_s", 0.0) + base.get("sys_s", 0.0)
        now_cpu = item.get("user_s", 0.0) + item.get("sys_s", 0.0)
        if max_regression is not None:
            if base_p50 and now_p50 and now_p50 > base_p50 * (1.0 + max_regression / 100.0):
                failed = True
            if base_cpu > 0.0 and now_cpu > base_cpu * (1.0 + max_regression / 100.0):
                failed = True
        lines.append(
            f"| {name} | {_table_number(base_p50)} -> {_table_number(now_p50)} | "
            f"{_table_number(base_cpu, 2)} -> {_table_number(now_cpu, 2)} | "
            f"{_table_number(base.get('max_rss_mb'), 0)} -> "
            f"{_table_number(item.get('max_rss_mb'), 0)} |"
        )
    if max_regression is not None:
        lines.append("")
        lines.append(
            f"Regression check: {'FAILED' if failed else 'OK'} (threshold {max_regression:g}%)"
        )
    return "\n".join(lines)


def load_summary(path: Path) -> list[dict[str, Any]]:
    return json.loads(path.read_text(encoding="utf-8"))


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=DEFAULT_BINARY)
    parser.add_argument(
        "--disc", type=Path, default=None, help="Path to the US .cue/.bin/disc folder"
    )
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--frames", type=int, default=2400)
    parser.add_argument(
        "--scenario",
        action="append",
        choices=[s.name for s in SCENARIOS],
        help="Scenario to run (repeatable; default all)",
    )
    parser.add_argument(
        "--baseline",
        type=Path,
        default=None,
        help="Path to a previous summary.json to compare against",
    )
    parser.add_argument(
        "--fail-regression",
        type=float,
        default=None,
        metavar="PERCENT",
        help="Exit non-zero when frame p50 or CPU time regresses by more than PERCENT",
    )
    parser.add_argument("--list", action="store_true", help="List scenarios and exit")
    parser.add_argument("extra", nargs="*", help="Extra arguments passed to the game binary")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.list:
        for scenario in SCENARIOS:
            print(f"{scenario.name}: {scenario.description}")
        return 0
    if not args.binary.is_file():
        print(f"bench: binary not found: {args.binary}", file=sys.stderr)
        return 2
    if args.disc is None:
        print(
            "bench: pass --disc PATH (or run `make bench DISC=...`) for a disc-backed benchmark",
            file=sys.stderr,
        )
        return 2
    scenarios = (
        [scenario_by_name(name) for name in args.scenario] if args.scenario else list(SCENARIOS)
    )
    results = [
        _run_one(args.binary, scenario, args.disc, args.frames, args.out, args.extra)
        for scenario in scenarios
    ]
    summary_path = args.out / "summary.json"
    summary_path.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    table = summarize(results)
    (args.out / "summary.md").write_text(table + "\n", encoding="utf-8")
    print(table)
    print(f"\nWrote {summary_path}")
    if args.baseline is not None:
        baseline = load_summary(args.baseline)
        comparison = compare_results(baseline, results, args.fail_regression)
        print("\n" + comparison)
        if args.fail_regression is not None and "FAILED" in comparison:
            return 1
    failures = [r for r in results if r["exit_code"] != 0]
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
