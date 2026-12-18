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


class BenchTests(unittest.TestCase):
    def test_scenarios_are_unique_and_include_headless(self) -> None:
        names = [scenario.name for scenario in bench.SCENARIOS]
        self.assertEqual(len(names), len(set(names)))
        self.assertIn("headless-1x", names)
        self.assertIn("offscreen-unthrottled", names)

    def test_build_command_uses_flags_and_report(self) -> None:
        scenario = bench.scenario_by_name("offscreen-turbo4")
        binary = Path("game") / "bof3-enhanced"
        disc = Path("disc") / "game.cue"
        report = Path("out") / "run.json"
        cmd = bench.build_command(
            binary,
            scenario,
            disc,
            1200,
            report,
            ["--set", "video.vsync=off"],
        )
        self.assertEqual(cmd[0], str(binary))
        self.assertEqual(cmd[cmd.index("--disc") + 1], str(disc))
        self.assertEqual(cmd[cmd.index("--report") + 1], str(report))
        self.assertIn("--frames", cmd)
        self.assertIn("1200", cmd)
        self.assertIn("--offscreen", cmd)
        self.assertIn("--turbo", cmd)
        self.assertEqual(cmd[-2:], ["--set", "video.vsync=off"])

    def test_run_one_records_process_and_report_metrics(self) -> None:
        def fake_run(cmd, **kwargs):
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
            return mock.Mock(returncode=0)

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(bench.subprocess, "run", side_effect=fake_run),
        ):
            out = Path(tmp) / "out"
            result = bench._run_one(
                Path("game") / "bof3-enhanced",
                bench.scenario_by_name("offscreen-1x"),
                Path("disc") / "game.cue",
                100,
                out,
            )
            self.assertEqual(result["exit_code"], 0)
            self.assertTrue((out / "offscreen-1x.json").exists())
            summary = bench.summarize([result])
            self.assertIn("offscreen-1x", summary)
            self.assertIn("16.5", summary)
            self.assertIn("59.9", summary)

    def test_compare_reports_regression(self) -> None:
        baseline = [
            {
                "scenario": "headless-1x",
                "user_s": 1.0,
                "sys_s": 0.0,
                "max_rss_mb": 100.0,
                "report": {"frametime": {"wall_ms_per_presented_frame": {"p50": 16.0}}},
            }
        ]
        current = [
            {
                "scenario": "headless-1x",
                "user_s": 1.5,
                "sys_s": 0.0,
                "max_rss_mb": 100.0,
                "report": {"frametime": {"wall_ms_per_presented_frame": {"p50": 19.0}}},
            }
        ]
        table = bench.compare_results(baseline, current, max_regression=10.0)
        self.assertIn("FAILED", table)
        ok = bench.compare_results(baseline, current, max_regression=60.0)
        self.assertIn("OK", ok)


if __name__ == "__main__":
    unittest.main()
