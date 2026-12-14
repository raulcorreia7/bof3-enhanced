"""Synthetic VBlank digest rows and Enhanced RGB capture reports."""

import json
import sys
import tempfile
import unittest
from io import StringIO
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import timing  # noqa: E402

HEADER = "vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n"


def row(vblank: int, vram: int, display: int = 1) -> str:
    hashes = (vblank, 2, vram, 4, vblank)
    return f"{vblank}\t" + "".join(f"{h:016x}\t" for h in hashes) + f"{display}\n"


class TimingTest(unittest.TestCase):
    def test_long_unchanged_run_then_change_is_only_vram_evidence(self) -> None:
        samples = "".join(row(i, 7) for i in range(1, 101)) + row(101, 9) + row(102, 9)
        result = timing.analyze(StringIO(HEADER + samples))
        self.assertEqual(result["rows"], 102)
        self.assertEqual(result["equal_vram_intervals"], 100)
        self.assertEqual(result["longest_equal_vram_intervals"], 99)
        self.assertEqual(result["changed_vram_intervals"], 1)
        for key in (
            "repeated_displays",
            "frame_submissions",
            "ordering_table_submissions",
            "changed_poses",
            "host_presents",
        ):
            self.assertIsNone(result[key])

    def test_gap_duplicate_and_rewind_restart_comparisons(self) -> None:
        samples = row(1, 7) + row(2, 7) + row(5, 7) + row(5, 8) + row(1, 7) + row(2, 7)
        result = timing.analyze(StringIO(HEADER + samples))
        self.assertEqual(result["vblank_discontinuities"], 3)
        self.assertEqual(result["changed_vram_intervals"], 0)
        self.assertEqual(result["equal_vram_intervals"], 2)
        self.assertEqual(result["longest_equal_vram_intervals"], 1)

    def test_display_off_and_failed_readbacks_break_runs(self) -> None:
        samples = row(1, 7) + row(2, 7, 0) + row(3, 7) + row(4, 0) + row(5, 0) + row(6, 8)
        result = timing.analyze(StringIO(HEADER + samples))
        self.assertEqual(result["display_off_rows"], 1)
        self.assertEqual(result["unavailable_vram_rows"], 2)
        self.assertEqual(result["equal_vram_intervals"], 0)
        self.assertEqual(result["changed_vram_intervals"], 0)

    def test_pause_or_host_stall_adds_no_digest_rows(self) -> None:
        # A pause can redraw the host UI without advancing the machine.
        result = timing.analyze(StringIO(HEADER + row(42, 7)))
        self.assertEqual(result["equal_vram_intervals"], 0)
        self.assertEqual(result["changed_vram_intervals"], 0)
        self.assertIsNone(result["host_presents"])

    def test_vblank_counter_is_unsigned_64_bit(self) -> None:
        maximum = (1 << 64) - 1
        samples = HEADER + row(maximum - 1, 7) + row(maximum, 7)
        self.assertEqual(timing.analyze(StringIO(samples))["equal_vram_intervals"], 1)
        for invalid in (-1, maximum + 1):
            # Keep all five digests valid so only the counter fails validation.
            bad = row(0, 7).replace("0\t", f"{invalid}\t", 1)
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, "line 4"):
                timing.analyze(StringIO(samples + bad))

    def test_missing_display_or_corrupt_samples_are_rejected(self) -> None:
        for text in (
            "",
            HEADER,
            HEADER.removesuffix("\tdisplay\n") + "\n",
            HEADER + row(1, 7).removesuffix("\t1\n"),
            HEADER + row(1, 7, 2),
            HEADER + row(1, 7).replace("0000000000000007", "bad"),
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                timing.analyze(StringIO(text))


class CaptureTimingTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def report(self, *ticks: int) -> None:
        shots = [{"vblank": tick} for tick in ticks]
        report = {"vblanks": ticks[-1], "artifacts": {"shots": shots}}
        (self.folder / "report.json").write_text(json.dumps(report), encoding="utf-8")

    def compare(self, samples: str, *frames: bytes) -> dict:
        images = [timing.PngImage(len(rgb) // 3, 1, 8, 2, 3, rgb) for rgb in frames]
        with patch.object(timing, "parse_png", side_effect=images) as read:
            result = timing.analyze(StringIO(HEADER + samples), self.folder)
            self.assertEqual(read.call_count, len(images))
        return result["captures"]

    def test_page_switch_and_offscreen_write(self) -> None:
        self.report(1, 2, 3, 4)
        samples = row(1, 7) + row(2, 7) + row(3, 8) + row(4, 8)
        result = self.compare(samples, b"aaa", b"bbb", b"bbb", b"aaa")
        self.assertEqual(result["enabled_captures"], 4)
        self.assertEqual(result["changed_rgb_intervals"], 2)
        self.assertEqual(result["repeated_rgb_intervals"], 1)
        self.assertEqual(result["repeated_rgb_with_changed_vram"], 1)
        self.assertEqual(result["changed_rgb_with_equal_vram"], 2)
        self.assertEqual(result["vblanks_between_rgb_changes"], {2: 1})

    def test_missing_shot_disabled_display_and_resize_break_intervals(self) -> None:
        self.report(1, 2, 4, 5, 6, 7, 8, 9)
        samples = "".join(row(i, 0, int(i != 6)) for i in range(1, 10))
        result = self.compare(samples, b"aaa", b"bbb", b"aaa", b"bbb", b"aaa", b"bbbbbb", b"cccccc")
        self.assertEqual(
            [(w["first"], w["last"]) for w in result["windows"]], [(1, 2), (4, 5), (7, 7), (8, 9)]
        )
        self.assertEqual(result["changed_rgb_intervals"], 3)
        self.assertEqual(result["changed_rgb_with_equal_vram"], 0)
        self.assertEqual(result["vblanks_between_rgb_changes"], {})

    def test_report_and_trace_must_agree(self) -> None:
        self.report(1, 3)
        with self.assertRaisesRegex(ValueError, "uninterrupted"):
            self.compare(row(1, 7) + row(3, 9), b"aaa")
        with self.assertRaisesRegex(ValueError, "disagree"):
            self.compare(row(1, 7) + row(2, 7), b"aaa")
        with self.assertRaises(FileNotFoundError):
            timing.analyze(StringIO(HEADER + row(1, 7)), self.folder)


if __name__ == "__main__":
    unittest.main()
