"""Checkpoint replay checks need exact coverage in the restored range."""

import io
import json
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import checkpoints
from checkpoints import check_future, review_card, selected_stages, stage_assertion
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

    def test_seed_and_checkpoint_must_each_jump_once(self) -> None:
        seeded = self.reference[:1] + self.reference[2:]
        restored = self.reference[:1] + self.reference[4:]
        self.assertEqual(check_future(seeded, restored, 4, 6, seed=2)["rows"], 2)
        with self.assertRaisesRegex(ValueError, "field seed"):
            check_future(self.reference, restored, 4, 6, seed=2)
        with self.assertRaisesRegex(ValueError, "expected VBlanks"):
            check_future(self.reference[:1] + self.reference[3:], restored, 4, 6, seed=2)
        with self.assertRaisesRegex(ValueError, "before restoring"):
            check_future(seeded, self.reference[1:2] + restored[1:], 4, 6, seed=2)

    def test_review_folders_follow_the_module_and_replay_inputs(self):
        disc = {"serial": "test"}
        binary = {"sha256": "host", "module": "module"}
        original = checkpoints.review_build(binary, disc)
        self.assertEqual(original, checkpoints.review_build(dict(reversed(binary.items())), disc))
        self.assertNotEqual(original, checkpoints.review_build(dict(binary, module="new"), disc))
        with patch.object(checkpoints, "seed_routes", return_value={"route": "new"}):
            self.assertNotEqual(original, checkpoints.review_build(binary, disc))

    def test_resume_only_generates_missing_cases_and_verify_always_replays(self):
        def game(args, stage, work, name, snapshot, script, *, restore=False, capture=False):
            state = {
                "chapter": 1,
                "party": [0],
                "level": 1,
                "genes": 0,
                "enemy_types": [],
                "mode": 2,
            }
            if capture:
                if stage.room is not None:
                    (work / "visit.png").write_bytes(b"visit")
                header = struct.pack("<8sI4xQ8x", b"BOF3SNAP", 1, stage.tick)
                (work / "checkpoint.b3s").write_bytes(header)
                return [], state
            start = stage.tick if restore else checkpoints.FIELD_START
            rows = [1, *range(start + 1, stage.tick + stage.future + 1)]
            if not args.verify_only:
                (work / f"{name}.png").write_bytes(name.encode())
            if name == "reference":
                (work / "reference.tsv").write_text(
                    "".join(f"{i}\t0\t0\t0\t0\t0\t0\n" for i in rows), encoding="utf-8"
                )
            return [replace(self.reference[0], vblank=i) for i in rows], state

        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(checkpoints, "stage_seed") as seed,
            patch.object(checkpoints, "stage_run", side_effect=game) as run,
            redirect_stdout(io.StringIO()) as output,
        ):
            args = SimpleNamespace(
                root=Path(tmp), case=["area-007"], jobs=1, verify_only=False, resume=False
            )
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 0)
            args.resume = True
            args.case.extend(["area-190", "room-12"])
            run.reset_mock()
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 0)
            self.assertEqual(
                [call.args[1].case for call in run.call_args_list],
                ["area-190"] * 3 + ["room-12"] * 3,
            )
            lab = args.root / "room-12"
            room = json.loads((lab / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(room["room_id"], 12)
            self.assertEqual(room["comparison"], "menu guard")
            self.assertEqual(room["artifacts"]["visit.png"], checkpoints.sha256(lab / "visit.png"))
            review = (args.root / "index.html").read_text(encoding="utf-8")
            for image in ("visit", "reference", "resumed"):
                self.assertIn(f"room-12/{image}.png", review)
            self.assertIn("SKIP reused", output.getvalue())
            seed.reset_mock()
            run.reset_mock()
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 0)
            seed.assert_not_called()
            run.assert_not_called()

            args.resume, args.verify_only = False, True
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 0)
            self.assertEqual([call.args[3] for call in run.call_args_list], ["resumed"] * 3)

            args.resume, args.verify_only = True, False
            run.reset_mock()
            folder = args.root / "area-007"
            self.assertEqual(checkpoints.run_stages(args, {"module": "changed"}, {}), 1)
            self.assertEqual(checkpoints.run_stages(args, {}, {"serial": "changed"}), 1)
            with patch.object(checkpoints.Stage, "inputs", return_value="wait vblanks 1\n"):
                self.assertEqual(checkpoints.run_stages(args, {}, {}), 1)
            for name in checkpoints.STAGE_ARTIFACTS:
                file = folder / name
                original = file.read_bytes()
                file.write_bytes(b"changed")
                with self.subTest(name=name):
                    self.assertEqual(checkpoints.run_stages(args, {}, {}), 1)
                    self.assertEqual(file.read_bytes(), b"changed")
                file.write_bytes(original)
            (lab / "visit.png").write_bytes(b"changed")
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 1)
            (lab / "visit.png").write_bytes(b"visit")
            missing = args.root / "area-190" / "resumed.png"
            missing.unlink()
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 1)
            self.assertFalse(missing.exists())
            args.case = ["area-007"]
            path = folder / "manifest.json"
            record = json.loads(path.read_text(encoding="utf-8"))
            record["verification"]["rows"] -= 1
            checkpoints.write_json(path, record)
            self.assertEqual(checkpoints.run_stages(args, {}, {}), 1)
            seed.assert_not_called()
            run.assert_not_called()

    def test_room_visit_requires_the_requested_door_and_a_guarded_restore(self):
        rooms = selected_stages(["room-*"])
        self.assertEqual([s.room for s in rooms], list(range(1, 13)))
        self.assertTrue(all(s.area == checkpoints.DEV_ROOM for s in rooms))
        lab = rooms[-1]
        self.assertEqual(lab.title, "12 · Dark Lab")
        self.assertEqual(dict(checkpoints.stage_catalog())["room/12"], lab)
        state = (
            "stage area=190 encounter=-1 chapter=1 party=0,3,4 level=6 "
            "genes=0 enemies=0/0 mode=2 valid=true ids="
        )
        visit = f"Preview area=190 encounter=-1 queued=true\nLoaded {state}\nLoaded room id=12"
        redirect = "Blocked non-menu entry into Dev Room area 190; redirecting to area 7"
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(checkpoints.lockstep, "run_port_digest") as game,
        ):
            work = Path(tmp)
            args = SimpleNamespace(verify_only=False, binary=None, disc=None, timeout=1)
            inputs = args, lab, work, "capture", work / "seed", work / "input.txt"
            (work / "capture.log").write_text(visit, encoding="utf-8")
            checkpoints.write_json(
                work / "capture.json", {"images": [{"image": "emi/world04/area190/14"}]}
            )
            checkpoints.stage_run(*inputs, capture=True)
            self.assertEqual(game.call_args.kwargs["frame"], (lab.tick - 1, work / "visit.png"))
            self.assertEqual((work / "capture.toml").read_text().strip(), "preview_room = 12")
            for room in (rooms[0], rooms[1]):
                with self.assertRaisesRegex(ValueError, "requested room"):
                    stage_assertion(room, visit, loaded=True)
            with self.assertRaisesRegex(ValueError, "requested room"):
                stage_assertion(lab, "Loaded " + state, loaded=True)

            inputs = args, lab, work, "resumed", work / "checkpoint.b3s", work / "input.txt"
            log = work / "resumed.log"
            log.write_text(f"Checked {state}", encoding="utf-8")
            destination = {"image": "emi/world00/area007/14", "vblank": lab.tick + 1}
            checkpoints.write_json(work / "resumed.json", {"images": [destination]})
            with self.assertRaisesRegex(ValueError, "unarmed"):
                checkpoints.stage_run(*inputs, restore=True)
            log.write_text(f"Checked {state}\n{redirect}", encoding="utf-8")
            checkpoints.stage_run(*inputs, restore=True)
            self.assertEqual((work / "resumed.toml").read_text().strip(), "check_area = 190")
            self.assertEqual(
                game.call_args.kwargs["frame"], (lab.review_tick, work / "resumed.png")
            )
            destination["vblank"] = lab.tick
            checkpoints.write_json(work / "resumed.json", {"images": [destination]})
            with self.assertRaisesRegex(ValueError, "unarmed"):
                checkpoints.stage_run(*inputs, restore=True)

    def test_separate_checkpoints_even_when_fights_share_the_arena(self) -> None:
        stages = selected_stages([])
        self.assertEqual(len(stages), 267)
        self.assertEqual(len({s.case for s in stages}), len(stages))
        self.assertEqual([s.area for s in selected_stages(["area-*"])], list(range(200)))
        fights = selected_stages(["fight-1[89]", "fight-2[012]", "fight-20"])
        self.assertEqual([s.area for s in fights], [79, 79, 79, 81, 80])
        with self.assertRaisesRegex(ValueError, "fight-56"):
            selected_stages(["fight-18", "fight-56"])

        # A loaded battlefield is insufficient if the active boss or lineup was lost.
        scene = "stage area=79 encounter=18 chapter=5 party=0,255,255 level=12 genes=65 enemies=3/3 mode=5 valid=true ids=72,78,79"
        state = stage_assertion(fights[0], "Checked " + scene)
        self.assertEqual((state["party"], state["enemy_types"]), ([0], [72, 78, 79]))
        data = {"state": state, "checkpoint_vblank": 4494, "verified_through": 4574}
        card = review_card("fight-18", "Claw & <Dodai>", data, True)
        self.assertIn("Claw &amp; &lt;Dodai&gt;", card)
        self.assertIn("Young Ryu", card)
        self.assertIn("fight-18/resumed.png", card)
        self.assertNotIn("<img", review_card("area-190", "World", None, False))
        for party in ("255,255,255", "0,255,4", "0,0,4"):
            with self.subTest(party=party), self.assertRaisesRegex(ValueError, "complete party"):
                stage_assertion(fights[0], "Checked " + scene.replace("0,255,255", party))
        with self.assertRaisesRegex(ValueError, "requested save state"):
            stage_assertion(fights[1], "Checked " + scene)
        with self.assertRaisesRegex(ValueError, "formation"):
            stage_assertion(fights[0], "Checked " + scene.removesuffix(",79"))
        with self.assertRaisesRegex(ValueError, "requested save state"):
            stage_assertion(fights[0], "Loaded " + scene)
