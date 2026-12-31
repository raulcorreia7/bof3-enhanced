"""Tests for route loading, static shot positions and recording explain."""

from __future__ import annotations

import base64
import http.client
import io
import sys
import tempfile
import threading
import unittest
import wave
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
                    frames = preview.clip_ticks(tick, "1280x720")
                    self.assertTrue(set(frames).issubset(shots))
                    self.assertEqual(len(frames), 27)
                    self.assertIn("--mute-audio", args)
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
            path = work / "mix.wav"
            count = len(preview.clip_ticks(800, "960x540"))
            self.assertEqual(count, 48)
            with wave.open(str(path), "wb") as track:
                track.setparams((2, 2, 44100, 0, "NONE", ""))
                track.writeframes(b"\x01" * 800 + b"\0" * (4 * 70775))
            self.assertFalse(preview.clip_sound(path, count))
            with path.open("r+b") as track:
                track.seek(-1, 2)
                track.write(b"\x02")
            data = base64.b64decode(preview.clip_sound(path, count))
            with wave.open(io.BytesIO(data), "rb") as track:
                self.assertEqual(track.getnframes(), 70775)
                self.assertEqual(track.readframes(70775), b"\0" * (70775 * 4 - 1) + b"\x02")

    def test_survey_captures_the_selected_stage_and_reports_live_actors(self):
        stages = dict(preview.stage_catalog())
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            introductions = ("fight/23", "fight/28", "fight/38", "fight/49", "fight/52", "fight/55")
            lifts = {"area/31": 60, "area/186": 90}
            self.assertEqual(stages["fight/7"].tick, 5100)
            for name in ("area/8", "area/25", *lifts, "fight/7", "fight/19", *introductions):
                stage = stages[name]
                self.assertEqual(stage.max_offset, lifts.get(name, 240))
                for offset in (-stage.max_offset, stage.max_offset):
                    with self.subTest(scene=name, offset=offset):
                        tick = stage.tick + offset
                        args = preview.scene_args(
                            work, name, tick, "1600x400", False, (), True, stage
                        )
                        self.assertEqual(args[args.index("--load-snapshot") + 1], "field.b3s")
                        self.assertEqual(args[args.index("--frames") + 1], str(tick + 1))
                        self.assertEqual(
                            (work / "setup.toml").read_text().strip(), f"{stage.key} = {stage.code}"
                        )
                        inputs = (work / "route.txt").read_text()
                        self.assertEqual("press cross" in inputs, name in introductions)
                        self.assertEqual("hold right" in inputs, name in {"area/25", "fight/38"})
                        self.assertEqual("press triangle" in inputs, name == "fight/52")
                        first = int(args[args.index("--shot") + 1].split(",")[0])
                        self.assertGreater(first, preview.FIELD_START)
                        frames = preview.clip_ticks(tick, "960x540", stage)
                        self.assertEqual(frames[-1], tick)
                        if name in lifts:
                            self.assertGreaterEqual(frames[0], stage.tick - stage.max_offset)
        report = {"images": [{"image": "emi/area079/00"}, {"image": "emi/battle/battle/03"}]}
        log = (
            "Preview area=79 encounter=19 queued=true\n"
            "Loaded stage area=79 encounter=19 chapter=5 party=1,255,255 level=12 "
            "genes=65 enemies=3/3 mode=5 valid=true ids=73,78,79"
        )
        bout = stages["fight/19"]
        caption = preview.stage_caption(
            bout.check_capture(report, log), [{"event": ["gene", 0], "name": "Flame"}]
        )
        self.assertIn("Young Nina", caption)
        self.assertIn("Flame", caption)
        self.assertNotIn("Ryu", caption)
        with self.assertRaisesRegex(ValueError, "formation"):
            bout.check_capture(report, log.removesuffix(",79"))
        report["images"].pop()
        with self.assertRaisesRegex(ValueError, "did not enter battle"):
            bout.check_capture(report, log)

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
        probe = object.__new__(preview.Preview)
        probe.args = SimpleNamespace(binary="current", before="previous", disc=True)
        probe.lock = threading.Lock()
        probe.options, probe.mods = {}, {}
        probe.data = {"scenes": preview.ROUTES, "privateAudio": False}
        probe.scene = probe.still = lambda *args: args
        request = dict(
            kind="scene", scene="mine", offset=0, size="1280x720", values={}, clip=True, sound=True
        )
        self.assertFalse(probe.request(request)[-1])
        probe.data["offsetLimits"] = {"mine": 90}
        for sign in (-1, 1):
            probe.request(request | {"offset": sign * 90})
            with self.assertRaisesRegex(ValueError, "offset"):
                probe.request(request | {"offset": sign * 91})
        probe.data["privateAudio"] = True
        capture = probe.request(request)
        self.assertTrue(capture[-1])
        self.assertIn("audio.music_volume=0", capture[5])
        self.assertIn("audio.sfx_volume=0.480000", capture[5])
        for option in (dict(before=True), dict(vanilla=True), dict(clip=False), dict(sound=False)):
            self.assertFalse(probe.request(request | option)[-1])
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
            self.assertEqual(get_status("/preview.js"), 200)
            self.assertEqual(get_status("/catalog"), 403)
            self.assertEqual(get_status("/preview", "session-secret", "null"), 403)
            self.assertEqual(get_status("/preview"), 403)
            self.assertEqual(get_status("/preview", "session-secret"), 200)


if __name__ == "__main__":
    unittest.main()
