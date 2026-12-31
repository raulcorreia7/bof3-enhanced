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

    def test_slot_two_save_and_ordered_gates(self):
        slot2 = bytearray(0x10B0)
        slot2[0] = 15
        slot2[0x024] = 143
        slot2[0x70] = 7
        slot2[0xCA0:0xCA5] = b"Clear"
        # Card with slot 1 empty/different and slot 2 populated at 0x4200.
        self.card.write_bytes(bytes(0x4200) + slot2)
        live2 = slot2.copy()
        live2[0x70] = 0
        header = struct.pack("<8sI4xQI4x", b"BOF3SNAP", 1, 90000, 1)
        self.snapshot.write_bytes(header + struct.pack("<4sII", b"RBSS", len(live2), 1) + live2)
        self.assertEqual(
            story_checkpoint.problems(
                self.snapshot,
                self.card,
                90000,
                {"slot": 2, "scenario": 15, "area": 143},
            ),
            [],
        )
        # Slot 1 cannot satisfy a slot-2 check when slot 1 is blank.
        self.assertIn(
            "missing slot-1",
            story_checkpoint.problems(self.snapshot, self.card, 90000, {"slot": 1})[0],
        )

        report = {
            "image_events": [
                {"vblank": 1000, "image": "emi/world02/area090/13"},
                {"vblank": 2000, "image": "emi/world00/area033/13"},
                {"vblank": 5000, "image": "emi/world04/area198/13"},
                {"vblank": 9000, "image": "emi/scenario/scena17/00"},
            ],
            "scene_events": [
                {"vblank": 5000, "scenario": 15, "area": 198, "battle": True, "phase": 6},
                {"vblank": 9000, "scenario": 17, "area": 199, "battle": False, "phase": 2},
            ],
        }
        gates = [
            {"name": "camp", "image": "emi/world02/area090/13"},
            {"name": "world", "image": "emi/world00/area033/13"},
            {"name": "myria", "scenario": 15, "area": 198, "battle": True},
            {"name": "ending", "scenario": 17, "area": 199, "max_vblank": 10000},
        ]
        self.assertEqual(
            story_checkpoint.ordered_gate_problems(
                report, gates, forbid_images=["emi/battle/batl_ovr/00"]
            ),
            [],
        )
        # Out-of-order gate fails at exact divergent gate.
        reordered = [gates[2], gates[0]]
        errs = story_checkpoint.ordered_gate_problems(report, reordered)
        self.assertEqual(len(errs), 1)
        self.assertIn("camp", errs[0])
        self.assertIn(
            "not reached", story_checkpoint.ordered_gate_problems(report, gates[:1] * 2)[0]
        )
        # Deadline overrun fails.
        tight = [{**gates[3], "max_vblank": 8000}]
        self.assertIn("late", story_checkpoint.ordered_gate_problems(report, tight)[0])
        # Forbidden Game Over fails.
        bad_report = {
            **report,
            "image_events": [
                *report["image_events"],
                {"vblank": 6000, "image": "emi/battle/batl_ovr/00"},
            ],
        }
        self.assertIn(
            "forbidden image",
            story_checkpoint.ordered_gate_problems(
                bad_report, gates, forbid_images=["emi/battle/batl_ovr/00"]
            )[0],
        )
