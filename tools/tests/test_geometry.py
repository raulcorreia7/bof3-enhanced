"""Fault injection for the geometry route oracle."""

import os
import sys
import tempfile
import unittest
from collections import Counter
from dataclasses import replace
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import check_geometry
from check_geometry import Surface, measure


def quad(x, offset=0, sprite=False):
    points = ((x, 0), (x + 8, 0), (x, 8), (x + 8, 8))
    moved = tuple((a + offset, b) for a, b in points)
    return Surface(1 if sprite else x + 1, sprite, (0, 0), points, points, moved, True)


class GeometryChecks(unittest.TestCase):
    def test_shared_edge(self):
        for shift, expected in ((0, 0), (0.5, 64)):
            counts = Counter()
            measure([quad(0), quad(8, shift)], {}, 4, counts)
            self.assertEqual(counts["edges"], 1)
            self.assertEqual(counts["crack_pixels"], expected)

    def test_split_cells(self):
        counts = Counter()
        measure([quad(0, 1, True), quad(8, 0, True)], {}, 4, counts)
        self.assertEqual(counts["split_cells"], 4)

    def test_backing_layer(self):
        surface = replace(quad(0, 0.5), sources=(1, 2, 3, 4))
        backing = replace(quad(0), sources=(0, 0, 0, 0))
        for pair in ([surface, backing], [backing, surface]):
            counts = Counter()
            measure(pair, {}, 4, counts)
            self.assertEqual(counts["layer_mismatches"], 1)

    def test_wrong_midpoint(self):
        counts = Counter()
        measure([quad(0, 2)], {1: quad(0)}, 4, counts)
        self.assertEqual(counts["bad_midpoints"], 4)

    def test_curved_preprojection_midpoint_allowed(self):
        counts = Counter()
        measure([quad(0, 0.7)], {1: quad(0)}, 4, counts)
        self.assertEqual(counts["bad_midpoints"], 0)
        self.assertEqual(counts["midpoints"], 4)

    def test_main_skips_without_disc(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertEqual(check_geometry.main(["./bof3-enhanced", "--case", "1x-raw"]), 77)

    def test_main_dispatches_single_cases_with_shared_ref(self):
        calls = []
        fake_frames = {tick: [] for tick in check_geometry.TICKS}

        def fake_run(binary, root, scale, smooth, copy_log=None):
            calls.append((binary, scale, smooth, copy_log))
            if copy_log is not None:
                copy_log.parent.mkdir(parents=True, exist_ok=True)
                copy_log.write_text("7251 1 false 0 0 false 0 0 0 0 0 0 0\n", encoding="utf-8")
            return fake_frames

        with tempfile.TemporaryDirectory() as tmp:
            ref_path = Path(tmp) / "ref.log"
            with (
                mock.patch.dict(os.environ, {"BOF3_DISC": "/fake/disc.cue"}),
                mock.patch.object(check_geometry, "run", side_effect=fake_run),
                mock.patch.object(check_geometry, "check", return_value=0) as check_mock,
            ):
                rc = check_geometry.main(
                    ["./bof3-enhanced", "--case", "1x-raw", "--write-ref", str(ref_path)]
                )
                self.assertEqual(rc, 0)
                self.assertTrue(ref_path.is_file())
                self.assertEqual(calls, [("./bof3-enhanced", 1, False, ref_path)])

                calls.clear()
                rc = check_geometry.main(
                    ["./bof3-enhanced", "--case", "4x-smooth", "--ref", str(ref_path)]
                )
                self.assertEqual(rc, 0)
                self.assertEqual(calls, [("./bof3-enhanced", 4, True, None)])
                _, _, _, parsed_ref = check_mock.call_args.args
                self.assertIn(7251, parsed_ref)

    def test_run_disables_default_combat_scaling(self):
        captured = []

        def fake_subprocess_run(cmd, env=None, check=False):
            captured.append(cmd)
            (Path(env["GPU_GEOMETRY_TRACE"])).write_text("", encoding="utf-8")

        with tempfile.TemporaryDirectory() as tmp:
            with (
                mock.patch.dict(os.environ, {"BOF3_DISC": "/fake/disc.cue"}),
                mock.patch.object(check_geometry.subprocess, "run", side_effect=fake_subprocess_run),
            ):
                check_geometry.run("./bof3-enhanced", Path(tmp), 1, False)
        self.assertEqual(len(captured), 1)
        cmd = captured[0]
        self.assertIn("cheats.monster_level_scaling=off", cmd)
        self.assertIn("cheats.leveling_speed=100", cmd)
