"""Tests for route loading, static shot positions and recording explain."""

from __future__ import annotations

import base64
import http.client
import io
import json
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
import simulate  # noqa: E402


class SimulationCaptureTest(unittest.TestCase):
    def test_sanitizer_collection_fails_clean_exits_and_ignores_previous_runs(self) -> None:
        reports = {
            "ASan": "==11==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\n"
            "    #0 0x456 in render\nSUMMARY: AddressSanitizer: heap-buffer-overflow\n",
            "LSan": "==11==ERROR: LeakSanitizer: detected memory leaks\n",
            "TSan": "WARNING: ThreadSanitizer: data race (pid=123)\n",
            "UBSan": "scene.cpp:21:3: runtime error: index out of bounds\n" * 2,
        }
        child = (
            "import sys, pathlib\n"
            "sys.stderr.write(sys.argv[1])\n"
            "if len(sys.argv) > 2: pathlib.Path(sys.argv[2]).write_text(sys.argv[3])"
        )
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            env = simulate.build_isolated_env(work, watch=False, collect=True)
            observer = work / "obs" / "log.txt"
            observer.parent.mkdir()
            (work / "crashes" / "crash-stale").mkdir(parents=True)
            (work / "sanitizer.log.11").write_text(reports["LSan"], encoding="utf-8")
            summary = work / "sanitizer-summary.json"
            for tool, report in reports.items():
                with self.subTest(tool=tool):
                    run = simulate._run_logged(
                        [sys.executable, "-c", child, report], env, work, collect=True
                    )
                    self.assertEqual(run.returncode, 0)
                    self.assertTrue(run.sanitizer_hit)
                    self.assertEqual(len(run.problems()), 1)
                    self.assertEqual(json.loads(summary.read_text())[0]["tool"], tool)

            cmd = [
                sys.executable,
                "-c",
                child,
                reports["ASan"],
                str(observer),
                reports["LSan"] + reports["TSan"] + reports["UBSan"],
            ]
            simulate._run_logged(cmd, env, work, collect=True)
            findings = json.loads(summary.read_text())
            self.assertCountEqual(
                [(f["tool"], f["count"]) for f in findings],
                [("ASan", 1), ("LSan", 1), ("TSan", 1), ("UBSan", 2)],
            )
            clean = simulate._run_logged([sys.executable, "-c", "pass"], env, work, collect=True)
            self.assertEqual(clean.problems(), [])
            self.assertEqual(json.loads(summary.read_text()), [])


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

    def test_repeat_block_expands_and_validates(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "loop.txt"
            p.write_text("repeat 3\nhold down for 6\nwait vblanks 4\nend\n", encoding="utf-8")
            loaded = route.load(p)
            self.assertEqual(len(loaded.lines), 6)
            self.assertEqual(
                [line.words for line in loaded.lines],
                [("hold", "down", "for", "6"), ("wait", "vblanks", "4")] * 3,
            )
            bad = Path(tmp) / "bad.txt"
            bad.write_text("repeat 2\nhold down for 6\n", encoding="utf-8")
            with self.assertRaises(route.RouteError):
                route.load(bad)
        # defend-wipe.txt uses repeat 100 and expands to 400 action lines.
        wipe = route.load(route.ROUTES_DIR / "defend-wipe.txt")
        self.assertEqual(len([line for line in wipe.lines if line.words]), 400)

    def test_spell_capture_plan_covers_all_215_named_abilities_and_19_auras(self):
        plan = preview.build_spell_capture_plan(include_auras=True)
        abilities = [item for item in plan if item["kind"] == "ability"]
        auras = [item for item in plan if item["kind"] == "aura"]
        self.assertEqual(len(abilities), 215)
        self.assertEqual(len(auras), 19)
        self.assertTrue(all(not item["placeholder"] for item in abilities))
        by_id = {item["id"]: item for item in abilities}
        self.assertNotIn(0, by_id)
        # Eye Beam (150): Gazer in Lighthouse Inside (area 77, encounter 28).
        self.assertEqual(by_id[150]["caster"], "Boss")
        self.assertEqual(by_id[150]["encounter_id"], 28)
        self.assertEqual(by_id[150]["area_id"], 77)
        # Accession (151): Sample 9 (area 165, encounter 47), never Elder (37).
        self.assertEqual(by_id[151]["caster"], "Ryu")
        self.assertEqual(by_id[151]["encounter_id"], 47)
        self.assertEqual(by_id[151]["area_id"], 165)
        self.assertNotEqual(by_id[151]["encounter_id"], 37)
        # Weretiger (64): must resolve to Rei (required by SimBattle::Queue).
        self.assertEqual(by_id[64]["caster"], "Rei")
        # Head Cracker (128): Boss Shroom (encounter 54, area 119).
        self.assertEqual(by_id[128]["caster"], "Boss")
        self.assertEqual(by_id[128]["encounter_id"], 54)
        self.assertEqual(by_id[128]["area_id"], 119)
        # Paralyzer (139): Boss Chimera (encounter 50, area 197).
        self.assertEqual(by_id[139]["caster"], "Boss")
        self.assertEqual(by_id[139]["encounter_id"], 50)
        self.assertEqual(by_id[139]["area_id"], 197)
        # Snooze (152): Boss (not misrouted to Dragon).
        self.assertEqual(by_id[152]["caster"], "Boss")
        # Restore Form (217): Dragon in Sample 9 (encounter 47, area 165).
        self.assertEqual(by_id[217]["caster"], "Dragon")
        self.assertEqual(by_id[217]["encounter_id"], 47)
        self.assertEqual(by_id[217]["area_id"], 165)
        # Explicit --ids 0 includes it flagged as placeholder so runner marks it skipped.
        explicit_zero = preview.build_spell_capture_plan(ids=[0])
        self.assertEqual(len(explicit_zero), 1)
        self.assertTrue(explicit_zero[0]["placeholder"])

    def test_spell_selection_uses_retail_ability_ids(self):
        # Abilities 2 and 8 share an overlay. Module 383 belongs to ability 93.
        slots = [2, 8, 70, 91, 93, 96, 105, 116, 150, 151]
        data = preview.source(preview.DECOMP / "src/engine/game/00/data.c")
        actions = list(preview.abilities(data))
        selected = preview.build_spell_capture_plan(ids=slots)
        self.assertEqual(
            [(entry["id"], entry["name"]) for entry in selected],
            [(slot, actions[slot]["name"]) for slot in slots],
        )
        with self.assertRaisesRegex(ValueError, r"\b383\b"):
            preview.build_spell_capture_plan(ids=[93, 383], include_auras=True)

    def test_media_analyze_shot_accepts_4bit_clut_credits_and_rejects_black(self):
        import struct
        import zlib

        import media

        def write_rgb_png(path: Path, width: int, height: int, rgb: bytes) -> None:
            def chunk(kind: bytes, data: bytes) -> bytes:
                crc = zlib.crc32(kind + data) & 0xFFFFFFFF
                return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

            raw = b"".join(
                b"\x00" + rgb[y * width * 3 : (y + 1) * width * 3] for y in range(height)
            )
            ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
            png = (
                media.PNG_SIGNATURE
                + chunk(b"IHDR", ihdr)
                + chunk(b"IDAT", zlib.compress(raw))
                + chunk(b"IEND", b"")
            )
            path.write_bytes(png)

        with tempfile.TemporaryDirectory() as tmp:
            black = Path(tmp) / "black.png"
            write_rgb_png(black, 128, 128, b"\x00" * (128 * 128 * 3))
            m_black, _ = media.analyze_shot("0", black)
            self.assertFalse(m_black.not_black)

            # Simulate PS1 4-bit CLUT white-on-black credits: ~5 palette levels, mean luma ~4.
            buf = bytearray(128 * 128 * 3)
            palette = [(64, 64, 64), (128, 128, 128), (192, 192, 192), (240, 240, 240)]
            for idx in range(512):
                r, g, b = palette[idx % len(palette)]
                buf[idx * 3 : idx * 3 + 3] = bytes((r, g, b))
            credits_png = Path(tmp) / "credits.png"
            write_rgb_png(credits_png, 128, 128, bytes(buf))
            m_credits, _ = media.analyze_shot("1", credits_png)
            self.assertTrue(m_credits.not_black)

    def test_parse_spell_arc_window_tracks_state_transitions(self):
        # Normal cast + completed.
        log = (
            "16:00:01  INFO  sim  Cast ability=150 module=-1 encounter=28 actor=3 "
            "character=7 target=0 vblank=4500\n"
            "16:00:02  INFO  sim  Completed ability=150 vblank=4820\n"
        )
        start, end, timing = preview.parse_spell_arc_window(
            log, entry={"kind": "ability", "id": 150}, field_start=3650
        )
        self.assertEqual((start, end), (4440, 4844))
        self.assertEqual(timing["cast_vblank"], 4500)
        self.assertEqual(timing["completed_vblank"], 4820)

        # Dragon spell skips Accession (151) preamble and locks onto actual spell (157).
        dragon_log = (
            "INFO  sim  Cast ability=151 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4400\n"
            "INFO  sim  Completed ability=151 vblank=4900\n"
            "INFO  sim  Cast ability=157 module=-1 encounter=47 actor=0 character=7 target=3 vblank=5100\n"
            "INFO  sim  Completed ability=157 vblank=5460\n"
        )
        start, end, timing = preview.parse_spell_arc_window(
            dragon_log, entry={"kind": "ability", "id": 157}, field_start=3650
        )
        self.assertEqual((start, end), (5040, 5484))
        self.assertEqual(timing["cast_vblank"], 5100)
        self.assertEqual(timing["completed_vblank"], 5460)

        # Long confirmed spell (War Shout 38: 920 ticks) must NOT be truncated at 720 ticks.
        long_log = (
            "INFO  sim  Cast ability=38 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4088\n"
            "INFO  sim  Completed ability=38 vblank=5008\n"
        )
        start, end, timing = preview.parse_spell_arc_window(
            long_log, entry={"kind": "ability", "id": 38}, field_start=3650
        )
        self.assertEqual((start, end), (4028, 5032))
        self.assertTrue(timing["matched_ability"])

        # Transformation spell (Accession 151) gets +108 settle ticks past completion.
        acc_log = (
            "INFO  sim  Cast ability=151 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4088\n"
            "INFO  sim  Completed ability=151 vblank=4518\n"
        )
        start, end, _ = preview.parse_spell_arc_window(
            acc_log, entry={"kind": "ability", "id": 151}, field_start=3650
        )
        self.assertEqual((start, end), (4028, 4626))

        # Chained Restore Form (217) skips prior Accession sphere by clamping after 151 completion.
        restore_log = (
            "INFO  sim  Cast ability=151 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4088\n"
            "INFO  sim  Completed ability=151 vblank=4518\n"
            "INFO  sim  Cast ability=217 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4520\n"
            "INFO  sim  Completed ability=217 vblank=4606\n"
        )
        start, end, timing = preview.parse_spell_arc_window(
            restore_log, entry={"kind": "ability", "id": 217}, field_start=3650
        )
        self.assertEqual(start, 4484)
        self.assertEqual(end, 4760)
        self.assertTrue(timing["matched_ability"])

        # Missing Completed falls back to FALLBACK_ARC_VBLANKS safety cap.
        uncapped = "INFO  sim  Cast ability=150 module=-1 encounter=28 actor=3 character=7 target=0 vblank=4600\n"
        start, end, timing = preview.parse_spell_arc_window(
            uncapped, entry={"kind": "ability", "id": 150}, field_start=3650
        )
        self.assertEqual((start, end), (4540, 5020))
        self.assertIsNone(timing["completed_vblank"])

        # Reserved slot without Cast marks reserved_control=True.
        reserved = "INFO  sim  No animation for reserved slot 0\n"
        start, end, timing = preview.parse_spell_arc_window(
            reserved, entry={"kind": "ability", "id": 0}, field_start=3650
        )
        self.assertEqual((start, end), (4650, 5070))
        self.assertIsNone(timing["cast_vblank"])
        self.assertFalse(timing["matched_ability"])
        self.assertTrue(timing["reserved_control"])

        # Wrong ability only (e.g. Accession 151 fired when 157 was requested) must NOT alias.
        wrong_only = (
            "INFO  sim  Cast ability=151 module=-1 encounter=47 actor=0 character=7 target=0 vblank=4400\n"
            "INFO  sim  Completed ability=151 vblank=4900\n"
        )
        _, _, timing = preview.parse_spell_arc_window(
            wrong_only, entry={"kind": "ability", "id": 157}, field_start=3650
        )
        self.assertIsNone(timing["cast_vblank"])
        self.assertFalse(timing["matched_ability"])
        self.assertFalse(timing["reserved_control"])
        self.assertEqual(timing["observed_abilities"], [151])

        # Aura state transition.
        aura_log = "INFO  sim  Preview aura_applied status=1 flags=0 vblank=4300\n"
        start, end, timing = preview.parse_spell_arc_window(
            aura_log, entry={"kind": "aura", "id": 0}, field_start=3650
        )
        self.assertEqual((start, end), (4270, 4600))
        self.assertEqual(timing["cast_vblank"], 4300)

    def test_trim_arc_wav_aligns_tail_to_shot_window(self):
        import struct
        import wave

        with tempfile.TemporaryDirectory() as tmp:
            raw_wav = Path(tmp) / "raw.wav"
            out_wav = Path(tmp) / "trimmed.wav"
            # Simulate 484 boot VBlanks + 1010 post-restore VBlanks (ending at VBlank 4660).
            total_vblanks = 1494
            total_samples = round(total_vblanks * preview.SAMPLES_PER_VBLANK)
            post_roll_samples = round(15 * preview.SAMPLES_PER_VBLANK)
            clip_samples = round(303 * 2 * preview.SAMPLES_PER_VBLANK)
            start_sample = total_samples - post_roll_samples - clip_samples
            end_sample = total_samples - post_roll_samples

            # Mark pre-shot with 1000, in-window with 12345, post-roll with 2000.
            pcm = bytearray(total_samples * 4)
            pre_pair = struct.pack("<hh", 1000, -1000)
            mid_pair = struct.pack("<hh", 12345, -12345)
            post_pair = struct.pack("<hh", 2000, -2000)
            pcm[0 : start_sample * 4] = pre_pair * start_sample
            pcm[start_sample * 4 : end_sample * 4] = mid_pair * clip_samples
            pcm[end_sample * 4 : total_samples * 4] = post_pair * post_roll_samples

            with wave.open(str(raw_wav), "wb") as dst:
                dst.setnchannels(2)
                dst.setsampwidth(2)
                dst.setframerate(44100)
                dst.writeframes(pcm)

            ok, written = preview._trim_arc_wav(
                raw_wav,
                out_wav,
                first_shot_vb=4040,
                last_shot_vb=4644,
                step=2,
                frame_count=303,
                end_run_vb=4660,
            )
            self.assertTrue(ok)
            self.assertEqual(written, clip_samples)
            with wave.open(str(out_wav), "rb") as trimmed:
                self.assertEqual(trimmed.getnframes(), clip_samples)
                frames = trimmed.readframes(clip_samples)
            self.assertEqual(frames[:4], mid_pair)
            self.assertEqual(frames[-4:], mid_pair)
            self.assertNotIn(pre_pair, frames)
            self.assertNotIn(post_pair, frames)

            # Exact C++ sample-cursor slicing ignores pre-shot and post-roll completely.
            out_exact = Path(tmp) / "trimmed_exact.wav"
            ok_exact, exact_written = preview._trim_arc_wav(
                raw_wav,
                out_exact,
                first_shot_vb=4040,
                last_shot_vb=4644,
                step=1,
                frame_count=303,
                end_run_vb=4660,
                audio_frame_start=start_sample,
                audio_frame_end=end_sample,
            )
            self.assertTrue(ok_exact)
            self.assertEqual(exact_written, end_sample - start_sample)
            with wave.open(str(out_exact), "rb") as exact_wav:
                exact_frames = exact_wav.readframes(exact_written)
            self.assertNotIn(pre_pair, exact_frames)
            self.assertNotIn(post_pair, exact_frames)

            # Near-silent (-90 dBFS, +/-1 LSB) audio must be detected as silent (hasAudio=False).
            quiet_wav = Path(tmp) / "quiet.wav"
            quiet_out = Path(tmp) / "quiet_trimmed.wav"
            with wave.open(str(quiet_wav), "wb") as dst:
                dst.setnchannels(2)
                dst.setsampwidth(2)
                dst.setframerate(44100)
                dst.writeframes(struct.pack("<hh", 0, 1) * 44100)
            ok_quiet, quiet_written = preview._trim_arc_wav(
                quiet_wav,
                quiet_out,
                first_shot_vb=4000,
                last_shot_vb=4060,
                step=2,
                frame_count=31,
                end_run_vb=4070,
                audio_frame_start=0,
                audio_frame_end=44100,
            )
            self.assertFalse(ok_quiet)
            self.assertEqual(quiet_written, 0)


if __name__ == "__main__":
    unittest.main()
