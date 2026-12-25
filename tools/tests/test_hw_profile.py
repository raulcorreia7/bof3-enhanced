import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("hw_profile", ROOT / "hw_profile.py")
hw_profile = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
sys.modules["hw_profile"] = hw_profile
SPEC.loader.exec_module(hw_profile)

TRACE_HEADER = (
    "vblank,presented,vblanks,total_ms,present_interval_ms,sim_ms,input_step_ms,draw_ms,"
    "present_ms,pace_ms,audio_fill_ms,audio_underruns,audio_overflows,batches,triangles,hazards\n"
)


def _write_trace(path: Path) -> None:
    rows = [
        (100, 1, 10.0),
        (250, 1, 11.0),
        (260, 1, 12.0),
        (270, 1, 15.0),
        (280, 1, 20.0),
    ]
    lines = [TRACE_HEADER]
    for vblank, presented, interval in rows:
        lines.append(
            f"{vblank},{presented},1,{interval},{interval},0.5,0.1,0.5,0.5,0.0,10.0,0,0,1,50,0\n"
        )
    path.write_text("".join(lines), encoding="utf-8")


class HwProfileTests(unittest.TestCase):
    def test_parse_max_glibc_and_isa(self) -> None:
        self.assertEqual(
            hw_profile.parse_max_glibc("GLIBC_2.2.5\nGLIBC_2.39\nGLIBC_2.41\nGLIBC_2.34"),
            "2.41",
        )
        self.assertIsNone(hw_profile.parse_max_glibc("no glibc symbols"))

        isa_ok, too_high = hw_profile.parse_x86_isa("Property: x86 ISA needed: x86-64\n")
        self.assertEqual(isa_ok, "ISA needed: x86-64")
        self.assertFalse(too_high)

        isa_v3, too_high_v3 = hw_profile.parse_x86_isa("Property: x86 ISA needed: x86-64-v3\n")
        self.assertEqual(isa_v3, "ISA needed: x86-64-v3")
        self.assertTrue(too_high_v3)

    def test_build_game_command_profiles(self) -> None:
        rpi3 = hw_profile.PROFILES["rpi3"]
        deck = hw_profile.PROFILES["steamdeck"]

        smoke = hw_profile.build_game_command(Path("bin/bof3"), rpi3, None, 100, None)
        self.assertEqual(smoke, ["bin/bof3", "--version"])

        rpi_cmd = hw_profile.build_game_command(
            Path("bin/bof3"), rpi3, Path("game.cue"), 600, Path("report.json")
        )
        self.assertIn("window.width=1280", rpi_cmd)
        self.assertIn("window.height=720", rpi_cmd)
        self.assertIn("video.aa_mode=off", rpi_cmd)
        self.assertIn("video.radiance_cascades=off", rpi_cmd)

        deck_cmd = hw_profile.build_game_command(
            Path("bin/bof3"), deck, Path("game.cue"), 600, Path("report.json")
        )
        self.assertIn("window.width=1280", deck_cmd)
        self.assertIn("window.height=800", deck_cmd)
        self.assertIn("video.widescreen=16_10", deck_cmd)
        self.assertIn("video.radiance_cascades=low", deck_cmd)
        self.assertIn("video.frame_limit=90", deck_cmd)

    def test_wrap_command_uses_available_tools_with_fallback(self) -> None:
        rpi3 = hw_profile.PROFILES["rpi3"]
        with (
            mock.patch.object(hw_profile.shutil, "which", return_value=None),
            mock.patch.object(hw_profile, "_systemd_scope_usable", return_value=False),
        ):
            wrapped, used = hw_profile.wrap_command(["bof3"], rpi3)
            self.assertEqual(wrapped, ["bof3"])
            self.assertEqual(used, [])

        with (
            mock.patch.object(hw_profile.sys, "platform", "linux"),
            mock.patch.object(hw_profile.shutil, "which", return_value="/usr/bin/taskset"),
            mock.patch.object(hw_profile, "_affinity_spec", return_value="0-3"),
            mock.patch.object(hw_profile, "_systemd_scope_usable", return_value=True),
        ):
            wrapped, used = hw_profile.wrap_command(["bof3"], rpi3)
            self.assertEqual(
                wrapped,
                [
                    "systemd-run",
                    "--user",
                    "--scope",
                    "--quiet",
                    "-p",
                    "CPUQuota=200%",
                    "-p",
                    "MemoryMax=512M",
                    "--",
                    "taskset",
                    "-c",
                    "0-3",
                    "bof3",
                ],
            )
            self.assertEqual(len(used), 2)

    def test_compute_rss_drift_and_frame_metrics(self) -> None:
        self.assertEqual(hw_profile.compute_rss_drift([100.0, 101.0]), (None, None, None))
        warmup, end, delta = hw_profile.compute_rss_drift(
            [10.0, 50.0, 80.0, 95.0, 100.0, 102.0, 102.0, 103.0, 103.0, 104.0]
        )
        self.assertEqual(warmup, 102.0)
        self.assertEqual(end, 103.5)
        self.assertEqual(delta, 1.5)

        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp) / "trace.csv"
            _write_trace(trace)
            metrics = hw_profile.extract_frame_metrics(trace, {}, warmup_vblanks=240)
            self.assertEqual(metrics["source"], "trace")
            self.assertEqual(metrics["samples"], 4)
            self.assertEqual(metrics["p50_ms"], 12.0)
            self.assertEqual(metrics["p95_ms"], 20.0)
            self.assertEqual(metrics["p99_ms"], 20.0)

    def test_evaluate_checks_strict_vs_dev_abi(self) -> None:
        deck = hw_profile.PROFILES["steamdeck"]
        run_ok = {"exit_code": 0, "max_rss_mib": 320.0, "rss_growth_mib": 4.0}
        abi_newer = {
            "available": True,
            "glibc_max": "2.41",
            "targets": [
                {
                    "file": "bof3-enhanced",
                    "max_glibc": "2.44",
                    "glibc_ok": False,
                    "isa_needed": "ISA needed: x86-64",
                    "isa_ok": True,
                }
            ],
        }
        dev_checks = hw_profile.evaluate_checks(
            deck, run_ok, abi_newer, strict_abi=False, has_disc=True
        )
        statuses = {c["name"]: c["status"] for c in dev_checks}
        self.assertEqual(statuses["rss_budget"], "pass")
        self.assertEqual(statuses["glibc:bof3-enhanced"], "warn")

        strict_checks = hw_profile.evaluate_checks(
            deck, run_ok, abi_newer, strict_abi=True, has_disc=True
        )
        strict_statuses = {c["name"]: c["status"] for c in strict_checks}
        self.assertEqual(strict_statuses["glibc:bof3-enhanced"], "fail")

    def test_run_profile_writes_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fake_bin = root / "bof3-enhanced"
            fake_bin.write_text("#!/bin/sh\n", encoding="utf-8")
            fake_run = {
                "exit_code": 0,
                "wall_s": 0.2,
                "user_s": 0.1,
                "sys_s": 0.05,
                "cpu_s": 0.15,
                "max_rss_mib": 120.5,
                "rss_samples": 0,
                "rss_warmup_mib": None,
                "rss_end_mib": None,
                "rss_growth_mib": None,
            }
            with (
                mock.patch.object(hw_profile, "run_measured", return_value=fake_run),
                mock.patch.object(hw_profile.bench, "detect_build_type", return_value="Release"),
            ):
                result = hw_profile.run_profile(
                    hw_profile.PROFILES["rpi3"],
                    fake_bin,
                    root / "out",
                    no_affinity=True,
                    no_systemd=True,
                )
            self.assertTrue(result["passed"])
            written = json.loads((root / "out" / "summary.json").read_text(encoding="utf-8"))
            self.assertEqual(written["profile"], "rpi3")
            self.assertTrue((root / "out" / "summary.md").is_file())

    def test_low_end_profile_definition(self) -> None:
        low_end = hw_profile.PROFILES["low-end"]
        self.assertEqual(low_end.cores, 2)
        self.assertEqual(low_end.cpu_quota, "150%")
        self.assertEqual(low_end.memory_max, "384M")
        self.assertEqual(low_end.rss_budget_mib, 192.0)
        cmd = hw_profile.build_game_command(
            Path("bin/bof3"), low_end, Path("game.cue"), 600, Path("report.json")
        )
        self.assertIn("video.scene_preset=vanilla", cmd)
        self.assertIn("video.aa_mode=off", cmd)
        self.assertIn("video.radiance_cascades=off", cmd)

    def test_resolve_single_icd(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            icd_dir = Path(tmp)
            lvp = icd_dir / "lvp_icd.x86_64.json"
            hw = icd_dir / "radeon_icd.json"
            hw32 = icd_dir / "intel_icd.i686.json"
            for path in (lvp, hw, hw32):
                path.write_text("{}", encoding="utf-8")

            # Auto prefers 64-bit hardware ICD over software and 32-bit ICDs.
            self.assertEqual(
                hw_profile.resolve_single_icd("auto", (icd_dir,), env={}),
                hw.resolve(),
            )
            # Respects existing VK_DRIVER_FILES when present.
            self.assertEqual(
                hw_profile.resolve_single_icd(
                    "auto", (icd_dir,), env={"VK_DRIVER_FILES": str(lvp)}
                ),
                lvp.resolve(),
            )
            # Explicit path and substring match.
            self.assertEqual(
                hw_profile.resolve_single_icd(str(lvp), (icd_dir,), env={}),
                lvp.resolve(),
            )
            self.assertEqual(
                hw_profile.resolve_single_icd("radeon", (icd_dir,), env={}),
                hw.resolve(),
            )
            with self.assertRaisesRegex(ValueError, "Vulkan ICD not found"):
                hw_profile.resolve_single_icd("missing_gpu", (icd_dir,), env={})

    def test_wrap_command_container_mode(self) -> None:
        low_end = hw_profile.PROFILES["low-end"]
        with mock.patch.object(
            hw_profile, "detect_container_runtime", return_value="/usr/bin/podman"
        ):
            wrapped, used = hw_profile.wrap_command(
                ["/app/bof3", "--version"],
                low_end,
                container_image="ubuntu:24.04",
                env_overrides={"VK_DRIVER_FILES": "/etc/vulkan/icd.d/radeon_icd.json"},
                mounts=[(Path("/app"), "ro"), (Path("/app"), "rw")],
                workdir=Path("/app"),
            )
        self.assertEqual(wrapped[:4], ["/usr/bin/podman", "run", "--rm", "--network=none"])
        self.assertIn("--cpus", wrapped)
        self.assertEqual(wrapped[wrapped.index("--cpus") + 1], "1.5")
        self.assertEqual(wrapped[wrapped.index("--memory") + 1], "384M")
        self.assertEqual(wrapped[wrapped.index("--memory-swap") + 1], "384M")
        self.assertIn("-v", wrapped)
        self.assertEqual(wrapped.count("-v"), 1)
        self.assertIn("VK_DRIVER_FILES=/etc/vulkan/icd.d/radeon_icd.json", wrapped)
        self.assertEqual(wrapped[-3:], ["ubuntu:24.04", "/app/bof3", "--version"])
        self.assertEqual(used, ["podman(image=ubuntu:24.04,cpus=1.5,memory=384M)"])

        with (
            mock.patch.object(hw_profile, "detect_container_runtime", return_value=None),
            self.assertRaisesRegex(RuntimeError, "Container runtime not found"),
        ):
            hw_profile.wrap_command(["bof3"], low_end, container_image="ubuntu:24.04")

    def test_run_profile_sets_single_icd_env_and_parse_args(self) -> None:
        args = hw_profile.parse_args(
            ["--profile", "low-end", "--single-icd", "--container", "ubuntu:24.04"]
        )
        self.assertEqual(args.profile, "low-end")
        self.assertEqual(args.single_icd, "auto")
        self.assertEqual(args.container, "ubuntu:24.04")

        args_explicit = hw_profile.parse_args(
            ["--profile", "steamdeck", "--single-icd", "/tmp/radeon_icd.json"]
        )
        self.assertEqual(args_explicit.single_icd, "/tmp/radeon_icd.json")

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fake_bin = root / "bof3-enhanced"
            fake_bin.write_text("#!/bin/sh\n", encoding="utf-8")
            icd = root / "radeon_icd.json"
            icd.write_text("{}", encoding="utf-8")
            captured_env: dict[str, str] = {}

            def fake_run(_cmd, env, _log_path, *, sample_rss=False):
                captured_env.update(env)
                return {
                    "exit_code": 0,
                    "wall_s": 0.1,
                    "user_s": 0.05,
                    "sys_s": 0.02,
                    "cpu_s": 0.07,
                    "max_rss_mib": 90.0,
                    "rss_samples": 0,
                    "rss_warmup_mib": None,
                    "rss_end_mib": None,
                    "rss_growth_mib": None,
                }

            with (
                mock.patch.object(hw_profile, "run_measured", side_effect=fake_run),
                mock.patch.object(hw_profile.bench, "detect_build_type", return_value="Release"),
            ):
                result = hw_profile.run_profile(
                    hw_profile.PROFILES["low-end"],
                    fake_bin,
                    root / "out",
                    no_affinity=True,
                    no_systemd=True,
                    single_icd=str(icd),
                )
            self.assertTrue(result["passed"])
            self.assertEqual(captured_env["VK_DRIVER_FILES"], str(icd.resolve()))
            self.assertEqual(captured_env["VK_ICD_FILENAMES"], str(icd.resolve()))
            self.assertEqual(result["single_icd"], str(icd.resolve()))
            summary_md = (root / "out" / "summary.md").read_text(encoding="utf-8")
            self.assertIn("Vulkan single ICD:", summary_md)


if __name__ == "__main__":
    unittest.main()
