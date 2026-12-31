"""Story assertions on synthetic slot-one cards and resident snapshots."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import story_checkpoint


class StoryCheckpointTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.card = Path(tmp.name) / "card.mcr"
        self.snapshot = Path(tmp.name) / "checkpoint.bin"
        self.slot = bytearray(0x10B0)
        self.slot[0] = 1
        self.slot[0x70] = 42
        self.slot[0xCA0:0xCA4] = b"Hero"
        self.card.write_bytes(bytes(0x2200) + self.slot)
        self.live = self.slot.copy()
        self.live[0x70] = 0
        self.live[0x5B8] = 0x1F
        self.live[0x774 + 127] = 34
        self.live[0x974 + 127] = 1

    def check_state(self, resident, frame=61000):
        header = struct.pack("<8sI4xQI4x", b"BOF3SNAP", 1, frame, 1)
        self.snapshot.write_bytes(
            header + struct.pack("<4sII", b"RBSS", len(resident), 1) + resident
        )
        return story_checkpoint.problems(
            self.snapshot, self.card, 61000, {"flags": 31, "items": {"34": 1}}
        )

    def test_skip_cached_slot_and_find_item_in_last_slot(self):
        self.assertEqual(self.check_state(self.slot + b"padding" + self.live), [])

    def test_missed_lock_reports_both_failures(self):
        self.live[0x5B8] = 0x0F
        self.live[0x974 + 127] = 0
        self.assertEqual(
            self.check_state(self.live),
            ["scenario 1 flags: expected 0x1f, saw 0x0f", "item 34: expected 1, saw 0"],
        )

    def test_missing_ambiguous_and_early_state_fail(self):
        self.assertIn("found 0", self.check_state(self.slot)[0])
        self.assertIn("found 2", self.check_state(self.live * 2)[0])
        self.assertIn("early frame", self.check_state(self.live, 500)[0])

    def test_generalized_scenario_area_event_flags_genes_and_party(self):
        self.slot[0x000] = 15
        self.card.write_bytes(bytes(0x2200) + self.slot)
        self.live[0x000] = 15
        self.live[0x024] = 143
        self.live[0x5B0 + (8 * 15)] = 0x05
        # Set clear-game event flag bit 146 (byte 0x650 + 18, bit 2).
        self.live[0x650 + (146 >> 3)] |= 1 << (146 & 7)
        struct.pack_into("<I", self.live, 0xC70, 0x00000005)
        self.live[0x682:0x685] = bytes([7, 8, 2])
        header = struct.pack("<8sI4xQI4x", b"BOF3SNAP", 1, 80000, 1)
        self.snapshot.write_bytes(
            header + struct.pack("<4sII", b"RBSS", len(self.live), 1) + self.live
        )
        expected = {
            "scenario": 15,
            "area": 143,
            "flag_row": 15,
            "flags_mask": 0x05,
            "event_flags_set": [146],
            "event_flags_clear": [147],
            "genes_mask": 0x05,
            "party": [7, 8, 2],
        }
        self.assertEqual(story_checkpoint.problems(self.snapshot, self.card, 80000, expected), [])
        bad = story_checkpoint.problems(
            self.snapshot,
            self.card,
            80000,
            {"scenario": 17, "event_flags_set": [147], "party": [0, 3, 4]},
        )
        self.assertEqual(len(bad), 3)
