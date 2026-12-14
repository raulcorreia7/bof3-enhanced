"""Camera inventory checks against the pinned tracked sources, with no retail media."""

import sys
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from enhanced import camera  # noqa: E402


@unittest.skipUnless((camera.DECOMP / ".git").exists(), "Decomp submodule unavailable")
class CameraTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        _, cls.sites = camera.inventory(camera.DECOMP)

    def test_explicit_operations(self) -> None:
        counts = Counter(site.operation for site in self.sites)
        for op, count in {
            "SetGeomOffset": 4,
            "SetGeomScreen": 3,
            "SetRotMatrix": 28,
            "SetTransMatrix": 28,
            "Area_InitMapRenderer": 44,
            "Camera_Update": 10,
            "gte_ldv0": 11,
            "gte_ldv3c": 7,
            "gte_rtps": 11,
            "gte_rtpt": 7,
            "ctc2": 0,
            "lwc2": 0,
            "mtc2": 1,
            "SetDrawArea": 4,
            "RotTransPers": 72,
            "RotTransPers3": 55,
            "RotTransPers4": 165,
        }.items():
            self.assertEqual(counts[op], count, op)
        self.assertEqual([s.owner for s in self.sites if s.operation == "mtc2"], ["InvSquareRoot"])
        for site in self.sites:
            self.assertTrue(site.operation.isidentifier(), site)
            if site.operation.startswith("SetGeom") or site.operation == "Camera_Update":
                self.assertIsNotNone(site.route, site)

    def test_special_projections_and_reset(self) -> None:
        def replay(owner, state):
            center, distance = state
            for site in self.sites:
                if site.owner != owner:
                    continue
                if site.offset is not None:
                    center = site.offset
                if site.distance is not None:
                    distance = site.distance
            return center, distance

        seed = ((1, 2), 777)
        bridge = replay("func_801F2C48", seed)
        self.assertEqual(bridge, ((160, 144), 777))
        desert = replay("Area_DesertMapLeaderStart", bridge)
        self.assertEqual(desert, ((160, 185), 300))
        self.assertEqual(replay("Area_InitMapRenderer", desert), ((160, 120), 1000))
        self.assertEqual(replay("SYS_InitHardware", seed), ((160, 120), 1000))

    def test_frame_ownership(self) -> None:
        def operations(owner):
            return [s.operation for s in self.sites if s.owner == owner]

        self.assertEqual(
            operations("Game_EnterArea"),
            [
                "Actor_ClearAll",
                "Game_SpawnParty",
                "Area_InitMapRenderer",
                "Area_RunSetupStream",
                "Party_RunFrame",
            ],
        )
        self.assertIn("Camera_Update", operations("Battle_Update"))
        self.assertIn("AREA_LOAD_FLAG_WORLD_MAP", operations("Area_CellDrawRing"))
        self.assertEqual(
            operations("Area_RunFrame"),
            [
                "Party_RunFrame",
                "Camera_Update",
                "Area_QueuePartyDraw",
                "Area_QueueActors",
                "Actor_DispatchAll",
                "Area_SceneDraw",
            ],
        )
        self.assertEqual(
            operations("SYS_Main"),
            [
                "PutDrawEnv",
                "DrawOTag",
                "SYS_LinkOT",
                "HOOK_FRAME_BOUNDARY",
            ],
        )
        self.assertEqual(operations("Area_DrawObjectSprite").count("SetDrawArea"), 2)
