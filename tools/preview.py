#!/usr/bin/env python3
"""Compare settings, trusted mods, recorded frames and the native battle particle pass locally."""

from __future__ import annotations

import argparse
import array
import base64
import concurrent.futures
import contextlib
import functools
import io
import ipaddress
import json
import math
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import tomllib
import wave
import webbrowser
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import route
from checkpoints import FIELD_START, MAX_OFFSET, camp_card, stage_caption, stage_catalog
from mods import validate_bundle
from simulate import build_isolated_env

ROOT = Path(__file__).resolve().parents[1]
DECOMP = ROOT / "third_party/bof3-decomp"
ROUTES = {
    "mine": ("dauna-exterior", 10994, "Dauna · timber and lamps"),
    "title": ("new-game", 1910, "Title · start prompt"),
    "names": ("new-game", 3370, "New game · name entry"),
    "breath": ("dauna-exterior", 7505, "Dauna · breath trail"),
    "crystal": ("dauna-exterior", 7128, "Dauna · crystal"),
    "bridge": ("dauna-exterior", 14693, "Dauna · stairs"),
    "dialogue": ("render-motion", 54300, "Yraall · dialogue"),
    "recovery": ("render-motion", 36840, "Cedar Woods · dream"),
    "menu": ("render-motion", 56460, "Party · equipment"),
    "shop": ("render-motion", 58900, "McNeil · shop"),
    "path": ("render-motion", 57611, "Yraall · party shadows"),
    "town": ("render-motion", 59471, "Yraall · camera turn"),
    "battle": ("yraall-party-shop-battle", 61356, "Yraall · enemy attack"),
    "world": ("h3-story", 2880, "World map · Yraall"),
    "influence": ("h3-story", 8148, "Yraall Road · spell"),
    "pond": ("h3-bunyan-approach", 33757, "Cedar Woods · woodcutter"),
    "lock": ("h3-bunyan-plate", 51762, "Cedar Woods · cottage door"),
    "table": ("h3-bunyan-plate", 52962, "Cottage · search"),
    "plate": ("h3-bunyan-plate", 56558, "Items · Plate"),
}
SIZES = (
    "960x540",
    "960x720",
    "1280x800",
    "1280x720",
    "1260x540",
    "1600x500",
    "1600x450",
    "1600x400",
    "1920x1080",
    "1920x1200",
    "2560x1440",
    "3440x1440",
    "3840x2160",
)
# File locations, free text, online services and mod privileges never become replay arguments.
LOCAL_ONLY = ("mods.", "updates.", "content.", "achievements.", "saves.", "disc.", "log.")
ELEMENTS = ("FIRE", "FROST", "ELECTRIC", "EARTH", "WIND", "HOLY", "PSIONIC", "STATUS", "DEATH")
# Successful outcomes which bypass the regular item callback table.
STAT_GRANTS = {
    ("Item", 20): "Might",
    ("Weapon", 11): "Protect",
    ("Weapon", 23): "Might",
    ("Weapon", 54): "Shield",
    ("Armor", 17): "Speed",
}


def source(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def records(data: str, kind: str):
    """Names and action inputs stay with the developer's local game tables."""
    for slot, raw in enumerate(
        re.findall(rf"^    {kind.upper()}\((.*?)\)(?:,\n|\}};)", data, re.M | re.S)
    ):
        name, *fields = re.split(r",\s*", raw)
        tokens = {"T_SP": " ", "T_APOS": "'", "T_DOT": ".", "T_DASH": "-"}
        name = "".join(tokens.get(s, s.strip('"')) for s in name.split())
        yield slot, name, fields


def mask(text: str) -> int:
    return sum(1 << ELEMENTS.index(s) for s in re.findall("ELEM_([A-Z]+)", text))


def sample(name, group, kind, slot, power=0, element=0, area=False, detail=""):
    return {
        "name": name,
        "group": group,
        "detail": detail,
        "event": [kind, slot, power, element, int(area)],
    }


def abilities(data):
    for slot, name, fields in records(data, "Ability"):
        aim, _, category, cost, power, elements = fields[:6]
        if "ABILITY_ELEMENT_DEATH" in fields[6]:
            elements += " | ELEM_DEATH"
        group = category.removeprefix("ABILITY_TYPE_").rstrip(")").title()
        aim = aim.removeprefix("ABILITY_TARGET_")
        area = aim.startswith(("ALL_", "EVERYONE", "ENEMIES_SELECT")) and group not in (
            "Assist",
            "Heal",
        )
        detail = f"{slot:03} · {cost} AP · {aim.split('_UNK')[0].replace('_', ' ').lower()}"
        if name in ("", "Noting"):
            group = "Unused"
        yield sample(
            name or "Empty", group, "impact", slot, int(power), mask(elements), area, detail
        )


def item_event(handler):
    """Representative successful receivers for the item studies, without simulating a roll."""
    if handler.startswith("Cast"):
        return "impact", handler[4:]
    if handler.startswith("Revive"):
        return "revive", "Raise Dead"
    if handler.startswith("Heal") and handler.endswith("AP"):
        return "ap", None
    if handler in {"HealFullHP", "Heal240HP", "FullRestore", "UseMandrake"}:
        return "heal", "Restore"
    if handler.startswith("Heal"):
        return "heal", "Heal"
    if handler in {"ItemCurePoison", "CureBlindness", "CurePetrification", "CureAilments"}:
        return "impact", "Purify"
    return {
        "DrainAP": ("impact", "Leech Power"),
        "UseAngler": ("impact", "Quake"),
        "InflictInkBlindness": ("status", "Blind"),
        "StopTurns": ("impact", "Slow"),
        "DoubleRewards": ("impact", "Charm"),
        "CureStatusChance": ("heal", "Purify"),
    }[handler]


def equipment(data, actions):
    table = source(DECOMP / "src/overlays/battle/battle/15/battle_item_effects.c")
    callbacks = table.split("g_BattleItemEffects[BATTLE_ITEM_EFFECT_COUNT]")[-1].split("};")[0]
    handlers = re.findall(r"\bBattle_(\w+)", callbacks)
    # Learned variants can share a name with an earlier regular ability.
    by_name = {a["name"].casefold(): a["event"] for a in reversed(actions)}
    for category in ("Item", "Weapon", "Armor"):
        raw = table.split(f"g_Battle{category}EffectIds[")[1].split("};")[0]
        effects = [int(x, 16) for x in re.findall(r"0x[\dA-Fa-f]+", raw)]
        for slot, name, fields in records(data, category):
            if category == "Weapon":
                element = mask(fields[3])
                detail = fields[3].removeprefix("ELEM_").title() if element else "Plain"
                yield sample(name, "Strike", "weapon", slot, element=element, detail=detail)
            granted = STAT_GRANTS.get((category, slot))
            if not granted and not effects[slot]:
                continue
            kind, ability = ("impact", granted) if granted else item_event(handlers[effects[slot]])
            event = by_name[ability.casefold()][1:] if ability else (0, 0, 0, 0)
            yield sample(
                name, "Use", kind, *event, detail=f"{category} · {ability or 'Restore AP'}"
            )


def samples(catalog):
    data = DECOMP / "src/engine/game/00/data.c"
    if data.is_file():
        text = source(data)
        actions = list(abilities(text))
        profiles = catalog["profiles"]
        if len(actions) != len(profiles) or any(
            (action["group"] == "Unused") != p["unused"]
            for action, p in zip(actions, profiles, strict=True)
        ):
            raise ValueError(
                "The ability table no longer matches the probe. Check the submodule and rebuild."
            )
        yield from actions
        yield from equipment(text, actions)
        names = source(DECOMP / "include/game/gene.h").split("GENE_EMPTY")[0]
        for name, slot in re.findall(r"\bGENE_([A-Z]+)\s*=\s*(\d+)", names):
            yield sample(name.title(), "Gene", "gene", int(slot))
    forms = [
        "Default",
        "Flame Dragon",
        "Warrior",
        "Mammoth",
        "True Kaiser",
        "Trygon",
        "Wildfire",
        "Failure Kaiser",
        "Berserk Kaiser",
        "Whelp",
        "Hybrid",
        "Tiamat",
        "Myrmidon",
        "Mammoth variant",
        "Pygmy",
        *(f"Party fusion {i + 1}" for i in range(10)),
        "Weretiger",
    ]
    for i, name in enumerate(forms):
        yield sample(name, "Form", "form", i, detail=f"Form {i}")
    header = source(ROOT / "src/sdk/runtime/feedback.h")
    cues = header.split("enum class FeedbackCueID")[1].split("{")[1].split("Count,")[0]
    for slot, key in enumerate(re.findall(r"^\s*(\w+)\s*(?:= 0)?,", cues, re.M)):
        if key not in {"SpellCast", "SpellImpact"}:
            yield sample(re.sub(r"(?<=[a-z])([A-Z])", r" \1", key), "Cue", "cue", slot)
    for i, shape in enumerate(catalog["shapes"]):
        yield sample(shape.replace("_", " ").title(), "Shape", "shape", i)
    for i, name in enumerate(catalog["auras"]):
        yield sample(name, "Aura", "aura", i, detail="Sustained status")


def pack_manifest(path):
    if path.is_symlink():
        return None
    if path.is_file() and path.suffix.lower() == ".pk4":
        validate_bundle.validate(path)
        with zipfile.ZipFile(path) as archive:
            return tomllib.loads(archive.read("mod.toml").decode())
    manifest = path / "mod.toml"
    if manifest.is_file() and not manifest.is_symlink() and manifest.stat().st_size <= 65536:
        return tomllib.loads(source(manifest))
    return None


def mod_control(spec):
    key, label = spec["key"], spec.get("label", spec["key"])
    if not re.fullmatch(r"[a-zA-Z0-9._-]+", key):
        raise ValueError("Invalid mod setting key")
    field = {"id": key, "label": label, "help": spec.get("help", "")}
    for condition in ("enabled_when", "visible_when"):
        if rule := spec.get(condition):
            field[condition] = {
                k: str(int(v)) if isinstance(v, bool) else str(v) for k, v in rule.items()
            }
    kind = spec["type"]
    if kind in {"bool", "toggle"}:
        return {
            **field,
            "choices": [["0", "Off"], ["1", "On"]],
            "default": str(int(spec["default"])),
        }
    if kind in {"int", "slider"}:
        return {
            **field,
            "range": [spec["min"], spec["max"], spec.get("step", 1)],
            "default": str(spec["default"]),
        }
    if kind in {"choice", "enum"}:
        values = spec.get("choices") or spec["options"]
        labels = spec.get("labels") or values
        choices = list(zip(values, labels, strict=True))
        return {**field, "choices": choices, "default": spec["default"]}
    return None


def packs(directory):
    if not directory:
        return
    seen = set()
    for path in sorted(directory.iterdir()):
        try:
            mod = pack_manifest(path)
            if not mod:
                continue
            key = mod["id"]
            if not re.fullmatch("[a-z0-9]+(-[a-z0-9]+)*", key) or key in seen:
                raise ValueError("Invalid or duplicate mod ID")
            seen.add(key)
            fields = [v for s in mod.get("settings", []) if (v := mod_control(s))]
            yield {
                "id": key,
                "name": mod["name"],
                "description": mod.get("description", ""),
                "version": mod.get("version", ""),
                "category": mod.get("category", "Mod"),
                "fields": fields,
                "internals": bool(mod.get("internals")),
                "slots": [
                    slot
                    for slot in (
                        "profile",
                        "theme",
                        "ui_layout",
                        "brightmaps",
                        "scaling_rules",
                        "localization",
                    )
                    if mod.get(slot)
                ],
            }
        except (
            ValueError,
            TypeError,
            KeyError,
            AttributeError,
            OSError,
            zipfile.BadZipFile,
        ) as exc:
            print(f"Skipping {path.name}: {exc}", file=sys.stderr)


def checked(spec, value):
    if not isinstance(value, str) or len(value) > 128 or any(c in value for c in "\r\n\0"):
        raise ValueError("Invalid value")
    if any(value == key for key, _ in spec.get("choices", [])):
        return value
    if "range" in spec and re.fullmatch(r"-?\d+(\.\d+)?", value):
        low, high, step = spec["range"]
        if low <= float(value) <= high and (not isinstance(step, int) or "." not in value):
            return value
    raise ValueError(f"Value outside {spec['label']}")


def preset_overrides(table, settings, prefix=""):
    """Read canonical sections or dotted setting IDs, excluding private and host-specific fields."""
    for key, value in table.items():
        path = prefix + key
        if isinstance(value, dict):
            yield from preset_overrides(value, settings, path + ".")
        elif path in settings:
            spec = settings[path]
            if spec["replay"]:
                text = str(value).lower() if isinstance(value, bool) else str(value)
                yield spec["id"], checked(spec, text)
        elif path not in {"name", "description", "schema", "schema_version"}:
            raise ValueError(f"Unknown preset field {path}")


def presets(paths, settings):
    canonical = {s["section"] + "." + s["key"]: s for s in settings.values()}
    for path in paths:
        doc = tomllib.loads(source(path))
        schema = [doc[k] for k in ("schema", "schema_version") if k in doc]
        if not schema or any(type(v) is not int or v != 1 for v in schema):
            raise ValueError(f"{path.name} requires schema = 1")
        entries = doc.get("presets", {path.stem: doc.get("settings", doc)})
        if not isinstance(entries, dict):
            raise ValueError(f"Expected a presets table in {path.name}")
        for name, table in entries.items():
            if not isinstance(table, dict):
                raise ValueError(f"Expected a preset table for {name}")
            fields = dict(preset_overrides(table, settings | canonical))
            if fields:
                yield {"label": name, "values": fields}


def selection(mods, choices):
    if not isinstance(choices, dict):
        raise ValueError("Expected a mod selection")
    lines = []
    active = set()
    for mod, values in choices.items():
        spec = mods.get(mod)
        if not spec or spec["internals"] or not isinstance(values, dict):
            raise ValueError("Choose a trusted pack without game internals")
        if active.intersection(spec["slots"]):
            raise ValueError("Choose one pack per exclusive slot on each side")
        active.update(spec["slots"])
        for field in spec["fields"]:
            if (key := field["id"]) in values:
                lines.append(f"{mod} {key} {checked(field, values[key])}\n")
    content = "".join(lines)
    if len(content.encode()) > 16384:
        raise ValueError("The mod settings exceed the engine's 16 KiB limit")
    return tuple(choices), content


def run(command, work):
    env = build_isolated_env(work, watch=False)
    env.update(BOF3_SAVE_DIR=str(work / "saves"), XDG_CACHE_HOME=str(work / "cache"))
    # Later party routes simulate over 60,000 VBlanks. Slow adapters need a longer replay budget.
    result = subprocess.run(
        command, cwd=work, env=env, capture_output=True, timeout=900 if "--shot" in command else 90
    )
    log = work / "log.txt"
    messages = (
        log.read_text(encoding="utf-8", errors="replace")
        if log.exists()
        else result.stderr.decode(errors="replace")
    )
    if (
        result.returncode
        or b"Validation Error:" in result.stderr
        or "Validation Error:" in messages
    ):
        print(messages[-1500:], file=sys.stderr)
        raise ValueError(
            "Capture failed. Check the terminal, the selected settings and GPU support."
        )
    adapter = re.search(r"GPU adapter=(.+?) driver=", messages)
    return result.stdout, adapter[1] if adapter else "Offscreen"


def image(path):
    return "data:image/png;base64," + base64.b64encode(path.read_bytes()).decode("ascii")


def large_output(size):
    w, h = map(int, size.split("x"))
    return w * h > 1920 * 1080


def clip_ticks(tick, size="1920x1080", stage=None):
    """Keep each side within the memory budget of twelve 1080p samples."""
    width, height = map(int, size.split("x"))
    count = min(48, 12 * 1920 * 1080 // (width * height))
    # Scripted lifts leave the map automatically. Keep both ends inside their visit.
    if stage and stage.max_offset < MAX_OFFSET:
        count = min(count, 1 + (tick - stage.tick + stage.max_offset) // 2)
    return range(tick - 2 * (count - 1), tick + 1, 2)


def clip_sound(path, frames):
    """The last two VBlanks per image include the final tick of the headless run."""
    with wave.open(str(path), "rb") as source:
        if (
            source.getnchannels() != 2
            or source.getsampwidth() != 2
            or source.getframerate() != 44100
        ):
            raise ValueError("Unexpected game audio format")
        # Match the US disc clock in console/kernel/vsync.h, including restored runs.
        samples = round(frames * 2 * 44100 * 3413 * 263 / 53693175)
        if source.getnframes() < samples:
            raise ValueError("The game stopped before recording the whole clip")
        source.setpos(source.getnframes() - samples)
        pcm = source.readframes(samples)
        if len(pcm) != samples * 4:
            raise ValueError("Incomplete stereo recording")
        if not any(pcm):
            return ""
        output = io.BytesIO()
        with wave.open(output, "wb") as track:
            track.setparams(source.getparams())
            track.writeframes(pcm)
    return base64.b64encode(output.getvalue()).decode("ascii")


def scene_args(work, name, tick, size, mode, values, clip=False, stage=None):
    if stage is None:
        script = route.load(route.ROUTES_DIR / f"{ROUTES[name][0]}.txt")
        text = script.flat
        flags = [route.REQUIRES[flag] for flag in script.requires]
    else:
        stage.write_setup(work / "setup.toml")
        text = stage.inputs()
        flags = ["--fast-cd-load", "--sim-setup", "setup.toml", "--load-snapshot", "field.b3s"]
    (work / "route.txt").write_text(text, encoding="utf-8")
    # Six is the largest tick gap the particle clock accepts. Warm up before the measured image.
    frames = range(tick - 90, tick + 1, 6)
    if clip:
        frames = sorted(set(frames).union(clip_ticks(tick, size, stage)))
    warmup = ",".join(map(str, frames))
    args = [
        "--input",
        "route.txt",
        "--headless",
        "--mute-audio",
        "--unthrottled",
        "--renderer",
        "vulkan",
        "--frames",
        str(tick + 1),
        "--shot",
        warmup,
        "--shot-present",
        size,
        "--out",
        str(work),
        "--replay-config-dir",
        str(work / "config"),
        "--save-dir",
        str(work / "saves"),
    ]
    args.extend(flags)
    if mode:
        args.append("--vanilla")
    else:
        for text in values:
            args.extend(["--set", text])
    return args


class Preview:
    """Only paths selected at launch are available to the two preview panes."""

    def __init__(self, args):
        self.args = args
        self.lock = threading.Lock()
        self.resolve = functools.lru_cache(maxsize=128)(self.resolve)
        self.still = functools.lru_cache(maxsize=10)(self.scene)
        self.film = functools.lru_cache(maxsize=48)(self.film)
        with tempfile.TemporaryDirectory() as temp:
            self.data = json.loads(run([args.probe], Path(temp))[0])
        self.stages = dict(stage_catalog()) if self.data.get("survey") else {}
        self.seed = functools.lru_cache(maxsize=3)(self.field_start)
        self.data.update(
            scenes=ROUTES | self.stages,
            offsetLimits={
                name: s.max_offset for name, s in self.stages.items() if s.max_offset < MAX_OFFSET
            },
            sizes=SIZES,
            disc=bool(args.disc),
            privateAudio=ipaddress.IPv4Address(args.bind).is_loopback,
            before=bool(args.before),
            mods=list(packs(args.mods_dir)),
            effects=list(samples(self.data)),
        )
        self.options = {s["id"]: s for s in self.data["settings"]}
        for key, s in self.options.items():
            s["replay"] = bool(s["choices"] or "range" in s) and not key.startswith(LOCAL_ONLY)
        self.mods = {p["id"]: p for p in self.data["mods"]}
        self.data["presets"] = list(presets(args.preset_file, self.options))

    def request(self, req):
        kind = req["kind"]
        if kind == "effect":
            pos = req["index"]
            style = req.get("style", 0)
            if (
                type(pos) is not int
                or not 0 <= pos < len(self.data["effects"])
                or type(req["density"]) is not int
                or not 0 <= req["density"] <= 3
                or type(style) is not int
                or not 0 <= style <= 3
                or not isinstance(req["motion"], bool)
            ):
                raise ValueError("Unknown effect or level")
            study = self.data["effects"][pos]
            event = study["event"].copy()
            if study["group"] == "Unused":
                raise ValueError("Empty action slot")
            if req.get("cast") and event[0] == "impact" and study["group"] != "Use":
                event[0] = "cast"
            if req.get("sustain") and event[0] == "form":
                event[0] = "crest"
            if req.get("plain") and event[0] == "weapon":
                event[3] = 0
            if event[0] == "weapon":
                event[1] = 0  # Regular hits are keyed by element, not item number.
            return self.film(*event, req["density"], int(req["motion"]), style)
        vanilla = req.get("vanilla") is True
        values = tuple(
            f"{k}={checked(self.options[k], v)}"
            for k, v in req["values"].items()
            if self.options[k]["replay"] and not vanilla
        )
        if kind == "values":
            return self.resolve(vanilla, values)
        if kind != "scene" or not self.args.disc:
            raise ValueError("A local disc is required")
        mods, lines = selection(self.mods, req.get("mods", {}))
        if vanilla and mods:
            raise ValueError("Vanilla skips all mods")
        binary = self.args.before if req.get("before") else self.args.binary
        name = req["scene"]
        size = req["size"]
        limit = self.data.get("offsetLimits", {}).get(name, MAX_OFFSET)
        if type(req["offset"]) is not int or abs(req["offset"]) > limit:
            raise ValueError(f"Choose a whole frame offset from {-limit} to {limit}")
        tick = self.data["scenes"][name][1] + req["offset"]
        if not binary or size not in SIZES:
            raise ValueError("Unknown build, size or frame")
        clip = req.get("clip") is True
        if clip and large_output(size):
            raise ValueError("Choose 1080p or smaller for a sequence.")
        with self.lock:
            # Packs can be edited in place. Only cache unmodified single-frame replays.
            capture = self.scene if clip or mods else self.still
            sound = (
                clip
                and req.get("sound") is True
                and self.data["privateAudio"]
                and not vanilla
                and not req.get("before")
            )
            if sound:
                # The field snapshot and its replay must use the same effects-only mix.
                # Reserve headroom for overlapping voices and the browser's audio encoder.
                level = float(req["values"].get("audio.sfx_volume", "1")) * 0.48
                values = (*values, "audio.music_volume=0", f"audio.sfx_volume={level:.6f}")
            return capture(binary, name, tick, size, vanilla, values, mods, lines, clip, sound)

    def resolve(self, vanilla, values):
        with tempfile.TemporaryDirectory() as temp:
            args = ["--vanilla"] if vanilla else list(values)
            return json.loads(run([self.args.probe, *args], Path(temp))[0])["values"]

    def film(self, *args):
        with self.lock, tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            cmd = [self.args.probe, "--effect", "strip.png", *map(str, args)]
            result, adapter = run(cmd, out)
            return dict(json.loads(result), image=image(out / "strip.png"), adapter=adapter)

    @functools.cached_property
    def camp_card(self):
        # The card belongs to this server session. Saves, configs and mods stay inside each run.
        with tempfile.TemporaryDirectory() as temp:
            return camp_card(self.args.binary, self.args.disc, Path(temp)).read_bytes()

    def field_start(self, binary, size, mode, values, mods, lines):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            cmd, _ = self.command(
                work, binary, "world", FIELD_START, size, mode, values, mods, lines
            )
            cmd[cmd.index("--frames") + 1] = str(FIELD_START)
            cmd[cmd.index("--shot") + 1] = str(FIELD_START)
            run([*cmd, "--save-snapshot", "field.b3s"], work)
            seed = (work / "field.b3s").read_bytes()
            return seed

    def command(self, work, binary, name, tick, size, mode, values, mods, lines, clip=False):
        stage = self.stages.get(name)
        (work / "config").mkdir()
        (work / "saves").mkdir()
        if stage or ROUTES[name][0].startswith("h3-"):
            (work / "saves/card1.mcr").write_bytes(self.camp_card)
        if stage:
            # A pack can change during the session. Replay its startup for each capture.
            prepare = self.field_start if mods else self.seed
            snapshot = prepare(binary, size, mode, values, mods, lines)
            (work / "field.b3s").write_bytes(snapshot)
        (work / "config/mods.settings").write_text(lines, encoding="utf-8")
        args = scene_args(work, name, tick, size, mode, values, clip, stage)
        cmd = [binary, "--disc", self.args.disc, *args]
        settings = self.resolve(mode, values)
        if not mode:
            # Earlier builds default to 1x until this flag is present.
            cmd.extend(["--internal-res", settings["video.internal_res"]])
        if mods:
            cmd.extend(["--mods-dir", self.args.mods_dir])
            for mod in mods:
                cmd.extend(["--mod", mod])
        return cmd, settings

    def scene(self, binary, name, tick, size, mode, values, mods, lines, clip=False, sound=False):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            cmd, settings = self.command(
                work, binary, name, tick, size, mode, values, mods, lines, clip
            )
            if sound:
                # The game still mixes with --mute-audio. Never open a host capture device.
                cmd.extend(["--audio-out", "clip.wav"])
            _, adapter = run(cmd, work)
            log = (work / "log.txt").read_text(encoding="utf-8", errors="replace")
            scales = re.findall(r"internal resolution set to (\d+)x", log)
            report = json.loads(source(work / "report.json"))
            if report["status"] != 0 or report["reason"] != "frames reached":
                raise ValueError("Replay ended early")
            caption = ""
            if stage := self.stages.get(name):
                caption = stage_caption(stage.check_capture(report, log), self.data["effects"])
            frames = clip_ticks(tick, size, stage)
            return {
                "sound": clip_sound(work / "clip.wav", len(frames)) if sound else "",
                "lineup": caption,
                "image": image(work / f"shot-{tick}.png"),
                "tick": tick,
                "adapter": adapter,
                "scale": int(scales[-1]) if scales else None,
                "viewport": settings["video.widescreen"],
                "area": report["images"][-1]["image"] if report["images"] else "",
                "frames": len(frames) if clip else 1,
                "cols": 1,
                "step": 2,
                "lead": [image(work / f"shot-{f}.png") for f in frames if f != tick]
                if clip
                else [],
            }


def addresses(bind):
    """Advertise numeric destinations, including a local Tailscale interface when present."""
    if bind != "0.0.0.0":
        return [bind]
    hosts = {"127.0.0.1"}
    if ip := shutil.which("ip"):
        with contextlib.suppress(OSError, ValueError, subprocess.SubprocessError):
            interfaces = subprocess.check_output(
                [ip, "-j", "-4", "address", "show", "up"], timeout=2
            )
            for device in json.loads(interfaces):
                if not device["ifname"].startswith(("docker", "br-", "veth")):
                    hosts.update(
                        a["local"] for a in device.get("addr_info", []) if a["scope"] == "global"
                    )
    if len(hosts) == 1:
        with contextlib.suppress(OSError):
            hosts.update(socket.gethostbyname_ex(socket.gethostname())[2])
    if tailscale := shutil.which("tailscale"):
        with contextlib.suppress(OSError, ValueError, subprocess.SubprocessError):
            ips = subprocess.check_output(
                [tailscale, "ip", "-4"], stderr=subprocess.DEVNULL, timeout=2
            )
            hosts.update(str(ipaddress.IPv4Address(addr)) for addr in ips.decode().split())
    return sorted(hosts, key=lambda addr: (addr != "127.0.0.1", addr))


def authority(ip, port):
    return ip if port == 80 else f"{ip}:{port}"


def compile_preview_script(path: Path) -> str:
    esbuild = ROOT / "web" / "node_modules" / ".bin" / "esbuild"
    binary = str(esbuild) if esbuild.is_file() else shutil.which("esbuild")
    if not binary:
        raise RuntimeError(
            "esbuild is required to serve tools/preview.ts (install esbuild or run npm ci in web/)."
        )
    return subprocess.check_output([binary, str(path), "--target=es2022"], text=True)


def handler(preview, token, shared):
    assets = {
        "/": (
            "text/html",
            source(Path(__file__).with_suffix(".html")).replace(
                "$PREVIEW_TOKEN", "" if shared else token
            ),
        ),
        "/preview.js": (
            "text/javascript",
            compile_preview_script(Path(__file__).with_suffix(".ts")),
        ),
        "/catalog": ("application/json", json.dumps(preview.data, allow_nan=False)),
    }

    class Handler(BaseHTTPRequestHandler):
        timeout = 30

        def valid_host(self):
            ip, port = self.connection.getsockname()
            return self.headers.get("Host") == authority(ip, port)

        def authorized(self):
            key = self.headers.get("X-Preview", "")
            return key.isascii() and secrets.compare_digest(key, token)

        def reply(self, status, body, mime="application/json"):
            data = body.encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", mime + "; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header(
                "Content-Security-Policy",
                "default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; img-src data: blob:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'",
            )
            self.end_headers()
            with contextlib.suppress(BrokenPipeError, ConnectionResetError):
                self.wfile.write(data)

        def do_GET(self):  # noqa: N802
            if not self.valid_host() or self.path not in assets:
                self.send_error(404)
                return
            if self.path == "/catalog" and not self.authorized():
                self.reply(
                    403, json.dumps({"error": "Use the full preview link printed by the server."})
                )
                return
            mime, body = assets[self.path]
            self.reply(200, body, mime)

        def do_POST(self):  # noqa: N802
            if (
                self.path != "/preview"
                or not self.valid_host()
                or self.headers.get("Origin") != "http://" + self.headers["Host"]
                or not self.authorized()
                or self.headers.get("Content-Type") != "application/json"
            ):
                self.send_error(403)
                return
            try:
                size = int(self.headers.get("Content-Length", "0"))
                if not 0 < size <= 65536:
                    raise ValueError("Invalid request size")
                result = preview.request(json.loads(self.rfile.read(size)))
                self.reply(200, json.dumps(result, allow_nan=False))
            except (TypeError, KeyError, AttributeError, IndexError, OverflowError, RecursionError):
                self.reply(400, json.dumps({"error": "Invalid preview selection"}))
            except ValueError as exc:
                self.reply(400, json.dumps({"error": str(exc)}))
            except (OSError, subprocess.TimeoutExpired) as exc:
                print(exc, file=sys.stderr)
                self.reply(
                    500, json.dumps({"error": "Capture unavailable. See the terminal for details."})
                )

    return Handler


SYNTHETIC_SCENES = ("lighting", "shadows", "water", "occlusion", "wind", "particles")
SYNTHETIC_PRESETS = ("vanilla", "enhanced", "diorama")


def _parse_csv(raw: str, allowed: tuple[str, ...], *, allow_all: bool = False) -> list[str]:
    items = [part.strip() for part in raw.split(",") if part.strip()]
    if not items:
        raise ValueError("Expected at least one item")
    if allow_all and items == ["all"]:
        return list(allowed)
    invalid = [item for item in items if item not in allowed]
    if invalid:
        raise ValueError(f"Unknown selection: {', '.join(invalid)} (valid: {', '.join(allowed)})")
    return list(dict.fromkeys(items))


def _run_synthetic_preset(
    probe: Path,
    out_dir: Path,
    preset: str,
    scenes: list[str],
    width: int,
    height: int,
    shader_dir: Path | None,
) -> dict[str, dict]:
    preset_dir = out_dir / preset
    preset_dir.mkdir(parents=True, exist_ok=True)
    scene_args_list = ["all"] if set(scenes) == set(SYNTHETIC_SCENES) else scenes
    captured: dict[str, dict] = {}
    for scene in scene_args_list:
        cmd = [
            str(probe),
            "--synthetic-showcase",
            "--scene",
            scene,
            "--out",
            str(preset_dir),
            "--preset",
            preset,
            "--width",
            str(width),
            "--height",
            str(height),
        ]
        if shader_dir:
            cmd.extend(["--shader-dir", str(shader_dir)])
        with tempfile.TemporaryDirectory() as work:
            stdout, _ = run(cmd, Path(work))
        payload = json.loads(stdout)
        for item in payload["scenes"]:
            captured[item["scene"]] = item
    return captured


def _run_disc_route_pair(
    args: argparse.Namespace,
    out_dir: Path,
    scene: str,
    size: str,
) -> dict:
    _, tick, caption = ROUTES[scene]
    before_dir = out_dir / "before"
    after_dir = out_dir / "after"
    before_dir.mkdir(parents=True, exist_ok=True)
    after_dir.mkdir(parents=True, exist_ok=True)
    before_bin = args.before or args.binary
    before_vanilla = args.before is None
    pairs = (
        ("before", before_bin, before_vanilla, before_dir / f"{scene}.png"),
        ("after", args.binary, False, after_dir / f"{scene}.png"),
    )
    for _, binary, vanilla, dst in pairs:
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "config").mkdir()
            (work / "saves").mkdir()
            cmd = [
                str(binary),
                "--disc",
                str(args.disc),
                *scene_args(work, scene, tick, size, vanilla, ()),
            ]
            if args.shader_dir and not vanilla:
                cmd.extend(["--shader-dir", str(args.shader_dir)])
            run(cmd, work)
            shutil.copy2(work / f"shot-{tick}.png", dst)
    return {
        "scene": scene,
        "title": caption,
        "before": f"before/{scene}.png",
        "after": f"after/{scene}.png",
        "beforePreset": "before" if args.before else "vanilla",
        "afterPreset": "enhanced",
    }


def batch_capture(args: argparse.Namespace) -> dict:
    """Capture parallel before/after pairs and emit pack-input.json for bof3-previews."""
    if not args.out:
        raise ValueError("--batch-capture requires --out <dir>")
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    jobs = max(1, args.jobs)
    use_disc = bool(args.disc) and not args.synthetic

    entries = []
    if use_disc:
        scenes = _parse_csv(args.scenes or "mine,battle,town", tuple(ROUTES))
        size = f"{args.width}x{args.height}"
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda s: _run_disc_route_pair(args, out_dir, s, size), scenes))
        for index, item in enumerate(results, start=1):
            entries.append(
                {
                    "id": f"{index:02d}-{item['scene']}",
                    **item,
                    "width": args.width,
                    "height": args.height,
                }
            )
        manifest = {
            "schema": 1,
            "mode": "disc",
            "track": args.track or "local-capture",
            "title": args.title or "Local Disc Capture",
            "width": args.width,
            "height": args.height,
            "presets": ["before" if args.before else "vanilla", "enhanced"],
            "entries": entries,
        }
    else:
        scenes = _parse_csv(args.scenes or "all", SYNTHETIC_SCENES, allow_all=True)
        presets_list = _parse_csv(args.presets or "vanilla,diorama", SYNTHETIC_PRESETS)
        with concurrent.futures.ThreadPoolExecutor(
            max_workers=min(jobs, len(presets_list))
        ) as pool:
            futures = {
                preset: pool.submit(
                    _run_synthetic_preset,
                    args.probe,
                    out_dir,
                    preset,
                    scenes,
                    args.width,
                    args.height,
                    args.shader_dir,
                )
                for preset in presets_list
            }
            by_preset = {preset: fut.result() for preset, fut in futures.items()}
        baseline = presets_list[0]
        targets = presets_list[1:] if len(presets_list) > 1 else [baseline]
        index = 1
        for target in targets:
            for scene in scenes:
                before_item = by_preset[baseline][scene]
                after_item = by_preset[target][scene]
                entry = {
                    "id": f"{index:02d}-{scene}-{baseline}-vs-{target}"
                    if target != baseline
                    else f"{index:02d}-{scene}-{baseline}",
                    "scene": scene,
                    "title": f"{scene.title()} ({baseline} vs {target})"
                    if target != baseline
                    else f"{scene.title()} ({baseline})",
                    "before": f"{baseline}/{scene}.png",
                    "after": f"{target}/{scene}.png",
                    "beforePreset": baseline,
                    "afterPreset": target,
                    "width": args.width,
                    "height": args.height,
                    "ms": {
                        "before": round(float(before_item["ms"]), 2),
                        "after": round(float(after_item["ms"]), 2),
                    },
                }
                entries.append(entry)
                index += 1
        manifest = {
            "schema": 1,
            "mode": "synthetic",
            "track": args.track or "synthetic-showcase",
            "title": args.title or "Disc-Free Synthetic Showcase",
            "width": args.width,
            "height": args.height,
            "presets": presets_list,
            "entries": entries,
        }

    pack_path = out_dir / "pack-input.json"
    pack_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return {"packInput": str(pack_path), "entries": len(entries), "mode": manifest["mode"]}


ENCOUNTER_TABLE_PATH = ROOT / "third_party/bof3-decomp/exports/encounter_table.json"
DEV_ROOM_HEADER_PATH = ROOT / "src/sdk/runtime/dev_room.h"
VALID_PREVIEW_CASTERS = (
    "Ryu",
    "Nina",
    "Garr",
    "Teepo",
    "Rei",
    "Momo",
    "Peco",
    "Dragon",
    "Whelp",
    "Boss",
)


def _resolve_preview_caster(ability: dict) -> str:
    aid = int(ability["id"])
    enum_name = str(ability.get("enum_name", ""))
    # Special caster rules enforced by SimBattle::Queue (sim_save.cpp).
    if aid == 64 or enum_name == "ABILITY_WERETIGER":
        return "Rei"
    if aid == 217 or enum_name == "ABILITY_RESTORE_FORM":
        return "Dragon"
    if enum_name in {"ABILITY_HEAD_CRACKER", "ABILITY_PARALYZER", "ABILITY_NUE_STOMP"}:
        return "Boss"
    source = str(ability.get("source", ""))
    casters = [str(c) for c in ability.get("authentic_casters", [])]
    if source == "enemy_only":
        return "Boss"
    if source == "dragon" and aid != 151:
        return "Dragon"
    for raw in casters:
        base = raw.split("(", 1)[0].strip()
        if base in VALID_PREVIEW_CASTERS:
            return base
    return "Boss" if source == "enemy_only" else "Ryu"


def _load_preview_auras() -> list[dict]:
    if not DEV_ROOM_HEADER_PATH.is_file():
        return []
    text = DEV_ROOM_HEADER_PATH.read_text(encoding="utf-8")
    block = text.split("kPreviewAuras{", 1)[-1].split("};", 1)[0]
    labels = re.findall(r'PreviewAura\{\s*"([^"]+)"', block)
    return [
        {
            "kind": "aura",
            "id": idx,
            "name": label,
            "slug": f"aura-{idx:02d}-{re.sub(r'[^a-z0-9]+', '-', label.lower()).strip('-')}",
            "caster": "Ryu",
            "encounter_id": 1,
            "area_id": 24,
        }
        for idx, label in enumerate(labels)
    ]


def _is_placeholder_ability(item: dict) -> bool:
    aid = int(item["id"])
    return (
        aid == 0
        or str(item.get("source", "")).strip().lower() == "placeholder"
        or not str(item.get("name", "")).strip()
    )


def build_spell_capture_plan(
    *, ids: list[int] | None = None, include_auras: bool = False
) -> list[dict]:
    """Build the canonical 215-spell (+ optional 19-aura) capture plan from encounter_table.json."""
    table = json.loads(ENCOUNTER_TABLE_PATH.read_text(encoding="utf-8"))
    abilities_list = table.get("abilities", [])
    encounters_by_id = {int(e["id"]): e for e in table.get("encounters", [])}
    wanted = set(ids) if ids is not None else None
    plan: list[dict] = []
    for item in abilities_list:
        aid = int(item["id"])
        placeholder = _is_placeholder_ability(item)
        if wanted is None and placeholder:
            continue
        if wanted is not None and aid not in wanted:
            continue
        enc_id = int(
            item.get("canonical_encounter_id") or item.get("fallback_open_encounter_id") or 47
        )
        if aid == 151 and enc_id == 37:
            enc_id = 47
        enc = encounters_by_id.get(enc_id, {})
        area_id = int(
            item.get("canonical_area_id") or enc.get("field_area", {}).get("area_id", 165)
        )
        name = str(item.get("name") or f"Ability {aid:03d}")
        slug = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-") or f"ability-{aid:03d}"
        plan.append(
            {
                "kind": "ability",
                "id": aid,
                "name": name,
                "slug": f"{aid:03d}-{slug}",
                "source": str(item.get("source", "")),
                "placeholder": placeholder,
                "caster": _resolve_preview_caster(item),
                "encounter_id": enc_id,
                "area_id": area_id,
            }
        )
    if wanted:
        missing = wanted.difference(entry["id"] for entry in plan)
        if missing:
            raise ValueError(f"Unknown ability IDs {', '.join(map(str, sorted(missing)))}")
    if include_auras:
        plan.extend(_load_preview_auras())
    return plan


NTSC_VBLANK_HZ = 53693175 / (3413 * 263)
SAMPLES_PER_VBLANK = 44100 * 3413 * 263 / 53693175


def _trim_arc_wav(
    audio_wav: Path,
    out_wav: Path,
    *,
    first_shot_vb: int,
    last_shot_vb: int,
    step: int,
    frame_count: int,
    end_run_vb: int,
    audio_frame_start: int | None = None,
    audio_frame_end: int | None = None,
) -> tuple[bool, int]:
    """Slice engine WAV by exact C++ shot sample cursors (or tail-aligned fallback)."""
    if not audio_wav.is_file() or audio_wav.stat().st_size <= 44:
        return False, 0
    with wave.open(str(audio_wav), "rb") as src:
        if src.getnchannels() != 2 or src.getsampwidth() != 2 or src.getframerate() != 44100:
            raise ValueError("Unexpected game audio format")
        total_frames = src.getnframes()
        if (
            audio_frame_start is not None
            and audio_frame_end is not None
            and audio_frame_end > audio_frame_start
        ):
            start_sample = max(0, audio_frame_start)
            extra = round(max(0, step - 1) * SAMPLES_PER_VBLANK)
            end_sample = min(total_frames, audio_frame_end + extra)
            clip_samples = end_sample - start_sample
        else:
            post_roll_vblanks = max(0, end_run_vb - (last_shot_vb + step - 1))
            end_sample = total_frames - round(post_roll_vblanks * SAMPLES_PER_VBLANK)
            span_vblanks = max(frame_count * step, (last_shot_vb - first_shot_vb) + step)
            clip_samples = round(span_vblanks * SAMPLES_PER_VBLANK)
            if end_sample < clip_samples:
                raise ValueError(
                    f"Recorded audio ({total_frames} frames) shorter than shot window ({clip_samples})"
                )
            start_sample = end_sample - clip_samples
        if clip_samples <= 0 or start_sample + clip_samples > total_frames:
            raise ValueError(
                f"Invalid audio slice [{start_sample}:{start_sample + clip_samples}] for {total_frames}"
            )
        src.setpos(start_sample)
        pcm = src.readframes(clip_samples)
        if len(pcm) != clip_samples * 4:
            raise ValueError("Incomplete stereo recording")
        samples = array.array("h")
        samples.frombytes(pcm)
        if not samples:
            return False, 0
        rms = math.sqrt(sum(s * s for s in samples) / len(samples)) / 32768.0
        if rms <= 10.0 ** (-85.0 / 20.0):
            return False, 0
        with wave.open(str(out_wav), "wb") as dst:
            dst.setparams(src.getparams())
            dst.writeframes(pcm)
    return True, clip_samples


def _encode_arc_media(
    frame_dir: Path,
    audio_wav: Path,
    mp4_out: Path,
    webp_out: Path,
    *,
    step: int,
    end_run_vb: int,
    audio_frame_start: int | None = None,
    audio_frame_end: int | None = None,
) -> tuple[bool, int]:
    """Encode sequential PNGs + exact shot-aligned WAV into +faststart H.264/AAC MP4 + VP8L."""
    frames = sorted(frame_dir.glob("shot-*.png"), key=lambda p: int(p.stem.split("-")[-1]))
    if not frames:
        raise ValueError(f"No spell capture frames emitted in {frame_dir}")
    first_shot_vb = int(frames[0].stem.split("-")[-1])
    last_shot_vb = int(frames[-1].stem.split("-")[-1])
    seq_dir = frame_dir / "seq"
    seq_dir.mkdir(exist_ok=True)
    for idx, src_png in enumerate(frames):
        shutil.copy2(src_png, seq_dir / f"f{idx:04d}.png")
    peak_src = frames[len(frames) // 2]
    mp4_out.parent.mkdir(parents=True, exist_ok=True)
    webp_out.parent.mkdir(parents=True, exist_ok=True)

    trimmed_wav = frame_dir / "trimmed.wav"
    has_audio, clip_samples = _trim_arc_wav(
        audio_wav,
        trimmed_wav,
        first_shot_vb=first_shot_vb,
        last_shot_vb=last_shot_vb,
        step=step,
        frame_count=len(frames),
        end_run_vb=end_run_vb,
        audio_frame_start=audio_frame_start,
        audio_frame_end=audio_frame_end,
    )
    if has_audio and clip_samples > 0:
        exact_fps = f"{len(frames) * 44100.0 / clip_samples:.6f}"
    else:
        exact_fps = f"{NTSC_VBLANK_HZ / step:.6f}"
    ff_cmd = [
        "ffmpeg",
        "-y",
        "-loglevel",
        "error",
        "-framerate",
        exact_fps,
        "-i",
        str(seq_dir / "f%04d.png"),
    ]
    if has_audio:
        ff_cmd.extend(["-i", str(trimmed_wav), "-c:a", "aac", "-b:a", "96k"])
    else:
        ff_cmd.append("-an")
    ff_cmd.extend(
        [
            "-c:v",
            "libx264",
            "-preset",
            "slow",
            "-crf",
            "20",
            "-maxrate",
            "4500k",
            "-bufsize",
            "9000k",
            "-pix_fmt",
            "yuv420p",
            "-movflags",
            "+faststart",
            str(mp4_out),
        ]
    )
    subprocess.run(ff_cmd, check=True)
    subprocess.run(
        [
            "ffmpeg",
            "-y",
            "-loglevel",
            "error",
            "-i",
            str(peak_src),
            "-c:v",
            "libwebp",
            "-lossless",
            "1",
            "-compression_level",
            "6",
            str(webp_out),
        ],
        check=True,
    )
    return has_audio, mp4_out.stat().st_size


_RE_CAST = re.compile(r"Cast ability=(\d+)\b.*\bvblank=(\d+)")
_RE_COMPLETED = re.compile(r"Completed ability=(\d+)\b.*\bvblank=(\d+)")
_RE_AURA_APPLIED = re.compile(r"Preview aura_applied\b.*\bvblank=(\d+)")

LEAD_IN_VBLANKS = 60
SETTLE_TAIL_VBLANKS = 24
TRANSFORM_SETTLE_TAIL_VBLANKS = 108
MIN_ARC_VBLANKS = 240
MAX_ARC_VBLANKS = 720
MAX_CONFIRMED_ARC_VBLANKS = 1800
FALLBACK_ARC_VBLANKS = 420
AURA_LEAD_IN_VBLANKS = 30
AURA_DURATION_VBLANKS = 300
PROBE_CAP_VBLANKS = 3000


def parse_spell_arc_window(
    log_text: str, *, entry: dict, field_start: int
) -> tuple[int, int, dict[str, object]]:
    """Derive synchronized Before -> During -> After VBlank bounds from live battle state logs."""
    if entry["kind"] == "aura":
        match = _RE_AURA_APPLIED.search(log_text)
        if match:
            aura_vb = int(match.group(1))
            start_vb = max(field_start + 30, aura_vb - AURA_LEAD_IN_VBLANKS)
            end_vb = aura_vb + AURA_DURATION_VBLANKS
            return (
                start_vb,
                end_vb,
                {
                    "cast_vblank": aura_vb,
                    "completed_vblank": None,
                    "start_vblank": start_vb,
                    "end_vblank": end_vb,
                    "matched_ability": True,
                    "reserved_control": False,
                    "observed_abilities": [],
                },
            )
        start_vb, end_vb = field_start + 900, field_start + 1260
        return (
            start_vb,
            end_vb,
            {
                "cast_vblank": None,
                "completed_vblank": None,
                "start_vblank": start_vb,
                "end_vblank": end_vb,
                "matched_ability": False,
                "reserved_control": False,
                "observed_abilities": [],
            },
        )

    requested = int(entry["id"])
    casts = [(int(m.group(1)), int(m.group(2))) for m in _RE_CAST.finditer(log_text)]
    completed = [(int(m.group(1)), int(m.group(2))) for m in _RE_COMPLETED.finditer(log_text)]
    observed = [ab for ab, _ in casts]
    exact_casts = [(ab, vb) for ab, vb in casts if ab == requested]
    if not exact_casts:
        reserved = f"No animation for reserved slot {requested}" in log_text
        start_vb, end_vb = field_start + 1000, field_start + 1420
        return (
            start_vb,
            end_vb,
            {
                "cast_vblank": None,
                "completed_vblank": None,
                "start_vblank": start_vb,
                "end_vblank": end_vb,
                "matched_ability": False,
                "reserved_control": reserved,
                "observed_abilities": observed,
            },
        )

    cast_ab, cast_vb = exact_casts[0]
    done_matches = [vb for ab, vb in completed if ab == cast_ab and vb >= cast_vb]
    done_vb = done_matches[0] if done_matches else None
    start_vb = max(field_start + 30, cast_vb - LEAD_IN_VBLANKS)
    prev_done = [vb for ab, vb in completed if ab != cast_ab and vb <= cast_vb]
    if prev_done:
        start_vb = max(start_vb, prev_done[-1] - 34)
    tail = TRANSFORM_SETTLE_TAIL_VBLANKS if requested == 151 else SETTLE_TAIL_VBLANKS
    if done_vb is not None:
        raw_end = max(done_vb + tail, cast_vb + MIN_ARC_VBLANKS)
        end_vb = min(start_vb + MAX_CONFIRMED_ARC_VBLANKS, raw_end)
    else:
        end_vb = min(start_vb + MAX_ARC_VBLANKS, cast_vb + FALLBACK_ARC_VBLANKS)
    return (
        start_vb,
        end_vb,
        {
            "cast_vblank": cast_vb,
            "completed_vblank": done_vb,
            "start_vblank": start_vb,
            "end_vblank": end_vb,
            "matched_ability": True,
            "reserved_control": False,
            "observed_abilities": observed,
        },
    )


def _write_spell_setup(setup_path: Path, entry: dict) -> None:
    if entry["kind"] == "aura":
        setup_path.write_text(f"preview_aura = {entry['id']}\n", encoding="utf-8")
    else:
        setup_path.write_text(
            f"preview_ability = {entry['id']}\n"
            f'preview_caster = "{entry["caster"]}"\n'
            f"preview_encounter = {entry['encounter_id']}\n",
            encoding="utf-8",
        )


def _probe_spell_arc(
    args: argparse.Namespace, card: Path, seed_before: Path, entry: dict
) -> tuple[int, int, dict[str, object]]:
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "config").mkdir()
        saves = work / "saves"
        saves.mkdir()
        shutil.copy2(card, saves / "card1.mcr")
        setup_path = work / "setup.toml"
        _write_spell_setup(setup_path, entry)
        probe_end = FIELD_START + PROBE_CAP_VBLANKS
        route_path = work / "route.txt"
        route_path.write_text(f"wait vblanks {probe_end + 60}\n", encoding="utf-8")
        probe_log = work / "probe.log"
        run(
            [
                str(args.binary),
                "--disc",
                str(args.disc),
                "--fast-cd-load",
                "--unthrottled",
                "--headless",
                "--mute-audio",
                "--vanilla",
                "--save-dir",
                str(saves),
                "--load-snapshot",
                str(seed_before),
                "--sim-setup",
                str(setup_path),
                "--input",
                str(route_path),
                "--frames",
                str(probe_end),
                "--log-file",
                str(probe_log),
            ],
            work,
        )
        text = (
            probe_log.read_text(encoding="utf-8", errors="replace") if probe_log.is_file() else ""
        )
        return parse_spell_arc_window(text, entry=entry, field_start=FIELD_START)


def _render_spell_side(
    args: argparse.Namespace,
    card: Path,
    seed: Path,
    entry: dict,
    *,
    side: str,
    vanilla: bool,
    after_preset: str,
    start_vb: int,
    end_vb: int,
    step: int,
    size: str,
    out_dir: Path,
) -> dict:
    slug = entry["slug"]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "config").mkdir()
        saves = work / "saves"
        saves.mkdir()
        shutil.copy2(card, saves / "card1.mcr")
        setup_path = work / "setup.toml"
        _write_spell_setup(setup_path, entry)
        route_path = work / "route.txt"
        route_path.write_text(f"wait vblanks {end_vb + 60}\n", encoding="utf-8")
        audio_wav = work / "audio.wav"
        cmd = [
            str(args.binary),
            "--disc",
            str(args.disc),
            "--fast-cd-load",
            "--unthrottled",
            "--offscreen",
            "--mute-audio",
            "--audio-out",
            str(audio_wav),
            "--out",
            str(work),
            "--save-dir",
            str(saves),
            "--load-snapshot",
            str(seed),
            "--sim-setup",
            str(setup_path),
            "--input",
            str(route_path),
            "--frames",
            str(end_vb + 16),
            "--shot",
            f"{start_vb}..{end_vb}:{step}",
            "--shot-present",
            size,
        ]
        if vanilla:
            cmd.append("--vanilla")
        else:
            cmd.extend(["--preset", after_preset])
            if args.shader_dir:
                cmd.extend(["--shader-dir", str(args.shader_dir)])
        run(cmd, work)
        report = json.loads((work / "report.json").read_text(encoding="utf-8"))
        if report.get("status") != 0:
            raise ValueError(
                f"Spell capture {slug} ({side}) ended with status {report.get('status')}"
            )
        end_run_vb = int(report["vblanks"])
        shot_records = report.get("artifacts", {}).get("shots", [])
        audio_start = (
            int(shot_records[0]["audio_frame_start"])
            if shot_records and "audio_frame_start" in shot_records[0]
            else None
        )
        audio_end = (
            int(shot_records[-1]["audio_frame_end"])
            if shot_records and "audio_frame_end" in shot_records[-1]
            else None
        )
        mp4_rel = f"{side}/{slug}.mp4"
        webp_rel = f"{side}/{slug}.webp"
        has_audio, mp4_bytes = _encode_arc_media(
            work,
            audio_wav,
            out_dir / mp4_rel,
            out_dir / webp_rel,
            step=step,
            end_run_vb=end_run_vb,
            audio_frame_start=audio_start,
            audio_frame_end=audio_end,
        )
        return {
            "video": mp4_rel,
            "still": webp_rel,
            "hasAudio": has_audio,
            "bytes": mp4_bytes,
        }


def capture_all_spells(args: argparse.Namespace) -> dict:
    """Capture full-arc Before (--vanilla) + After H.264/AAC MP4s and lossless VP8L stills."""
    if not args.out or not args.disc:
        raise ValueError("--capture-spells requires both --disc <cue> and --out <dir>")
    ids = [int(tok.strip()) for tok in args.ids.split(",") if tok.strip()] if args.ids else None
    plan = build_spell_capture_plan(ids=ids, include_auras=args.include_auras)
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    after_preset = args.after_preset or "diorama"
    before_preset = getattr(args, "before_preset", "") or ""
    three_plane = bool(before_preset) and before_preset != "vanilla"
    size = f"{args.width}x{args.height}"
    fps = max(15, min(60, int(args.fps)))
    step = max(1, 60 // fps)

    from simulate import prepare_save_checkpoint

    with tempfile.TemporaryDirectory() as shared_tmp:
        shared = Path(shared_tmp)
        card, err = prepare_save_checkpoint(
            "h3-camp-save", 64000, args.binary, args.disc, shared, timeout_sec=600
        )
        if err or card is None:
            raise ValueError(err or "Failed to prepare camp save for spell capture")

        def make_seed(tag: str, mode_flags: list[str]) -> Path:
            seed_dir = shared / f"seed_{tag}"
            (seed_dir / "config").mkdir(parents=True)
            (seed_dir / "saves").mkdir(parents=True)
            shutil.copy2(card, seed_dir / "saves/card1.mcr")
            start_route = route.load(route.ROUTES_DIR / "h3-start.txt")
            seed_input = seed_dir / "input.txt"
            seed_input.write_text(start_route.flat + "\nwait vblanks 4000\n", encoding="utf-8")
            snap = seed_dir / "field.b3s"
            run(
                [
                    str(args.binary),
                    "--disc",
                    str(args.disc),
                    "--fast-cd-load",
                    "--unthrottled",
                    "--headless",
                    "--mute-audio",
                    *mode_flags,
                    "--save-dir",
                    str(seed_dir / "saves"),
                    "--input",
                    str(seed_input),
                    "--frames",
                    str(FIELD_START),
                    "--save-snapshot",
                    str(snap),
                ],
                seed_dir,
            )
            return snap

        if three_plane:
            planes = [
                ("vanilla", True, "vanilla"),
                ("before", False, before_preset),
                ("after", False, after_preset),
            ]
        else:
            planes = [
                ("before", True, "vanilla"),
                ("after", False, after_preset),
            ]
        seeds = {
            side: make_seed(side, ["--vanilla"] if is_van else ["--preset", preset])
            for side, is_van, preset in planes
        }
        probe_seed = seeds["vanilla"] if three_plane else seeds["before"]

        def run_one(entry: dict) -> dict:
            slug = entry["slug"]
            if entry.get("placeholder"):
                return {
                    "id": slug,
                    "kind": entry["kind"],
                    "ability_id": entry["id"],
                    "title": entry["name"],
                    "skipped": True,
                    "skip_reason": "reserved_placeholder",
                }
            start_vb, end_vb, timing = _probe_spell_arc(args, card, probe_seed, entry)
            if entry["kind"] == "aura" and not timing["matched_ability"]:
                raise ValueError(
                    f"Aura {entry['id']} ({entry['name']}) never logged Preview aura_applied "
                    f"within {PROBE_CAP_VBLANKS} VBlanks"
                )
            if entry["kind"] == "ability" and timing["reserved_control"]:
                return {
                    "id": slug,
                    "kind": entry["kind"],
                    "ability_id": entry["id"],
                    "title": entry["name"],
                    "skipped": True,
                    "skip_reason": "reserved_no_animation",
                }
            if entry["kind"] == "ability" and not timing["matched_ability"]:
                raise ValueError(
                    f"Spell {entry['id']} ({entry['name']}) did not cast within "
                    f"{PROBE_CAP_VBLANKS} VBlanks (observed casts: {timing['observed_abilities']})"
                )
            results = {
                side: _render_spell_side(
                    args,
                    card,
                    seeds[side],
                    entry,
                    side=side,
                    vanilla=is_van,
                    after_preset=preset,
                    start_vb=start_vb,
                    end_vb=end_vb,
                    step=step,
                    size=size,
                    out_dir=out_dir,
                )
                for side, is_van, preset in planes
            }
            record = {
                "id": slug,
                "kind": entry["kind"],
                "ability_id": entry["id"],
                "title": entry["name"],
                "caster": entry["caster"],
                "encounter_id": entry["encounter_id"],
                "area_id": entry["area_id"],
                "cast_vblank": timing["cast_vblank"],
                "completed_vblank": timing["completed_vblank"],
                "start_vblank": timing["start_vblank"],
                "end_vblank": timing["end_vblank"],
                "before": results["before"]["still"],
                "after": results["after"]["still"],
                "before_video": results["before"]["video"],
                "after_video": results["after"]["video"],
                "hasAudio": all(r["hasAudio"] for r in results.values()),
                "beforePreset": before_preset if three_plane else "vanilla",
                "afterPreset": after_preset,
                "width": args.width,
                "height": args.height,
            }
            if three_plane:
                record["vanilla"] = results["vanilla"]["still"]
                record["vanilla_video"] = results["vanilla"]["video"]
            return record

        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
            entries = list(pool.map(run_one, plan))

    manifest = {
        "schema": 1,
        "mode": "spells",
        "track": args.track or "spells-capture",
        "title": args.title or "Full-Arc Spell & Aura Capture",
        "width": args.width,
        "height": args.height,
        "presets": ["vanilla", before_preset, after_preset]
        if three_plane
        else ["vanilla", after_preset],
        "entries": entries,
    }
    pack_path = out_dir / "pack-input.json"
    pack_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return {"packInput": str(pack_path), "entries": len(entries), "mode": "spells"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    suffix = ".exe" if os.name == "nt" else ""
    parser.add_argument(
        "--binary", type=Path, default=ROOT / "build/linux-x64/bin" / ("bof3-enhanced" + suffix)
    )
    parser.add_argument(
        "--probe", type=Path, help="bof3-preview executable, by default beside the game"
    )
    parser.add_argument("--before", type=Path, help="Optional earlier game executable")
    parser.add_argument(
        "--preset-file",
        type=Path,
        action="append",
        default=[],
        help="Standalone or inline schema 1 TOML presets for both panes. Repeat for more files.",
    )
    parser.add_argument("--disc", type=Path, help="User-owned disc for scene replays")
    parser.add_argument("--mods-dir", type=Path, help="Trusted local packs for opt-in comparisons")
    parser.add_argument(
        "--batch-capture",
        action="store_true",
        help="Run parallel before/after sweeps and emit pack-input.json + PNG pairs",
    )
    parser.add_argument(
        "--capture-spells",
        action="store_true",
        help="Capture full-arc before/after MP4 + lossless VP8L stills driven by encounter_table.json",
    )
    parser.add_argument(
        "--ids",
        help="Select retail ability IDs separated by commas. Omit to capture all named abilities.",
    )
    parser.add_argument(
        "--include-auras",
        action="store_true",
        help="Also capture all 19 preview auras during --capture-spells",
    )
    parser.add_argument(
        "--before-preset",
        default="",
        help="Optional middle 'before' preset for 3-plane A/B/C capture (vanilla -> before -> after)",
    )
    parser.add_argument(
        "--after-preset",
        default="diorama",
        help="After preset for --capture-spells (default: diorama)",
    )
    parser.add_argument(
        "--fps",
        type=int,
        default=30,
        help="Video FPS for --capture-spells (default: 30)",
    )
    parser.add_argument("--out", type=Path, help="Output directory for --batch-capture")
    parser.add_argument(
        "--scenes",
        help="Comma-separated scenes for --batch-capture (default: all synthetic scenes)",
    )
    parser.add_argument(
        "--presets",
        help="Comma-separated synthetic presets for --batch-capture (default: vanilla,diorama)",
    )
    parser.add_argument(
        "--synthetic",
        action="store_true",
        help="Force disc-free synthetic showcase mode during --batch-capture even if --disc is set",
    )
    parser.add_argument("--width", type=int, default=1280, help="Capture width for --batch-capture")
    parser.add_argument(
        "--height", type=int, default=720, help="Capture height for --batch-capture"
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=min(4, os.cpu_count() or 1),
        help="Parallel worker count for --batch-capture",
    )
    parser.add_argument("--shader-dir", type=Path, help="Optional shader override directory")
    parser.add_argument("--track", help="Track ID written into pack-input.json")
    parser.add_argument("--title", help="Track title written into pack-input.json")
    parser.add_argument(
        "--bind",
        default=os.environ.get("PREVIEW_HOST", "127.0.0.1"),
        help="IPv4 address (PREVIEW_HOST). Use 0.0.0.0 only on trusted networks.",
    )
    parser.add_argument(
        "--port",
        type=int,
        default=os.environ.get("PREVIEW_PORT", "0"),
        help="Port (PREVIEW_PORT). Zero picks a free port.",
    )
    parser.add_argument(
        "--open", action="store_true", help="Open the dashboard in the default browser"
    )
    args = parser.parse_args()
    args.probe = args.probe or args.binary.with_name("bof3-preview" + suffix)
    for name in ("probe", "binary", "before", "disc", "mods_dir", "shader_dir"):
        path = getattr(args, name)
        if path:
            if (not path.exists() and (name != "binary" or args.disc)) or (
                name in {"mods_dir", "shader_dir"} and not path.is_dir()
            ):
                parser.error(
                    f"Cannot use {path}. Check the path and build the preview and game targets first."
                )
            setattr(args, name, path.resolve())
    if args.capture_spells:
        try:
            summary = capture_all_spells(args)
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
            parser.error(str(exc))
        print(json.dumps(summary))
        return
    if args.batch_capture:
        try:
            summary = batch_capture(args)
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
            parser.error(str(exc))
        print(json.dumps(summary))
        return
    if not 0 <= args.port <= 65535:
        parser.error("Invalid port")
    try:
        address = ipaddress.IPv4Address(args.bind)
        preview = Preview(args)
    except (OSError, ValueError, KeyError, IndexError) as exc:
        parser.error(str(exc))
    shared = not address.is_loopback
    token = secrets.token_urlsafe(24)
    try:
        server = ThreadingHTTPServer((str(address), args.port), handler(preview, token, shared))
    except OSError as exc:
        parser.error(str(exc))
    with server:
        urls = []
        suffix = "#key=" + token if shared else ""
        for ip in addresses(str(address)):
            url = "http://" + authority(ip, server.server_port) + "/" + suffix
            urls.append(url)
            print(f"Graphics preview at {url}", flush=True)
        if shared:
            print(
                "Keep these HTTP links private. Anyone with a link can run captures until you stop the server.",
                flush=True,
            )
        print("Press Ctrl+C to stop.", flush=True)
        if args.open:
            webbrowser.open(urls[0])
        with contextlib.suppress(KeyboardInterrupt):
            server.serve_forever()


if __name__ == "__main__":
    main()
