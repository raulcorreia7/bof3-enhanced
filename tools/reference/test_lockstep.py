"""Unit tests for tools/reference/lockstep.py."""

from __future__ import annotations

import io
import os
import sys
import tempfile
import unittest
from argparse import Namespace
from contextlib import redirect_stdout
from dataclasses import replace
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lockstep


def _make_row(frame: int, seed: int = 0, display: bool = False) -> lockstep.DigestRow:
    return lockstep.DigestRow(
        vblank=frame,
        ram=f"{0x1000 + frame + seed:016x}",
        scratchpad=f"{0x2000 + frame + seed:016x}",
        vram=f"{0x3000 + frame + seed:016x}",
        spu_ram=f"{0x4000 + frame + seed:016x}",
        audio_pcm=f"{0x5000 + frame + seed:016x}",
        display=display,
    )


class LockstepTest(unittest.TestCase):
    def test_parse_digest_log_with_header(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "digests.tsv"
            path.write_text(
                "frame\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n"
                "1\t0000000000000001\t0000000000000002\t0000000000000003\t0000000000000004\t0000000000000005\t0\n"
                "2\t0000000000000011\t0000000000000012\t0000000000000013\t0000000000000014\t0000000000000015\t1\n",
                encoding="utf-8",
            )
            rows = lockstep.parse_digest_log(path)
            self.assertEqual(len(rows), 2)
            self.assertEqual(
                (rows[0].vblank, rows[0].vram, rows[0].display), (1, "0000000000000003", False)
            )
            self.assertEqual(
                (rows[1].vblank, rows[1].audio_pcm, rows[1].display), (2, "0000000000000015", True)
            )

    def test_identical_series_passes(self) -> None:
        rows = [_make_row(i) for i in range(1, 25)]
        res = lockstep.compare_digests("boot", rows, rows)
        self.assertTrue(res.passed)
        self.assertEqual(res.compared_vblanks, 24)
        self.assertIsNone(res.first_divergence)
        self.assertTrue(all(v is None for v in res.per_domain_first.values()))

    def test_bisect_finds_earliest_divergence_even_if_later_reconverges(self) -> None:
        expected = [_make_row(i) for i in range(1, 50)]
        actual = list(expected)
        actual[17] = lockstep.DigestRow(
            vblank=expected[17].vblank,
            ram=expected[17].ram,
            scratchpad=expected[17].scratchpad,
            vram="deadbeefdeadbeef",
            spu_ram=expected[17].spu_ram,
            audio_pcm="cafebabecafebabe",
        )
        res = lockstep.compare_digests("title", expected, actual)
        self.assertFalse(res.passed)
        self.assertIsNotNone(res.first_divergence)
        assert res.first_divergence is not None
        self.assertEqual(res.first_divergence.index, 17)
        self.assertEqual(res.first_divergence.actual_vblank, 18)
        self.assertEqual(res.first_divergence.domains, ("vram", "audio_pcm"))
        self.assertIsNone(res.per_domain_first["ram"])
        self.assertEqual(res.per_domain_first["vram"], 18)
        self.assertEqual(res.per_domain_first["audio_pcm"], 18)

    def test_silent_block_lengths_explain_but_do_not_mask_pcm_failure(self) -> None:
        row = _make_row(1)
        expected = replace(row, audio_pcm="77a833688e050a65")
        actual = replace(row, audio_pcm="761fef1bf4f799f5")
        result = lockstep.compare_digests("silence", [expected], [actual])
        self.assertFalse(result.passed)
        self.assertIn(
            "silent stereo frames: expected=740  actual=737",
            lockstep.format_divergence_detail(result),
        )
        other = lockstep.compare_digests("other", [expected], [row])
        self.assertNotIn("silent stereo frames", lockstep.format_divergence_detail(other))

    def test_vblank_offset_alignment(self) -> None:
        expected = [_make_row(i) for i in range(1, 20)]
        actual = [_make_row(0, seed=99), _make_row(0, seed=100), *expected]
        res = lockstep.compare_digests("offset", expected, actual, vblank_offset=2)
        self.assertTrue(res.passed)
        self.assertEqual(res.compared_vblanks, len(expected))

    def test_display_event_ignores_one_vblank_blips(self) -> None:
        pattern = [0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1]
        rows = [_make_row(i + 1, display=bool(on)) for i, on in enumerate(pattern)]
        self.assertEqual(lockstep.display_edges(rows), [4, 11])
        self.assertEqual(lockstep.event_vblank(rows, "display:2"), 11)
        self.assertIsNone(lockstep.event_vblank(rows, "display:3"))

    def test_reference_reports_raw_display_pulse_and_aligned_vram_separately(self) -> None:
        ref = [_make_row(i, display=i in (3, 4, 6) or i >= 9) for i in range(1, 13)]
        # Blank at 4 instead of 5, then start the second display at 10 instead of 9.
        port = list(ref)
        port[3] = replace(ref[3], display=False)
        port[4] = replace(ref[4], display=True, vram="early")
        port[8] = replace(ref[8], display=False)
        port[9] = replace(ref[8], vblank=10)
        port[10] = replace(ref[9], vblank=11, vram="changed")
        port[11] = replace(ref[10], vblank=12)
        args = lockstep._build_arg_parser().parse_args(
            ["--mode", "reference", "--checkpoints", "12"]
        )
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(lockstep, "run_port_digest", return_value=port),
            patch.object(lockstep, "run_reference_digest", return_value=ref),
            patch.object(lockstep, "compare_vram", return_value=[]),
            patch.object(lockstep.subprocess, "run"),
            redirect_stdout(io.StringIO()) as output,
        ):
            result, failures = lockstep._run_reference_scenario(
                args, Path(tmp), "boot", 12, Path(tmp)
            )
        self.assertIn(
            "first display-enable difference at VBlank 4 (reference=1, port=0)", output.getvalue()
        )
        self.assertIn(
            "first aligned VRAM hash difference (reference VBlank 10, port VBlank 11)",
            output.getvalue(),
        )
        self.assertEqual(result.compared_vblanks, 3)
        self.assertTrue(result.passed)
        self.assertEqual(failures, [])

    def test_cli_compare_mode_and_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            a = Path(tmp) / "a.tsv"
            b = Path(tmp) / "b.tsv"
            content = (
                "frame\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\n"
                "1\t000000000000000a\t000000000000000b\t000000000000000c\t000000000000000d\t000000000000000e\n"
            )
            a.write_text(content, encoding="utf-8")
            b.write_text(content, encoding="utf-8")
            exit_code = lockstep.main(
                ["--mode", "compare", "--baseline", str(a), "--candidate", str(b)]
            )
            self.assertEqual(exit_code, 0)

    @unittest.skipUnless(
        os.environ.get("REFERENCE_LATE_RESTORE_BIN"),
        "set REFERENCE_LATE_RESTORE_BIN and BOF3_DISC to test late restores",
    )
    def test_late_restore_matches_uninterrupted_run(self) -> None:
        """Check both the boot prefix and the continuation of fresh-process restores."""
        end = 3000
        for scenario in ("boot", "first-bank", "title", "attract"):
            checkpoint = lockstep.SCENARIOS[scenario]
            with (
                self.subTest(scenario=scenario, checkpoint=checkpoint),
                tempfile.TemporaryDirectory() as tmp,
            ):
                status = lockstep.main(
                    [
                        "--mode",
                        "save-state",
                        "--port-bin",
                        os.environ["REFERENCE_LATE_RESTORE_BIN"],
                        "--scenario-name",
                        scenario,
                        "--out-dir",
                        tmp,
                        "--frames",
                        str(end),
                        "--snapshot-at",
                        str(checkpoint),
                        "--min-vblanks",
                        str(end - checkpoint),
                    ]
                )
                with self.subTest(phase="prefix"):
                    reference = lockstep.parse_digest_log(Path(tmp) / f"{scenario}.ref.tsv")
                    resumed = lockstep.parse_digest_log(Path(tmp) / f"{scenario}.resumed.tsv")
                    # Saving can wait for the next snapshot boundary after the requested VBlank.
                    saved = lockstep.parse_digest_log(Path(tmp) / f"{scenario}.snap-a.tsv")
                    self.assertTrue(saved)
                    saved_at = saved[-1].vblank
                    prefix = [row for row in resumed if row.vblank <= saved_at]
                    self.assertTrue(prefix)
                    self.assertEqual(prefix, reference[: len(prefix)])
                    # Boot can save and load at the same first eligible boundary.
                    # Late cases must actually skip ahead to exercise a timeline change.
                    if scenario != "boot":
                        self.assertLess(prefix[-1].vblank, saved_at)
                    self.assertEqual(saved, reference[: len(saved)])
                    self.assertLess(len(prefix), len(resumed), "missing first resumed VBlank")
                    self.assertEqual(resumed[len(prefix)].vblank, saved_at + 1)
                with self.subTest(phase="continuation"):
                    self.assertEqual(status, 0)

    def test_save_state_mode_skips_without_disc(self) -> None:
        exit_code = lockstep.main(
            [
                "--mode",
                "save-state",
                "--skip-without-disc",
                "--disc",
                "/nonexistent/bof3.cue",
                "--frames",
                "2400",
                "--snapshot-at",
                "450",
            ]
        )
        self.assertEqual(exit_code, lockstep.SKIP_EXIT_CODE)

    def test_reference_forwards_route_and_memcard_and_preserves_full_range(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            disc = root / "disc.cue"
            script = root / "route.txt"
            mcr = root / "card.mcr"
            script.write_text("at 2 hold start for 4\n", encoding="utf-8")
            rows = [_make_row(i, display=(i == 3)) for i in range(1, 11)]
            args = Namespace(
                input_script=script,
                port_bin=root / "bof3-enhanced",
                disc=disc,
                mcr=mcr,
                sync="display:1",
                checkpoints="7",
                timeout=30,
                domains=None,
            )
            stale_port_dump = root / "scripted.port-10.ppm"
            stale_reference_dump = root / "scripted.ref-7.ppm"
            stale_port_dump.write_bytes(b"old port output")
            stale_reference_dump.write_bytes(b"old reference output")
            with (
                patch.object(
                    lockstep, "run_port_digest", side_effect=[rows, rows[:-1]]
                ) as port_run,
                patch.object(lockstep, "run_reference_digest", return_value=rows) as ref_run,
                patch.object(lockstep, "compare_vram", return_value=[]),
                patch.object(lockstep.subprocess, "run") as reference_run,
            ):
                result, failures = lockstep._run_reference_scenario(
                    args, root, "scripted", 10, root
                )
                short, errors = lockstep._run_reference_scenario(args, root, "short", 10, root)
            self.assertFalse(short.passed)
            self.assertIn("port digest covers 9 rows", errors[0])
            self.assertTrue(result.passed)
            self.assertEqual(failures, [])
            self.assertEqual(port_run.call_args.args[2], 11)
            self.assertEqual(port_run.call_args.kwargs["vram_at"], "7,10")
            self.assertEqual(port_run.call_args.kwargs["mcr"], mcr)
            self.assertEqual(port_run.call_args.kwargs["input_script"], script)
            recording = root / "scripted.port.input.txt"
            self.assertEqual(port_run.call_args_list[0].kwargs["record_input"], recording)
            self.assertEqual(ref_run.call_args_list[0].kwargs["check_input"], recording)
            self.assertEqual(ref_run.call_args_list[0].kwargs["input_script"], script)
            reference_cmd = reference_run.call_args.args[0]
            self.assertEqual(reference_cmd[-4:], ["--mcr", str(mcr), "--input", str(script)])
            self.assertFalse(stale_port_dump.exists())
            self.assertFalse(stale_reference_dump.exists())


class ReferenceOptInTest(unittest.TestCase):
    def _enabled(self, choice: str | None, fetch_code: int = 0) -> tuple[bool, int]:
        env = {k: v for k, v in os.environ.items() if k != lockstep.REFERENCE_OPT_IN}
        if choice is not None:
            env[lockstep.REFERENCE_OPT_IN] = choice
        fetched = Namespace(returncode=fetch_code)
        with (
            patch.dict(os.environ, env, clear=True),
            patch.object(lockstep.shutil, "which", return_value="/usr/bin/cargo"),
            patch.object(lockstep.subprocess, "run", return_value=fetched) as run,
        ):
            return lockstep.reference_enabled(), run.call_count

    def test_off_never_asks_cargo(self) -> None:
        self.assertEqual(self._enabled("0"), (False, 0))

    def test_on_allows_a_fetch(self) -> None:
        self.assertEqual(self._enabled("1", fetch_code=101), (True, 0))

    def test_unset_follows_the_offline_cache(self) -> None:
        self.assertEqual(self._enabled(None, fetch_code=0), (True, 1))
        self.assertEqual(self._enabled(None, fetch_code=101), (False, 1))

    def test_build_refuses_without_the_source(self) -> None:
        with (
            patch.object(lockstep, "reference_enabled", return_value=False),
            patch.object(lockstep.subprocess, "run") as run,
            self.assertRaises(SystemExit),
        ):
            lockstep.build_reference_bins()
        run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
