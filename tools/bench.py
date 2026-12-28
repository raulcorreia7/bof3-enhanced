#!/usr/bin/env python3
"""Run repeatable gameplay benchmarks against a local build and summarise the metrics.

The runner drives the game binary with deterministic frame limits, flattened routes, and optional
effect overrides. It records the engine's JSON report, the per-frame timing stream, and process
CPU/wall/RSS figures, then writes one JSON file per run plus aggregated summaries.

Scenarios in the core suite cover simulation throughput, offscreen rendering and a route-driven
field/menu segment. The matrix suite adds one scenario per optional shader effect and is opt-in
because it is long. Run benchmarks on the machine being tuned; benchmarks from a remote or shared
host are not representative. No environment variables are required.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import os
import statistics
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

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import route as routes  # noqa: E402

DEFAULT_BINARY = Path("build/linux-x64-release/bin/bof3-enhanced")
DEFAULT_OUT = Path("build/linux-x64-release/bench")
DEFAULT_TARGET_MS = 1000.0 / 59.826
FRAME_BUDGET_SCALE = 1.10
OVER_2X_SCALE = 2.0
FIELD_ROUTE = "dauna-start-menu"
FIELD_FRAMES = 6200
FIELD_WARMUP = 2400
SCHEMA = 1


@dataclass(frozen=True)
class Scenario:
    name: str
    args: tuple[str, ...]
    description: str
    route: str | None = None
    frames: int = 2400
    warmup_vblanks: int = 0
    requires_display: bool = False
    suite: str = "core"
    check_budget: bool = True
    settings: tuple[tuple[str, str], ...] = ()


def _field_effect(name: str, description: str, *settings: tuple[str, str]) -> Scenario:
    return Scenario(
        name,
        ("--offscreen", "--unthrottled"),
        description,
        route=FIELD_ROUTE,
        frames=FIELD_FRAMES,
        warmup_vblanks=FIELD_WARMUP,
        suite="matrix",
        check_budget=False,
        settings=settings,
    )


CORE_SCENARIOS: tuple[Scenario, ...] = (
    Scenario("headless-1x", ("--headless",), "unpaced simulation cost at 1x", check_budget=False),
    Scenario(
        "offscreen-1x",
        ("--offscreen",),
        "windowed host loop at 1x without a display",
        check_budget=False,
    ),
    Scenario(
        "offscreen-turbo4",
        ("--offscreen", "--turbo", "4"),
        "fast-forward 4x",
        check_budget=False,
    ),
    Scenario(
        "offscreen-turbo16",
        ("--offscreen", "--turbo", "16"),
        "fast-forward 16x",
        check_budget=False,
    ),
    Scenario(
        "offscreen-unthrottled",
        ("--offscreen", "--unthrottled"),
        "uncapped fast-forward",
        check_budget=False,
    ),
    Scenario(
        "route-field-1x",
        ("--offscreen",),
        "field/menu route at 1x, paced offscreen",
        route=FIELD_ROUTE,
        frames=FIELD_FRAMES,
        warmup_vblanks=FIELD_WARMUP,
        check_budget=False,
    ),
    Scenario(
        "route-field-unthrottled",
        ("--offscreen", "--unthrottled"),
        "field/menu route uncapped, CPU/GPU throughput",
        route=FIELD_ROUTE,
        frames=FIELD_FRAMES,
        warmup_vblanks=FIELD_WARMUP,
        check_budget=False,
    ),
    Scenario(
        "pacing-visible",
        (),
        "field/menu route on a real display with the default adaptive VSync",
        route=FIELD_ROUTE,
        frames=FIELD_FRAMES,
        warmup_vblanks=FIELD_WARMUP,
        requires_display=True,
    ),
)

MATRIX_SCENARIOS: tuple[Scenario, ...] = (
    _field_effect("fx-crt", "field route with CRT Light", ("video.display_effect", "crt")),
    _field_effect(
        "fx-crt-heavy", "field route with CRT Heavy", ("video.display_effect", "crt_heavy")
    ),
    _field_effect("fx-ntsc", "field route with NTSC Composite", ("video.display_effect", "ntsc")),
    _field_effect(
        "fx-ntsc-crt", "field route with NTSC + CRT Light", ("video.display_effect", "ntsc_crt")
    ),
    _field_effect(
        "fx-ntsc-crt-heavy",
        "field route with NTSC + CRT Heavy",
        ("video.display_effect", "ntsc_crt_heavy"),
    ),
    _field_effect("fx-lcd", "field route with LCD Grid", ("video.display_effect", "lcd")),
    _field_effect(
        "fx-selective-glow",
        "field route with Selective Glow",
        ("video.display_effect", "selective_glow"),
    ),
    _field_effect(
        "fx-cool-shadows",
        "field route with Cool Shadows",
        ("video.display_effect", "cool_shadows"),
    ),
    _field_effect("fx-fxaa", "field route with FXAA", ("video.post_aa", "fxaa")),
    _field_effect("fx-smaa", "field route with SMAA", ("video.post_aa", "smaa")),
    _field_effect(
        "fx-fsr1", "field route with AMD FSR 1 output scaling", ("video.present_shader", "fsr1")
    ),
    _field_effect("fx-ssaa2x", "field route with 2x SSAA", ("video.aa_mode", "ssaa_2x")),
    _field_effect(
        "fx-chroma", "field route with chroma smoothing", ("video.chroma_smooth", "true")
    ),
    _field_effect("fx-deband", "field route with debanding", ("video.dither", "deband")),
    _field_effect(
        "fx-scene-crisp-hd",
        "field route with the Crisp HD lighting preset",
        ("video.scene_preset", "crisp_hd"),
    ),
    _field_effect(
        "fx-scene-hd2d",
        "field route with the 2D HD lighting preset",
        ("video.scene_preset", "hd2d"),
    ),
    _field_effect(
        "fx-scene-hd2d-plus",
        "field route with the 2D HD+ lighting preset",
        ("video.scene_preset", "hd2d_plus"),
    ),
    _field_effect(
        "fx-upscale-mmpx",
        "field route with 4x MMPX texture scaling",
        ("video.texture_scale", "4x"),
    ),
)

SCENARIOS: tuple[Scenario, ...] = CORE_SCENARIOS + MATRIX_SCENARIOS


def scenario_by_name(name: str) -> Scenario:
    for scenario in SCENARIOS:
        if scenario.name == name:
            return scenario
    raise KeyError(name)


def suites() -> dict[str, tuple[Scenario, ...]]:
    return {"core": CORE_SCENARIOS, "matrix": MATRIX_SCENARIOS, "all": SCENARIOS}


def scenario_settings(scenario: Scenario) -> list[str]:
    out: list[str] = []
    for key, value in scenario.settings:
        out.extend(["--set", f"{key}={value}"])
    return out


def build_command(
    binary: Path,
    scenario: Scenario,
    disc: Path | None,
    frames: int,
    report_path: Path,
    extra_args: list[str] | None = None,
    route_path: Path | None = None,
) -> list[str]:
    cmd = [str(binary)]
    if disc is not None:
        cmd.extend(["--disc", str(disc)])
    cmd.extend(["--frames", str(frames), "--fast-cd-load", "--report", str(report_path)])
    cmd.extend(scenario.args)
    if route_path is not None:
        cmd.extend(["--input", str(route_path)])
    cmd.extend(scenario_settings(scenario))
    if extra_args:
        cmd.extend(extra_args)
    return cmd


def _read_report(path: Path) -> dict[str, Any]:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


_ORIG_SUBPROCESS_RUN = subprocess.run


def _rusage_max_rss_mb(maxrss: float) -> float:
    divisor = 1024.0 * 1024.0 if sys.platform == "darwin" else 1024.0
    return maxrss / divisor


def _child_usage() -> tuple[float, float, float]:
    if resource is None:
        return 0.0, 0.0, 0.0
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime, usage.ru_stime, _rusage_max_rss_mb(float(usage.ru_maxrss))


def _run_subprocess(
    cmd: list[str], log: Any, env: dict[str, str]
) -> tuple[int, float, float, float]:
    if subprocess.run is _ORIG_SUBPROCESS_RUN and hasattr(os, "wait4"):
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env)
        _, status, rusage = os.wait4(proc.pid, 0)
        rc = os.waitstatus_to_exitcode(status)
        return rc, rusage.ru_utime, rusage.ru_stime, _rusage_max_rss_mb(float(rusage.ru_maxrss))
    before_user, before_sys, _ = _child_usage()
    completed = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, env=env)
    after_user, after_sys, max_rss_mb = _child_usage()
    return completed.returncode, after_user - before_user, after_sys - before_sys, max_rss_mb


def flatten_route(scenario: Scenario, out_dir: Path) -> Path | None:
    if scenario.route is None:
        return None
    route_path = routes.ROUTES_DIR / f"{scenario.route}.txt"
    loaded = routes.load(route_path)
    flat_path = out_dir / "routes" / f"{scenario.name}.txt"
    flat_path.parent.mkdir(parents=True, exist_ok=True)
    flat_path.write_text(loaded.flat, encoding="utf-8")
    return flat_path


def _percentile(values: list[float], fraction: float) -> float | None:
    if not values:
        return None
    ordered = sorted(values)
    rank = max(1, math.ceil(fraction * len(ordered)))
    return ordered[min(len(ordered) - 1, rank - 1)]


def _read_trace(path: Path | None, warmup_vblanks: int) -> list[float]:
    if path is None or not path.is_file():
        return []
    samples: list[float] = []
    try:
        with path.open(encoding="utf-8", newline="") as handle:
            reader = csv.DictReader(handle)
            # Old captures only identify new game frames, including multiple display periods.
            host = "host_presented" in (reader.fieldnames or ())
            flag = "host_presented" if host else "presented"
            duration = "total_ms" if host else "present_interval_ms"
            for row in reader:
                if row.get(flag) != "1":
                    continue
                try:
                    vblank = int(row.get("vblank", "0"))
                    interval = float(row.get(duration, "0"))
                except (TypeError, ValueError):
                    continue
                if warmup_vblanks and vblank < warmup_vblanks:
                    continue
                if interval > 0.0:
                    samples.append(interval)
    except OSError:
        return []
    return samples


def _trace_metrics(
    samples: list[float], target_ms: float, limit_ms: float, check_budget: bool = True
) -> dict[str, Any]:
    over = over_2x = None
    over_pct = None
    if check_budget:
        over = sum(1 for value in samples if value > limit_ms)
        over_2x = sum(1 for value in samples if value > limit_ms * OVER_2X_SCALE)
        over_pct = 100.0 * over / len(samples)
    return {
        "source": "trace",
        "samples": len(samples),
        "frame_p50_ms": _percentile(samples, 0.50),
        "frame_p90_ms": _percentile(samples, 0.90),
        "frame_p99_ms": _percentile(samples, 0.99),
        "frame_p999_ms": _percentile(samples, 0.999),
        "frame_max_ms": max(samples),
        "over_110_count": over,
        "over_110_pct": over_pct,
        "over_2x_limit_count": over_2x,
        "frame_budget_ms": target_ms,
        "frame_budget_limit_ms": limit_ms,
    }


def _report_metrics(report: dict[str, Any], check_budget: bool = True) -> dict[str, Any]:
    frametime = report.get("frametime", {})
    wall = frametime.get("wall_ms_per_presented_frame", {})
    sim = frametime.get("sim_ms_per_vblank", {})
    target = float(frametime.get("frame_budget_ms") or DEFAULT_TARGET_MS)
    limit = float(frametime.get("frame_budget_limit_ms") or target * FRAME_BUDGET_SCALE)
    samples = frametime.get("samples")
    over = frametime.get("over_limit_frames") if check_budget else None
    over_pct = frametime.get("over_limit_percent") if check_budget else None
    if over_pct is None and isinstance(over, (int, float)) and samples:
        over_pct = 100.0 * over / samples
    return {
        "source": "report",
        "samples": int(samples) if isinstance(samples, (int, float)) else None,
        "frame_p50_ms": wall.get("p50"),
        "frame_p90_ms": wall.get("p90"),
        "frame_p99_ms": wall.get("p99"),
        "frame_p999_ms": wall.get("p99.9"),
        "frame_max_ms": wall.get("max"),
        "over_110_count": over,
        "over_110_pct": over_pct,
        "over_2x_limit_count": frametime.get("over_2x_limit_frames") if check_budget else None,
        "frame_budget_ms": target,
        "frame_budget_limit_ms": limit,
        "sim_p50_ms": sim.get("p50"),
        "presents_per_second": frametime.get("host_presents_per_second"),
        "host_presents": frametime.get("host_presents"),
    }


def extract_metrics(run: dict[str, Any], scenario: Scenario) -> dict[str, Any]:
    report = run.get("report", {})
    fallback = _report_metrics(report, scenario.check_budget)
    target = float(fallback["frame_budget_ms"])
    limit = float(fallback["frame_budget_limit_ms"])
    trace_path = Path(run["trace_path"]) if run.get("trace_path") else None
    samples = _read_trace(trace_path, scenario.warmup_vblanks)
    metrics = (
        _trace_metrics(samples, target, limit, scenario.check_budget) if samples else dict(fallback)
    )
    for key in ("sim_p50_ms", "presents_per_second", "host_presents"):
        if key in fallback and key not in metrics:
            metrics[key] = fallback[key]
    metrics["cpu_s"] = run.get("cpu_s", 0.0)
    metrics["wall_s"] = run.get("wall_s", 0.0)
    metrics["max_rss_mb"] = run.get("max_rss_mb", 0.0)
    return metrics


def _run_one(
    binary: Path,
    scenario: Scenario,
    disc: Path | None,
    frames: int,
    out_dir: Path,
    extra_args: list[str] | None = None,
    rep: int = 1,
    route_path: Path | None = None,
) -> dict[str, Any]:
    run_dir = out_dir / "runs" / scenario.name
    run_dir.mkdir(parents=True, exist_ok=True)
    report_path = run_dir / f"run-{rep}.report.json"
    trace_path = run_dir / f"run-{rep}.csv"
    log_path = run_dir / f"run-{rep}.log"
    cmd = build_command(
        binary.resolve(),
        scenario,
        disc,
        frames,
        report_path.resolve(),
        extra_args,
        route_path.resolve() if route_path is not None else None,
    )
    env = os.environ.copy()
    # The stream is a diagnostics/perf-baseline hook, not a player setting.
    env["CORE_FRAMETIME_LOG"] = str(trace_path.resolve())
    started = time.monotonic()
    with log_path.open("wb") as log:
        exit_code, user_s, sys_s, max_rss_mb = _run_subprocess(cmd, log, env)
    wall_s = time.monotonic() - started
    cpu_s = user_s + sys_s
    result: dict[str, Any] = {
        "schema": SCHEMA,
        "scenario": scenario.name,
        "run": rep,
        "description": scenario.description,
        "command": cmd,
        "exit_code": exit_code,
        "wall_s": round(wall_s, 3),
        "user_s": round(user_s, 3),
        "sys_s": round(sys_s, 3),
        "cpu_s": round(cpu_s, 3),
        "cpu_percent": round(cpu_s / wall_s * 100.0 if wall_s > 0.0 else 0.0, 1),
        "max_rss_mb": round(max_rss_mb, 1),
        "report_path": str(report_path),
        "trace_path": str(trace_path),
        "log_path": str(log_path),
        "report": _read_report(report_path),
    }
    result["metrics"] = extract_metrics(result, scenario)
    run_json = run_dir / f"run-{rep}.json"
    run_json.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


AGGREGATE_KEYS: tuple[str, ...] = (
    "frame_p50_ms",
    "frame_p90_ms",
    "frame_p99_ms",
    "frame_p999_ms",
    "frame_max_ms",
    "over_110_count",
    "over_110_pct",
    "over_2x_limit_count",
    "sim_p50_ms",
    "presents_per_second",
    "cpu_s",
    "wall_s",
    "max_rss_mb",
)


def _number(value: Any) -> float | None:
    if isinstance(value, bool):
        return None
    return float(value) if isinstance(value, (int, float)) else None


def aggregate_runs(runs: list[dict[str, Any]]) -> dict[str, Any]:
    out: dict[str, Any] = {}
    for key in AGGREGATE_KEYS:
        values = [
            number
            for run in runs
            if (number := _number(run.get("metrics", {}).get(key))) is not None
        ]
        if values:
            out[key] = {
                "median": statistics.median(values),
                "min": min(values),
                "max": max(values),
                "values": values,
            }
    return out


def _aggregate_scenario(scenario: Scenario, runs: list[dict[str, Any]]) -> dict[str, Any]:
    aggregate = aggregate_runs(runs)
    first = runs[0]
    result: dict[str, Any] = {
        "schema": SCHEMA,
        "scenario": scenario.name,
        "description": scenario.description,
        "suite": scenario.suite,
        "reps": len(runs),
        "exit_code": 0 if all(run["exit_code"] == 0 for run in runs) else 1,
        "skipped": False,
        "aggregate": aggregate,
        "runs": runs,
        "report": first.get("report", {}),
        "report_path": first.get("report_path"),
        "trace_path": first.get("trace_path"),
        "log_path": first.get("log_path"),
        "wall_s": aggregate.get("wall_s", {}).get("median"),
        "cpu_s": aggregate.get("cpu_s", {}).get("median"),
        "max_rss_mb": aggregate.get("max_rss_mb", {}).get("median"),
    }
    if scenario.suite == "core" and scenario.route is None:
        result["frames"] = scenario.frames
    return result


def _display_available() -> bool:
    if sys.platform.startswith("linux"):
        return bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
    return True


def _skipped_result(scenario: Scenario, reason: str) -> dict[str, Any]:
    return {
        "schema": SCHEMA,
        "scenario": scenario.name,
        "description": scenario.description,
        "suite": scenario.suite,
        "reps": 0,
        "exit_code": 0,
        "skipped": True,
        "reason": reason,
        "aggregate": {},
        "runs": [],
    }


def run_scenario(
    binary: Path,
    scenario: Scenario,
    disc: Path,
    frames: int | None,
    out_dir: Path,
    reps: int,
    extra_args: list[str] | None = None,
) -> dict[str, Any]:
    if scenario.requires_display and not _display_available():
        return _skipped_result(scenario, "no DISPLAY/WAYLAND_DISPLAY")
    route_path = flatten_route(scenario, out_dir)
    run_frames = frames if frames is not None else scenario.frames
    runs = [
        _run_one(
            binary,
            scenario,
            disc,
            run_frames,
            out_dir,
            extra_args,
            rep,
            route_path,
        )
        for rep in range(1, reps + 1)
    ]
    return _aggregate_scenario(scenario, runs)


def _result_median(result: dict[str, Any], key: str) -> float | None:
    aggregate = result.get("aggregate", {})
    entry = aggregate.get(key)
    if isinstance(entry, dict):
        return _number(entry.get("median"))
    if key == "cpu_s":
        if result.get("cpu_s") is not None:
            return _number(result.get("cpu_s"))
        user = _number(result.get("user_s"))
        system = _number(result.get("sys_s"))
        return user + system if user is not None and system is not None else None
    report = result.get("report", {}).get("frametime", {})
    if key.startswith("frame_"):
        suffix = key.removeprefix("frame_").removesuffix("_ms")
        wall = report.get("wall_ms_per_presented_frame", {})
        lookup = {"p50": "p50", "p99": "p99", "p999": "p99.9", "max": "max"}.get(suffix)
        return _number(wall.get(lookup)) if lookup else None
    return None


def _table_number(value: Any, digits: int = 1) -> str:
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return f"{value:.{digits}f}"
    return "-"


def _result_cells(result: dict[str, Any]) -> list[str]:
    if result.get("skipped"):
        return [
            result["scenario"],
            "skip",
            "-",
            "-",
            "-",
            "-",
            "-",
            "-",
            "-",
            "-",
            "-",
        ]
    return [
        result["scenario"],
        str(result.get("reps", 0)),
        str(result.get("exit_code", 1)),
        _table_number(_result_median(result, "wall_s"), 2),
        _table_number(_result_median(result, "cpu_s"), 2),
        _table_number(_result_median(result, "max_rss_mb"), 0),
        _table_number(_result_median(result, "frame_p50_ms")),
        _table_number(_result_median(result, "frame_p999_ms")),
        _table_number(_result_median(result, "frame_max_ms")),
        _table_number(_result_median(result, "over_110_pct"), 2),
        _table_number(_result_median(result, "presents_per_second")),
    ]


def summarize(results: list[dict[str, Any]]) -> str:
    lines = [
        "| Scenario | Reps | Exit | Wall s | CPU s | RSS MB | frame p50 ms | frame p99.9 ms | frame max ms | over 110% % | presents/s |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for result in results:
        lines.append("| " + " | ".join(_result_cells(result)) + " |")
    skipped = [
        f"{item['scenario']}: {item.get('reason', 'skipped')}"
        for item in results
        if item.get("skipped")
    ]
    if skipped:
        lines.extend(["", "Skipped: " + "; ".join(skipped)])
    return "\n".join(lines)


def _regressed(base: float | None, now: float | None, max_regression: float) -> bool:
    if base is None or now is None:
        return False
    if base <= 0.0:
        return now > 0.0
    return now > base * (1.0 + max_regression / 100.0)


def _compare_row(
    name: str, base: dict[str, Any], now: dict[str, Any], max_regression: float
) -> tuple[str, bool]:
    failed = False
    parts: list[str] = []
    for key, label, digits in (
        ("frame_p50_ms", "p50", 3),
        ("frame_p999_ms", "p99.9", 3),
        ("over_110_pct", "over110%", 2),
        ("cpu_s", "CPU s", 2),
    ):
        before = _result_median(base, key)
        after = _result_median(now, key)
        if _regressed(before, after, max_regression):
            failed = True
        parts.append(f"{label} {_table_number(before, digits)} -> {_table_number(after, digits)}")
    return f"| {name} | " + " | ".join(parts) + " |", failed


def compare_results(
    baseline: list[dict[str, Any]], current: list[dict[str, Any]], max_regression: float | None
) -> str:
    base_by_name = {item["scenario"]: item for item in baseline}
    lines = [
        "| Scenario | frame p50 ms | frame p99.9 ms | over 110% % | CPU s |",
        "| --- | --- | --- | --- | --- |",
    ]
    failed = False
    threshold = max_regression if max_regression is not None else 0.0
    for item in current:
        name = item["scenario"]
        base = base_by_name.get(name)
        if base is None or item.get("skipped"):
            continue
        row, row_failed = _compare_row(name, base, item, threshold)
        lines.append(row)
        failed = failed or row_failed
    if max_regression is not None:
        lines.extend(
            [
                "",
                f"Regression check: {'FAILED' if failed else 'OK'} (threshold {max_regression:g}%)",
            ]
        )
    return "\n".join(lines)


def detect_build_type(binary: Path) -> str | None:
    try:
        completed = subprocess.run(
            [str(binary), "--build-info"],
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    for line in (completed.stdout + completed.stderr).splitlines():
        if line.lower().startswith("build type:"):
            return line.split(":", 1)[1].strip()
    return None


def _select_scenarios(args: argparse.Namespace) -> list[Scenario]:
    if args.scenario:
        return [scenario_by_name(name) for name in args.scenario]
    return list(suites()[args.suite])


def _write_outputs(out_dir: Path, results: list[dict[str, Any]]) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    summary_path = out_dir / "summary.json"
    summary_path.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    (out_dir / "summary.md").write_text(summarize(results) + "\n", encoding="utf-8")
    return summary_path


def _print_result_progress(result: dict[str, Any]) -> None:
    if result.get("skipped"):
        print(f"bench: skipped {result['scenario']}: {result.get('reason', '')}", file=sys.stderr)
        return
    print(
        f"bench: {result['scenario']} reps={result.get('reps', 0)} "
        f"p50={_table_number(_result_median(result, 'frame_p50_ms'))}ms "
        f"p99.9={_table_number(_result_median(result, 'frame_p999_ms'))}ms",
        file=sys.stderr,
    )


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=DEFAULT_BINARY)
    parser.add_argument(
        "--disc", type=Path, default=None, help="Path to the US .cue/.bin/disc folder"
    )
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument(
        "--frames", type=int, default=None, help="Override every scenario's VBlank limit"
    )
    parser.add_argument(
        "--reps", type=int, default=3, help="Repeated runs per scenario (default 3)"
    )
    parser.add_argument(
        "--scenario",
        action="append",
        choices=[s.name for s in SCENARIOS],
        help="Scenario to run (repeatable; default is the core suite)",
    )
    parser.add_argument(
        "--suite",
        choices=["core", "matrix", "all"],
        default="core",
        help="Scenario suite when --scenario is not given (default core)",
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
        help="Exit non-zero when a gate metric regresses more than PERCENT",
    )
    parser.add_argument("--list", action="store_true", help="List scenarios and exit")
    parser.add_argument("extra", nargs="*", help="Extra arguments passed to the game binary")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.list:
        for scenario in SCENARIOS:
            print(
                f"{scenario.name} [{scenario.suite}] frames={scenario.frames} "
                f"warmup={scenario.warmup_vblanks}: {scenario.description}"
            )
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
    if args.reps < 1:
        print("bench: --reps must be at least 1", file=sys.stderr)
        return 2
    build_type = detect_build_type(args.binary)
    if build_type and build_type.lower() != "release":
        print(
            f"bench: warning: binary build type is {build_type}; use a Release/native preset "
            "for representative render timings",
            file=sys.stderr,
        )
    scenarios = _select_scenarios(args)
    results = []
    for scenario in scenarios:
        result = run_scenario(
            args.binary, scenario, args.disc, args.frames, args.out, args.reps, args.extra
        )
        results.append(result)
        _print_result_progress(result)
    summary_path = _write_outputs(args.out, results)
    print(summarize(results))
    print(f"\nWrote {summary_path}")
    if args.baseline is not None:
        baseline = json.loads(args.baseline.read_text(encoding="utf-8"))
        comparison = compare_results(baseline, results, args.fail_regression)
        print("\n" + comparison)
        if args.fail_regression is not None and "FAILED" in comparison:
            return 1
    failures = [r for r in results if not r.get("skipped") and r.get("exit_code") != 0]
    if failures:
        return 1
    explicit = bool(args.scenario)
    if explicit and any(r.get("skipped") for r in results):
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
