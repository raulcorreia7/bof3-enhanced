"""Tests for route loading, static shot positions and recording explain."""

from __future__ import annotations

import http.client
import sys
import tempfile
import threading
import unittest
from http.server import HTTPServer
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import preview  # noqa: E402
import route  # noqa: E402


class RouteTest(unittest.TestCase):
    def test_shipped_routes_load_with_shots_at_known_positions(self) -> None:
        loaded = route.load(route.ROUTES_DIR / "new-game.txt")
        shots = {c.args[0]: c.at for c in loaded.checks if c.kind == "shot"}
        self.assertEqual(shots["title"], "image:emi/etc/game/01+250")
        self.assertEqual(shots["name_entry"], "image:emi/etc/start/09+358")
        self.assertEqual(loaded.flat.count("\n"), len(loaded.lines))
        dauna = route.load(route.ROUTES_DIR / "dauna-exit.txt")
        self.assertEqual(dauna.requires, ["fast-cd-load"])

    def test_card_save_keeps_absolute_time(self) -> None:
        text = "# bof3-replay-v1 text=1\nat 50 card_save\nat 72 hold cross for 8\n"
        self.assertEqual(route.parse_recording(text)[0], ((), 50, 0))
        self.assertIn("at 50 card_save", route.explain(text, [(10, "emi/a")]))

    def test_tap_length_matches_the_game(self) -> None:
        source = (REPO_ROOT / "src/engine/input/keybindings.h").read_text(encoding="utf-8")
        self.assertIn(f"kTapVBlanks = {route.TAP_VBLANKS};", source)

    def test_bad_runner_statements_name_the_line(self) -> None:
        cases = [
            "shot Title",
            "expect image",
            "compare display min 1",
            "require warp",
            "include nope",
        ]
        for text in cases:
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "bad.txt"
                path.write_text(f"wait vblanks 1\n{text}\n", encoding="utf-8")
                with self.assertRaisesRegex(route.RouteError, r"bad\.txt:2"):
                    route.load(path)

    def test_explain_anchors_presses_to_installs_and_folds_taps(self) -> None:
        recording = "".join(f"at {100 + 80 * i} hold cross for 8\n" for i in range(4))
        recording += "at 700 hold start for 12\n"
        out = route.explain(recording, [(90, "emi/a"), (500, "emi/b"), (600, "emi/a")])
        self.assertEqual(
            out.splitlines(),
            [
                "wait image emi/a",
                "wait vblanks 10",
                "press cross every 80 for 248",
                "wait image emi/b",
                "wait vblanks 200",
                "hold start for 12",
            ],
        )
        self.assertEqual(
            route.explain("at 5 hold up right for 3\n", []), "at 5 hold up right for 3\n"
        )


class PreviewRouteTest(unittest.TestCase):
    def test_preview_stops_and_sequence_use_recorded_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            for name, (stem, tick, _) in preview.ROUTES.items():
                with self.subTest(scene=name):
                    args = preview.scene_args(work, name, tick, "1280x720", False, (), True)
                    shots = list(map(int, args[args.index("--shot") + 1].split(",")))
                    self.assertEqual(shots[-1], tick)
                    self.assertTrue(set(preview.clip_ticks(tick)).issubset(shots))
                    self.assertLessEqual(
                        max(b - a for a, b in zip(shots, shots[1:], strict=False)), 6
                    )
                    self.assertEqual(
                        (work / "route.txt").read_text(encoding="utf-8"),
                        route.load(route.ROUTES_DIR / f"{stem}.txt").flat,
                    )
            clean = preview.scene_args(
                work, "mine", 10994, "1280x720", True, ("video.internal_res=4",)
            )
            self.assertIn("--vanilla", clean)
            self.assertNotIn("--set", clean)

    def test_preview_presets_only_emit_allowed_overrides(self):
        spec = {
            "id": "video.widescreen",
            "label": "Viewport",
            "section": "display.resolution",
            "key": "widescreen",
            "replay": True,
            "choices": [["32_9", "Wide"]],
        }
        options = {
            spec["id"]: spec,
            "disc.path": {"id": "disc.path", "section": "disc", "key": "path", "replay": False},
        }
        with tempfile.TemporaryDirectory() as tmp:
            preset = Path(tmp) / "look.toml"
            preset.write_text(
                'schema=1\n[presets.Wide]\ndisc.path="private"\ndisplay.resolution.widescreen="32_9"\n',
                encoding="utf-8",
            )
            self.assertEqual(
                list(preview.presets([preset], options)),
                [{"label": "Wide", "values": {"video.widescreen": "32_9"}}],
            )
        with self.assertRaises(ValueError):
            preview.checked(spec, "32_9\n--mod")

    def test_preview_mod_settings_and_consent(self):
        mods = {p["id"]: p for p in preview.packs(REPO_ROOT / "tests/features/mods/proofs")}
        self.assertEqual(
            preview.selection(mods, {"workshop": {"tone": "ice", "boost": "8"}}),
            (("workshop",), "workshop boost 8\nworkshop tone ice\n"),
        )
        for bad in (
            {"guest": {}},
            {"unknown": {}},
            {"workshop": {"boost": "11"}},
            {"workshop": {"tone": "ice\nx y z"}},
        ):
            with self.assertRaises(ValueError):
                preview.selection(mods, bad)

    def test_shared_dashboard_requires_link_and_same_origin(self):
        app = SimpleNamespace(data={}, request=lambda _: {"ok": True})
        handler = preview.handler(app, "session-secret", True)
        with HTTPServer(("127.0.0.1", 0), handler) as server:
            server.timeout = 3
            addr = f"127.0.0.1:{server.server_port}"

            def get_status(path, key="", origin=None):
                headers = {
                    "Content-Type": "application/json",
                    "X-Preview": key,
                    "Origin": origin or f"http://{addr}",
                }
                worker = threading.Thread(target=server.handle_request)
                worker.start()
                client = http.client.HTTPConnection(addr, timeout=3)
                try:
                    client.request(
                        "POST" if path == "/preview" else "GET", path, body=b"{}", headers=headers
                    )
                    reply = client.getresponse()
                    self.assertNotIn(b"session-secret", reply.read())
                    return reply.status
                finally:
                    client.close()
                    worker.join()

            self.assertEqual(get_status("/"), 200)
            self.assertEqual(get_status("/catalog"), 403)
            self.assertEqual(get_status("/preview", "session-secret", "null"), 403)
            self.assertEqual(get_status("/preview"), 403)
            self.assertEqual(get_status("/preview", "session-secret"), 200)


if __name__ == "__main__":
    unittest.main()
