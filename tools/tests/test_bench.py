import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("bench", ROOT / "bench.py")
bench = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
sys.modules["bench"] = bench
SPEC.loader.exec_module(bench)

TRACE_HEADER = (
    "vblank,presented,vblanks,total_ms,present_interval_ms,sim_ms,input_step_ms,draw_ms,"
    "present_ms,pace_ms,audio_fill_ms,audio_underruns,audio_overflows,batches,triangles,hazards\n"
)


def _write_fake_trace(path: Path) -> None:
    rows = [
        (100, 1, 16.0, 16.0),
        (101, 1, 16.7, 16.7),
        (102, 1, 18.0, 18.0),
        (103, 1, 19.0, 19.0),
        (104, 1, 25.0, 25.0),
    ]
    lines = [TRACE_HEADER]
    for vblank, presented, total, interval in rows:
        lines.append(
            f"{vblank},{presented},1,{total},{interval},1.0,0.1,0.5,1.2,2.0,10.0,0,0,1,100,0\n"
        )
    path.write_text("".join(lines), encoding="utf-8")


class BenchTests(unittest.TestCase):
    def test_scenarios_are_unique_and_include_suites(self) -> None:
        names = [scenario.name for scenario in bench.SCENARIOS]
        self.assertEqual(len(names), len(set(names)))
        self.assertIn("headless-1x", names)
        self.assertIn("offscreen-unthrottled", names)
        self.assertIn("pacing-visible", names)
        self.assertIn("fx-crt-heavy", names)
        self.assertIn("route-field-1x", names)
        matrix = bench.scenario_by_name("fx-smaa")
        self.assertEqual(matrix.suite, "matrix")
        self.assertEqual(matrix.route, "dauna-start-menu")
        self.assertIn(("video.post_aa", "smaa"), matrix.settings)

    def test_build_command_uses_flags_route_and_settings(self) -> None:
        scenario = bench.scenario_by_name("fx-smaa")
        binary = Path("game") / "bof3-enhanced"
        disc = Path("disc") / "game.cue"
        report = Path("out") / "run.json"
        route = Path("out") / "route.txt"
        cmd = bench.build_command(
            binary,
            scenario,
            disc,
            1200,
            report,
            ["--set", "video.vsync=off"],
            route,
        )
        self.assertEqual(cmd[0], str(binary))
        self.assertEqual(cmd[cmd.index("--disc") + 1], str(disc))
        self.assertEqual(cmd[cmd.index("--report") + 1], str(report))
        self.assertEqual(cmd[cmd.index("--input") + 1], str(route))
        self.assertIn("--frames", cmd)
        self.assertIn("1200", cmd)
        self.assertIn("--offscreen", cmd)
        self.assertNotIn("--frametime-log", cmd)
        self.assertIn("video.post_aa=smaa", cmd)
        self.assertEqual(cmd[-2:], ["--set", "video.vsync=off"])

    def test_run_one_records_trace_and_report_metrics(self) -> None:
        seen_env: dict[str, str] = {}

        def fake_run(cmd, **kwargs):
            seen_env.update(kwargs.get("env", {}))
            report = Path(cmd[cmd.index("--report") + 1])
            report.write_text(
                json.dumps(
                    {
                        "frametime": {
                            "wall_ms_per_presented_frame": {"p50": 16.5, "p99": 17.2},
                            "sim_ms_per_vblank": {"p50": 0.2, "p99": 0.4},
                            "host_presents_per_second": 59.9,
                        }
                    }
                ),
                encoding="utf-8",
            )
            _write_fake_trace(Path(kwargs["env"]["BOF3_FRAMETIME_LOG"]))
            return mock.Mock(returncode=0)

        scenario = bench.Scenario("budget", ("--offscreen",), "budget test")
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(bench.subprocess, "run", side_effect=fake_run),
        ):
            out = Path(tmp) / "out"
            result = bench._run_one(
                Path("game") / "bof3-enhanced",
                scenario,
                Path("disc") / "game.cue",
                100,
                out,
                rep=1,
            )
            self.assertEqual(result["exit_code"], 0)
            self.assertIn("BOF3_FRAMETIME_LOG", seen_env)
            self.assertTrue((out / "runs" / "budget" / "run-1.json").exists())
            self.assertTrue((out / "runs" / "budget" / "run-1.csv").exists())
            metrics = result["metrics"]
            self.assertEqual(metrics["source"], "trace")
            self.assertEqual(metrics["samples"], 5)
            self.assertAlmostEqual(metrics["frame_p50_ms"], 18.0)
            self.assertAlmostEqual(metrics["frame_p999_ms"], 25.0)
            self.assertEqual(metrics["over_110_count"], 2)
            self.assertAlmostEqual(metrics["over_110_pct"], 40.0)
            summary = bench.summarize([bench._aggregate_scenario(scenario, [result])])
            self.assertIn("budget", summary)
            self.assertIn("18.0", summary)

    def test_trace_warmup_filters_early_frames(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp) / "trace.csv"
            _write_fake_trace(trace)
            samples = bench._read_trace(trace, warmup_vblanks=102)
            self.assertEqual(samples, [18.0, 19.0, 25.0])
            metrics = bench._trace_metrics(samples, 16.715, 16.715 * 1.10)
            self.assertEqual(metrics["samples"], 3)
            self.assertEqual(metrics["over_110_count"], 2)

    def test_report_fallback_without_trace(self) -> None:
        scenario = bench.scenario_by_name("pacing-visible")
        report = {
            "frametime": {
                "wall_ms_per_presented_frame": {
                    "p50": 16.5,
                    "p90": 17.0,
                    "p99": 17.2,
                    "p99.9": 17.5,
                    "max": 18.0,
                },
                "sim_ms_per_vblank": {"p50": 0.2},
                "host_presents_per_second": 59.9,
                "samples": 100,
                "over_limit_frames": 1,
                "over_limit_percent": 1.0,
                "frame_budget_ms": 16.715,
            }
        }
        metrics = bench.extract_metrics(
            {"report": report, "trace_path": "/nonexistent/trace.csv", "cpu_s": 2.0}, scenario
        )
        self.assertEqual(metrics["source"], "report")
        self.assertAlmostEqual(metrics["frame_p50_ms"], 16.5)
        self.assertAlmostEqual(metrics["frame_p999_ms"], 17.5)
        self.assertAlmostEqual(metrics["over_110_pct"], 1.0)

    def test_aggregate_and_compare_gate_on_tail_and_exceedance(self) -> None:
        def aggregate(p50: float, p999: float, over: float, cpu: float) -> dict:
            run = {
                "metrics": {
                    "frame_p50_ms": p50,
                    "frame_p999_ms": p999,
                    "over_110_pct": over,
                    "cpu_s": cpu,
                }
            }
            return {
                "scenario": "route-field-1x",
                "aggregate": bench.aggregate_runs([run]),
                "skipped": False,
            }

        baseline = [aggregate(16.7, 17.0, 0.0, 10.0)]
        improved = [aggregate(16.7, 16.9, 0.0, 10.0)]
        ok = bench.compare_results(baseline, improved, max_regression=5.0)
        self.assertIn("OK", ok)
        tail_regression = [aggregate(16.7, 19.0, 0.0, 10.0)]
        self.assertIn("FAILED", bench.compare_results(baseline, tail_regression, 5.0))
        spike = [aggregate(16.7, 17.0, 0.2, 10.0)]
        self.assertIn("FAILED", bench.compare_results(baseline, spike, 5.0))
        skipped = [{"scenario": "route-field-1x", "skipped": True, "aggregate": {}}]
        self.assertIn("| route-field-1x |", bench.summarize(skipped))

    def test_aggregate_uses_median_across_reps(self) -> None:
        runs = [
            {"metrics": {"frame_p50_ms": 16.0, "cpu_s": 5.0}},
            {"metrics": {"frame_p50_ms": 17.0, "cpu_s": 6.0}},
            {"metrics": {"frame_p50_ms": 18.0, "cpu_s": 7.0}},
        ]
        aggregate = bench.aggregate_runs(runs)
        self.assertEqual(aggregate["frame_p50_ms"]["median"], 17.0)
        self.assertEqual(aggregate["frame_p50_ms"]["values"], [16.0, 17.0, 18.0])
        self.assertEqual(aggregate["cpu_s"]["median"], 6.0)


if __name__ == "__main__":
    unittest.main()
