"""Unit tests for the declarative TOML simulation suite and runner."""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
SIM_PATH = REPO_ROOT / "tools/simulate.py"
SPEC = importlib.util.spec_from_file_location("simulate", SIM_PATH)
assert SPEC is not None and SPEC.loader is not None
simulate = importlib.util.module_from_spec(SPEC)
sys.modules["simulate"] = simulate
SPEC.loader.exec_module(simulate)


class SimulateSuiteTest(unittest.TestCase):
    def test_expand_default_suite_covers_extreme_permutations(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        ids = {c.case_id for c in cases}
        self.assertIn("frontier-new-game", ids)
        self.assertIn("frontier-idle-title", ids)
        self.assertIn("frontier-dauna-exit", ids)
        self.assertIn("slice-no-disc", ids)
        self.assertIn("slice-title-budget", ids)
        self.assertIn("slice-boot-cue", ids)
        self.assertIn("slice-quiet-log", ids)
        self.assertTrue(all(c.description for c in cases))
        self.assertTrue(all(c.tier in ("quick", "long") for c in cases))

        area_lead = [c for c in cases if c.case_id.startswith("extreme-area-lead__")]
        self.assertEqual(len(area_lead), 200 * 8)
        battles = [c for c in cases if c.case_id.startswith("extreme-battle-levels__")]
        self.assertEqual(len(battles), 56 * 2)
        magic = [c for c in cases if c.case_id.startswith("extreme-magic-summons__")]
        self.assertEqual(len(magic), 124)
        scenarios = [c for c in cases if c.case_id.startswith("extreme-scenarios__")]
        self.assertEqual(len(scenarios), 20)

    def test_command_uses_mute_audio_headless_and_live_audio_on_watch(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id == "frontier-new-game")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            cmd_headless, audio_path = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                tmp_dir,
                watch=False,
                snapshot_override=None,
            )
            self.assertIn("--vanilla", cmd_headless)
            self.assertIn("--headless", cmd_headless)
            self.assertIn("--mute-audio", cmd_headless)
            self.assertIsNotNone(audio_path)

            cmd_watch, watch_audio = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                tmp_dir,
                watch=True,
                snapshot_override=None,
            )
            self.assertNotIn("--headless", cmd_watch)
            self.assertNotIn("--mute-audio", cmd_watch)
            self.assertIsNone(watch_audio)

    def test_bundle_metadata_parses_rng_mode(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            bt = Path(tmp) / "backtrace.txt"
            bt.write_text(
                "vsync: 37632\nfast_cd_load: true\nrng_mode: permuted\n", encoding="utf-8"
            )
            self.assertEqual(simulate._parse_bundle_metadata(bt), (37632, True, "permuted"))
            bt.write_text("vsync: 5\nrng_mode: bogus\n", encoding="utf-8")
            self.assertEqual(simulate._parse_bundle_metadata(bt), (5, False, None))
            self.assertEqual(
                simulate._parse_bundle_metadata(Path(tmp) / "missing.txt"), (0, False, None)
            )

    def test_base_cmd_vanilla_is_optional(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            vanilla = simulate._build_base_cmd(Path("/bin/bof3"), Path("/disc.cue"), Path(tmp))
            self.assertIn("--vanilla", vanilla)
            mixed = simulate._build_base_cmd(
                Path("/bin/bof3"),
                Path("/disc.cue"),
                Path(tmp),
                vanilla=False,
                extra_args=["--rng-mode", "xoshiro"],
            )
            self.assertNotIn("--vanilla", mixed)
            self.assertIn("--rng-mode", mixed)

    def test_story_command_replaces_stale_checkpoint_only_in_headless_mode(self):
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id == "h3-bunyan-plate")
        with tempfile.TemporaryDirectory() as tmp:
            snapshot = Path(tmp) / "checkpoint.bin"
            snapshot.write_bytes(b"stale")
            args = (case, Path("/bin/bof3"), Path("/disc.cue"), Path(tmp))
            watch, _ = simulate.build_case_command(*args, watch=True, snapshot_override=None)
            self.assertNotIn("--save-snapshot", watch)
            self.assertTrue(snapshot.exists())
            cmd, _ = simulate.build_case_command(*args, watch=False, snapshot_override=None)
            self.assertEqual(cmd[cmd.index("--save-snapshot") + 1], str(snapshot))
            self.assertFalse(snapshot.exists())

    def test_dauna_route_states_its_non_vanilla_switch(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id == "frontier-dauna-exit")
        with tempfile.TemporaryDirectory() as tmp:
            cmd, _ = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                Path(tmp),
                watch=False,
                snapshot_override=None,
            )
        self.assertEqual(cmd[cmd.index("--vanilla") + 1], "--fast-cd-load")
        self.assertIn("image:emi/boss/boss004/13+1700", cmd[cmd.index("--shot") + 1])

    def test_random_input_case_has_no_route(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id.startswith("soak-boot__seed-1"))
        with tempfile.TemporaryDirectory() as tmp:
            cmd, _ = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/d.cue"),
                Path(tmp),
                watch=False,
                snapshot_override=None,
            )
        self.assertEqual(cmd[cmd.index("--seed") + 1], "1")
        self.assertNotIn("--input", cmd)

    def test_isolated_env_never_targets_home_xdg(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            case_dir = Path(tmp) / "case1"
            env = simulate.build_isolated_env(case_dir, watch=False)
            self.assertEqual(env["XDG_DATA_HOME"], str(case_dir / "xdg"))
            self.assertEqual(env["XDG_CONFIG_HOME"], str(case_dir / "xdg"))
            self.assertEqual(env["SDL_VIDEO_DRIVER"], "offscreen")
            self.assertEqual(env["SDL_AUDIO_DRIVER"], "dummy")


class SaveCheckpointTest(unittest.TestCase):
    def test_only_verified_cards_are_returned(self) -> None:
        cases = {
            "valid": None,
            "no_card": "did not write",
            "no_occupied_slot": "save export exited 1",
            "corrupt_save": "did not verify the checksum",
            "missing_export": "could not validate the card during save export",
            "import_failure": "save import exited 1",
            "changed_card": "roundtrip changed the card",
        }
        for scenario, expected_error in cases.items():
            with self.subTest(scenario=scenario):
                self.check_checkpoint(scenario, expected_error)

    def check_checkpoint(self, scenario: str, expected_error: str | None) -> None:
        original = b"checkpoint card"
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            verification_paths: list[Path] = []

            def run(cmd, *, env, **kwargs):
                if cmd[1] == "--save-export":
                    copy, export = map(Path, cmd[2:])
                    self.assertEqual(copy.read_bytes(), original)
                    self.assertFalse(copy.is_relative_to(root))
                    verification_paths.extend([copy, export])
                    if scenario == "no_occupied_slot":
                        raise subprocess.CalledProcessError(1, cmd)
                    if scenario != "missing_export":
                        export.write_text(
                            json.dumps({"checksum_valid": scenario != "corrupt_save"}),
                            encoding="utf-8",
                        )
                elif cmd[1] == "--save-import":
                    if scenario == "import_failure":
                        raise subprocess.CalledProcessError(1, cmd)
                    if scenario == "changed_card":
                        Path(cmd[2]).write_bytes(b"changed")
                elif scenario != "no_card":
                    (Path(env["BOF3_SAVE_DIR"]) / "card1.mcr").write_bytes(original)
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

            with patch.object(simulate.subprocess, "run", side_effect=run):
                card, error = simulate.prepare_save_checkpoint(
                    "h3-camp-save", 1, Path("/bin/bof3"), Path("/disc.cue"), root
                )

            if expected_error is None:
                self.assertIsNone(error)
                self.assertEqual(card, root / "_checkpoints/h3-camp-save/saves/card1.mcr")
            else:
                self.assertIsNone(card)
                self.assertIn(expected_error, error or "")
            generated = root / "_checkpoints/h3-camp-save/saves/card1.mcr"
            if scenario != "no_card":
                self.assertEqual(generated.read_bytes(), original)
                self.assertEqual(len(verification_paths), 2)
            self.assertFalse(any(path.exists() for path in verification_paths))


if __name__ == "__main__":
    unittest.main()
