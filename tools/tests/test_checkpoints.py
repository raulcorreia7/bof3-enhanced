"""Checkpoint replay checks need exact coverage in the restored range."""

import sys
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from checkpoints import check_future
from reference.lockstep import DigestRow


class CheckpointProofTest(unittest.TestCase):
    def setUp(self) -> None:
        self.reference = [DigestRow(tick, "0", "0", "0", "0", "0") for tick in range(1, 7)]

    def test_exact_future_can_skip_to_saved_boundary(self) -> None:
        resumed = self.reference[:2] + self.reference[4:]
        self.assertEqual(
            check_future(self.reference, resumed, 4, 6),
            {"first": 5, "last": 6, "rows": 2, "boot_prefix_rows": 2},
        )

    def test_uninterrupted_replay_is_not_a_restore(self) -> None:
        with self.assertRaisesRegex(ValueError, "No jump"):
            check_future(self.reference, self.reference, 4, 6)

    def test_future_without_first_restored_tick_is_rejected(self) -> None:
        resumed = self.reference[:2] + self.reference[5:]
        with self.assertRaisesRegex(ValueError, "every VBlank 5 to 6"):
            check_future(self.reference, resumed, 4, 6)

    def test_changed_display_is_reported_at_first_affected_tick(self) -> None:
        resumed = self.reference[:2] + [replace(self.reference[4], display=True), self.reference[5]]
        with self.assertRaisesRegex(ValueError, r"FAIL\s+5\s+display"):
            check_future(self.reference, resumed, 4, 6)
