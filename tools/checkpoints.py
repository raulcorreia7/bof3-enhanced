"""Generate and verify local Enhanced checkpoints from recorded game routes."""

from __future__ import annotations

import argparse
import functools
import hashlib
import json
import re
import struct
import subprocess
import tempfile
from collections.abc import Sequence
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from fnmatch import fnmatchcase
from html import escape
from itertools import takewhile
from pathlib import Path
from typing import NamedTuple

import route
from reference import lockstep
from simulate import prepare_save_checkpoint

SERIAL = "SLUS-00422"
ARTIFACTS = {
    "Breath of Fire III (USA).cue": (218, "046ea122a7720d758492ddc2545eb9e78d788461"),
    "Breath of Fire III (USA) (Track 1).bin": (
        442938048,
        "5745d9dde965ed0ec673ba071deb762355fa3e1a",
    ),
    "Breath of Fire III (USA) (Track 2).bin": (
        37396800,
        "d9f92af296360772e62caa4cb276de3fa74f5538",
    ),
}

DOMAINS = (*lockstep.DOMAINS, "display")
ARTIFACT_NAMES = ("checkpoint.b3s", "input.txt", "reference.tsv")
STAGE_ARTIFACTS = (*ARTIFACT_NAMES, "reference.png", "resumed.png")


# McNeil is a controllable field after Continue, before the next scripted movement.
FIELD_START = 3650
MAX_OFFSET = 240
STAGE_FUTURE = 80
TRAIN_ESCAPE = 25
DEV_ROOM = 190
WORKER_OPERATOR = 7
BULLY = 23
GAZER = 28
GAIST = 35
AMMONITE = 38
MANMO = 49
DRAGON_LORD = 52
MYRIA = 55
# Command checkpoint, first dialogue input and input duration, in VBlanks.
BATTLE_INTROS = {
    WORKER_OPERATOR: (5100, 0, 0),  # The crane approach runs without dialogue input.
    BULLY: (7100, 4050, 2050),
    GAZER: (5720, 4800, 240),
    GAIST: (7500, 4090, 1450),
    AMMONITE: (8620, 5500, 1700),
    MANMO: (7100, 4050, 1450),
    DRAGON_LORD: (8050, 3980, 2920),
    MYRIA: (8430, 3950, 3600),
}
# The train, mine cage and station lift leave their maps automatically.
# Each pair gives a clear frame and the safe range for manual scrubbing.
FIELD_WINDOWS = {TRAIN_ESCAPE: (4500, MAX_OFFSET), 31: (4060, 60), 186: (4300, 90)}
STAGE_FLAGS = ("--fast-cd-load", "--unthrottled", "--renderer", "vulkan")


class Stage(NamedTuple):
    key: str
    tick: int
    title: str
    code: int
    area: int

    @property
    def case(self):
        if self.room is not None:
            return f"room-{self.room:02d}"
        return f"area-{self.area:03d}" if self.key == "preview_area" else f"fight-{self.code:02d}"

    @property
    def room(self):
        return self.code if self.key == "preview_room" else None

    @property
    def artifacts(self):
        return (*STAGE_ARTIFACTS, "visit.png") if self.room is not None else STAGE_ARTIFACTS

    @property
    def encounter(self):
        return self.code if self.key == "preview_encounter" else -1

    @property
    def max_offset(self):
        return FIELD_WINDOWS[self.area][1] if self.area in FIELD_WINDOWS else MAX_OFFSET

    @property
    def future(self):
        # The menu guard starts a normal area transition on the first frame.
        return 300 if self.area == DEV_ROOM else STAGE_FUTURE

    @property
    def review_tick(self):
        # An unarmed menu entry must show the destination after the guard has run.
        return self.tick + (210 if self.area == DEV_ROOM else 18)

    def inputs(self, *, replay=False):
        # The scene scripts position the actors and load their battle sprites.
        intro = ""
        elapsed = 0
        if (timing := BATTLE_INTROS.get(self.encounter)) and timing[2]:
            _, start, duration = timing
            dialogue = f"press cross every 18 for {duration}\n"
            intro = f"wait vblanks {start}\n{dialogue}"
            elapsed = start + duration
            if self.encounter == GAIST:
                # The transformation dialogue starts after Ryu walks between the torches.
                approach = 105
                intro += f"hold down right for {approach}\n{dialogue}"
                elapsed += approach + duration
        if self.area == TRAIN_ESCAPE:
            # The first movement reveals the Whelp's cage behind the engine.
            intro = "wait vblanks 4090\nhold right for 8\n"
            elapsed = 4090 + 8
        elif self.encounter == AMMONITE:
            # Follow the escape prompts in short bursts without moving the command cursor.
            intro += "hold right for 15\nwait vblanks 12\n" * 28
            elapsed += 28 * (15 + 12)
        elif self.encounter == DRAGON_LORD:
            # Close formation with Ryu, Nina and Rei in the original order.
            intro += "wait vblanks 180\npress triangle every 20 for 120\n"
            elapsed += 180 + 120
        if not replay:
            return intro + "wait vblanks 120000\n"
        # Absolute inputs across both jumps exercise field movement and the battle menu.
        return (
            intro + f"wait vblanks {self.tick + 10 - elapsed}\nhold right for 8\n"
            "wait vblanks 14\nhold left for 8\nwait vblanks 66\n"
        )

    def write_setup(self, path: Path, *, check=False, resolve_battle=False):
        # A fresh process must exercise the area guard without opening a new doorway.
        key, code = self.key, self.code
        if check:
            key, code = (
                ("check_encounter", self.encounter)
                if self.encounter > 0
                else ("check_area", self.area)
            )
        lines = [f"{key} = {code}"]
        if resolve_battle and not check and self.encounter > 0:
            lines.append("resolve_battle = true")
        path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def check_capture(self, report, log):
        images = {item["image"] for item in report["images"]}
        queued = f"Preview area={self.area} encounter={self.encounter} queued=true"
        if queued not in log or not any(f"/area{self.area:03d}/" in s for s in images):
            raise ValueError(
                f"{self.title} did not load. Use a Debug build with simulation enabled."
            )
        if self.encounter > 0 and "emi/battle/battle/03" not in images:
            raise ValueError(f"{self.title} did not enter battle")
        return stage_assertion(self, log, loaded=True)


def stage_catalog():
    """Survey IDs come from the Dev Room area table and canonical encounter_table.json."""
    table = lockstep.REPO_ROOT / "src/games/bof3/dev/data_dev_room.inc"
    text = table.read_text(encoding="utf-8")
    areas = re.findall(r'^\s*"([^"]+)",\s*// (\d+)', text.split("};", 1)[0], re.MULTILINE)
    for i, (name, number) in enumerate(areas):
        if i != int(number):
            raise ValueError("Check the Dev Room area table")
        tick = FIELD_WINDOWS[i][0] if i in FIELD_WINDOWS else FIELD_START + 600
        yield f"area/{i}", Stage("preview_area", tick, f"{i:03d} · {name}", i, i)
    encounter_json = lockstep.REPO_ROOT / "third_party/bof3-decomp/exports/encounter_table.json"
    if not areas or not encounter_json.is_file():
        raise ValueError("Check the Dev Room area table and encounter_table.json")
    encounters = json.loads(encounter_json.read_text(encoding="utf-8")).get("encounters", [])
    if len(encounters) != 55:
        raise ValueError(f"Expected 55 canonical encounters, found {len(encounters)}")
    for i, enc in enumerate(encounters, start=1):
        code = int(enc["id"])
        area = int(enc["field_area"]["area_id"])
        name = str(enc["label"])
        if i != code or area >= len(areas):
            raise ValueError("Check encounter_table.json ordering and area IDs")
        title = f"{i:02d} · {name} ({areas[area][0]})"
        tick = BATTLE_INTROS[i][0] if i in BATTLE_INTROS else FIELD_START + 844
        yield f"fight/{i}", Stage("preview_encounter", tick, title, i, area)

    layout = table.with_name("dev_room_layout.cpp").read_text(encoding="utf-8")
    header = table.with_name("dev_room_layout.h").read_text(encoding="utf-8")
    ids = dict(re.findall(r"constexpr int (kRoom\w+) = (\d+);", header))
    rooms = layout.partition("kContentRoomsData =")[2].split("};", 1)[0]
    entries = re.findall(r'\{(kRoom\w+),\s*"[^"]+",\s*"([^"]+)"', rooms)
    if not ids or len(entries) != len(ids):
        raise ValueError("Check the Sanctuary room catalog")
    for number, (symbol, name) in enumerate(entries, start=1):
        if ids.get(symbol) != str(number):
            raise ValueError("Check the Sanctuary room IDs")
        yield (
            f"room/{number}",
            Stage("preview_room", FIELD_START + 600, f"{number:02d} · {name}", number, DEV_ROOM),
        )


def camp_card(binary, disc, work, timeout=900):
    """Build the US camp card in isolated storage shared by local survey cases."""
    path, error = prepare_save_checkpoint(
        "h3-camp-save", 64000, binary, disc, work, timeout_sec=timeout
    )
    if error or path is None:
        raise ValueError(
            error or "Could not prepare the Yraall Camp save. Check the US disc and build."
        )
    return path


def verify_artifacts(
    directory: Path, expected: dict[str, tuple[int, str]] = ARTIFACTS
) -> dict[str, str]:
    """Hash the cue and both complete tracks on every invocation."""
    observed: dict[str, str] = {}
    for name, (size, sha1) in expected.items():
        path = directory / name
        if not path.is_file() or path.stat().st_size != size:
            raise ValueError(f"Missing or wrong-sized retail artifact: {name}")
        with path.open("rb") as stream:
            actual = hashlib.file_digest(stream, "sha1").hexdigest()
        if actual != sha1:
            raise ValueError(f"Non-matching retail artifact: {name}")
        observed[name] = actual
    return observed


@dataclass(frozen=True)
class Checkpoint:
    mechanic: str
    route: str
    image: str
    offset: int
    scout_limit: int
    future: int


CHECKPOINTS = {
    "title": Checkpoint(
        "Open the title menu", "dauna-exit-faithful", "emi/etc/game/01", 217, 2400, 400
    ),
    "dauna-mine": Checkpoint(
        "Advance the Dauna Mine scene",
        "dauna-exit-faithful",
        "emi/world00/area024/14",
        394,
        6000,
        600,
    ),
    "dauna-boss": Checkpoint(
        "Advance the first Dauna boss encounter",
        "dauna-exit",
        "emi/boss/boss001/13",
        55,
        16000,
        480,
    ),
    "mcneil-shop": Checkpoint(
        "Navigate Buy and Sell at the McNeil item shop",
        "mcneil-shop",
        "emi/etc/shop/00",
        80,
        70000,
        700,
    ),
}


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def binary_identity(binary: Path) -> dict:
    version = subprocess.check_output([binary, "--version"], text=True, timeout=15).strip()
    if not version.startswith("bof3-enhanced "):
        raise ValueError(f"Expected an Enhanced executable, got {version!r}")
    identity = {"version": version, "sha256": sha256(binary)}
    for name in ("game.so", "game.dylib", "game.dll"):
        module = binary.with_name(name)
        if module.is_file():
            identity["module"] = sha256(module)
            break
    return identity


def disc_identity(disc: Path) -> dict:
    if disc.suffix.lower() != ".cue" or disc.name not in ARTIFACTS:
        raise ValueError(f"Use the original {SERIAL} CUE and its two tracks")
    return {"serial": SERIAL, "sha1": verify_artifacts(disc.parent)}


def snapshot_vblank(path: Path) -> int:
    # console/snapshot.h: the fixed header stores the VBlank count at offset 16.
    with path.open("rb") as stream:
        header = stream.read(32)
    if len(header) != 32 or header[:8] != b"BOF3SNAP":
        raise ValueError(f"Invalid snapshot header in {path}")
    version, tick = struct.unpack_from("<I4xQ", header, 8)
    if version != 1:
        raise ValueError(f"Unsupported snapshot version {version} in {path}")
    return tick


def write_json(path: Path, data: dict) -> None:
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def image_vblank(report: Path, image: str) -> int:
    entries = json.loads(report.read_text(encoding="utf-8"))["images"]
    for entry in entries:
        if entry["image"] == image:
            return entry["vblank"]
    raise ValueError(f"Route did not install {image}. See {report}")


def reference_window(reference, tick, end, seed):
    # A staged reference jumps once from cold boot to a verified field, then
    # must cover the entire approach to the checkpoint and every future tick.
    boot = sum(1 for _ in takewhile(lambda row: row.vblank <= seed, reference))
    if seed and not 0 < boot < seed <= tick:
        raise ValueError("The reference did not restore the expected field seed")
    timeline = [*range(1, boot + 1), *range(seed + 1, end + 1)]
    if tick >= end or [row.vblank for row in reference] != timeline:
        raise ValueError("Uninterrupted run did not cover the expected VBlanks")
    return {"first": tick + 1, "last": end, "rows": end - tick, "boot_prefix_rows": boot}


def check_future(
    reference: Sequence[lockstep.DigestRow],
    resumed: Sequence[lockstep.DigestRow],
    tick: int,
    end: int,
    *,
    seed: int = 0,
) -> dict:
    window = reference_window(reference, tick, end, seed)
    expected = list(range(tick + 1, end + 1))
    prefix = list(takewhile(lambda row: row.vblank <= tick, resumed))
    future = resumed[len(prefix) :]
    if (
        not prefix
        or (seed and len(prefix) != window["boot_prefix_rows"])
        or prefix != list(reference[: len(prefix)])
    ):
        raise ValueError("The fresh process diverged before restoring the checkpoint")
    if len(prefix) >= tick:
        raise ValueError("No jump to the saved checkpoint in the fresh process")
    if [row.vblank for row in future] != expected:
        raise ValueError(f"Fresh process did not cover every VBlank {tick + 1} to {end}")
    result = lockstep.compare_digests("checkpoint", reference[-len(expected) :], future, DOMAINS)
    if not result.passed:
        raise ValueError(lockstep.format_summary_table([result]))
    return window | {"boot_prefix_rows": len(prefix)}


def verify_run(args, directory: Path, manifest: dict) -> dict:
    verification_dir = Path(tempfile.mkdtemp(prefix="verify-", dir=directory))
    end = manifest["verified_through"]
    tick = manifest["checkpoint_vblank"]
    reference = lockstep.parse_digest_log(directory / "reference.tsv")
    resumed = lockstep.run_port_digest(
        args.binary,
        args.disc,
        end,
        verification_dir / "resumed.tsv",
        input_script=directory / "input.txt",
        load_snapshot=directory / "checkpoint.b3s",
        extra_args=manifest["route"]["flags"],
        frame=(tick + 18, directory / "resumed.png") if args.command == "generate" else None,
        run_log=verification_dir / "run.log",
        timeout_sec=args.timeout,
    )
    proof = check_future(reference, resumed, tick, end)
    proof["evidence"] = str(verification_dir.relative_to(directory))
    write_json(verification_dir / "verification.json", proof)
    return proof


def generate(args, directory: Path, spec: Checkpoint, binary: dict, disc: dict) -> dict:
    directory.mkdir(mode=0o700, parents=True)
    source = route.load(route.ROUTES_DIR / f"{spec.route}.txt")
    flags = list(dict.fromkeys(route.REQUIRES[require] for require in source.requires))
    flat = directory / "route.txt"
    flat.write_text(source.flat, encoding="utf-8")

    scout = directory / "scout.json"
    lockstep.run_port_digest(
        args.binary,
        args.disc,
        spec.scout_limit,
        None,
        input_script=flat,
        report=scout,
        run_log=directory / "scout.log",
        extra_args=(*flags, "--until", f"image:{spec.image}"),
        timeout_sec=args.timeout,
    )
    anchor = image_vblank(scout, spec.image)
    requested = anchor + spec.offset
    snapshot = directory / "checkpoint.b3s"
    lockstep.run_port_digest(
        args.binary,
        args.disc,
        requested,
        None,
        input_script=flat,
        save_snapshot=snapshot,
        run_log=directory / "capture.log",
        extra_args=flags,
        timeout_sec=args.timeout,
    )
    tick = snapshot_vblank(snapshot)
    if tick != requested:
        raise ValueError(
            f"Snapshot moved from the intended mechanic at VBlank {requested} to {tick}"
        )
    end = tick + spec.future

    report = directory / "reference.json"
    recording = directory / "input.txt"
    lockstep.run_port_digest(
        args.binary,
        args.disc,
        end,
        directory / "reference.tsv",
        input_script=flat,
        record_input=recording,
        frame=(tick + 18, directory / "reference.png"),
        report=report,
        run_log=directory / "reference.log",
        extra_args=flags,
        timeout_sec=args.timeout,
    )
    if image_vblank(report, spec.image) != anchor:
        raise ValueError("The image anchor moved between the scout and the uninterrupted run")
    exercised = [
        {"buttons": list(buttons), "start": start, "duration": length}
        for buttons, start, length in route.parse_recording(recording.read_text(encoding="utf-8"))
        if start <= end and start + length > tick + 1
    ]
    if not exercised:
        raise ValueError("The verified window contains no recorded gameplay input")

    manifest = {
        "schema": 1,
        "id": args.checkpoint,
        "mechanic": spec.mechanic,
        "binary": binary,
        "disc": disc,
        "route": {"name": spec.route, "image": spec.image, "anchor": anchor, "flags": flags},
        "requested_vblank": requested,
        "checkpoint_vblank": tick,
        "verified_through": end,
        "domains": list(DOMAINS),
        "input_spans": exercised,
        "artifacts": {name: sha256(directory / name) for name in ARTIFACT_NAMES},
    }
    manifest["verification"] = verify_run(args, directory, manifest)
    write_json(directory / "manifest.json", manifest)
    return manifest["verification"]


def verify(args, directory: Path, spec: Checkpoint, binary: dict, disc: dict) -> dict:
    manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
    if manifest["schema"] != 1 or manifest["id"] != args.checkpoint:
        raise ValueError("Incompatible checkpoint manifest")
    if manifest["binary"] != binary or manifest["disc"] != disc:
        raise ValueError("Use the same Enhanced binary and disc that generated the checkpoint")
    source = route.load(route.ROUTES_DIR / f"{spec.route}.txt")
    flags = list(dict.fromkeys(route.REQUIRES[require] for require in source.requires))
    if manifest["route"]["flags"] != flags or manifest["domains"] != list(DOMAINS):
        raise ValueError("Checkpoint flags or digest domains differ from the current specification")
    for name in ARTIFACT_NAMES:
        if sha256(directory / name) != manifest["artifacts"][name]:
            raise ValueError(f"Checkpoint artifact changed: {name}")
    tick = snapshot_vblank(directory / "checkpoint.b3s")
    if (
        manifest["route"]["name"] != spec.route
        or manifest["route"]["image"] != spec.image
        or manifest["route"]["anchor"] + spec.offset != tick
        or manifest["requested_vblank"] != tick
        or manifest["checkpoint_vblank"] != tick
        or manifest["verified_through"] != tick + spec.future
    ):
        raise ValueError("Checkpoint VBlank range differs from the snapshot or scenario")
    return verify_run(args, directory, manifest)


def stage_seed(args, work):
    card = camp_card(args.binary, args.disc, work, args.timeout)
    path = work / "field.b3s"
    script = work / "field.txt"
    script.write_text(route.load(route.ROUTES_DIR / "h3-story.txt").flat, encoding="utf-8")
    lockstep.run_port_digest(
        args.binary,
        args.disc,
        FIELD_START,
        None,
        mcr=card,
        input_script=script,
        save_snapshot=path,
        run_log=work / "field.log",
        extra_args=STAGE_FLAGS,
        timeout_sec=args.timeout,
    )
    if snapshot_vblank(path) != FIELD_START:
        raise ValueError("The camp route did not reach the controllable field at the expected tick")
    return path


def stage_assertion(stage, log, *, loaded=False):
    """The game checks the active save records independently of the requested destination."""
    event = "Loaded" if loaded else "Checked"
    match = re.search(
        rf"{event} stage area=(\d+) encounter=(-?\d+) chapter=(\d+) party=(\d+,\d+,\d+) "
        r"level=(\d+) genes=(\d+) enemies=(\d+)/(\d+) mode=(\d+) valid=true ids=([\d,]*)",
        log,
    )
    if not match or (int(match[1]), int(match[2])) != (stage.area, stage.encounter):
        raise ValueError(f"{stage.title} did not confirm the requested save state")
    if (
        loaded
        and stage.room is not None
        and not re.search(rf"\bLoaded room id={stage.room}\b", log)
    ):
        raise ValueError(f"{stage.title} did not confirm the requested room")
    slots = [int(value) for value in match[4].split(",")]
    party = [value for value in slots if value != 255]
    if not party or len(set(party)) != len(party) or slots[: len(party)] != party:
        raise ValueError(f"{stage.title} did not confirm a complete party")
    enemies = [int(value) for value in match[10].split(",") if value]
    if not len(enemies) == int(match[7]) == int(match[8]) or bool(enemies) != (stage.encounter > 0):
        raise ValueError(f"{stage.title} did not confirm its enemy formation")
    return {
        "chapter": int(match[3]),
        "party": party,
        "level": int(match[5]),
        "genes": int(match[6]),
        "enemy_types": enemies,
        "mode": int(match[9]),
    }


def stage_run(args, stage, work, name, snapshot, script, *, restore=False, capture=False):
    """Staging and verification always run in separate processes, even for one case."""
    setup, log, report = (work / f"{name}.{ext}" for ext in ("toml", "log", "json"))
    stage.write_setup(setup, check=restore, resolve_battle=getattr(args, "resolve_battle", False))
    frame = None
    if capture and stage.room is not None:
        frame = (stage.tick - 1, work / "visit.png")
    elif not capture and not args.verify_only:
        frame = (stage.review_tick, work / f"{name}.png")
    rows = lockstep.run_port_digest(
        args.binary,
        args.disc,
        stage.tick + (0 if capture else stage.future),
        None if capture else work / f"{name}.tsv",
        input_script=script,
        load_snapshot=snapshot,
        save_snapshot=work / "checkpoint.b3s" if capture else None,
        report=report,
        run_log=log,
        extra_args=(*STAGE_FLAGS, "--sim-setup", str(setup)),
        frame=frame,
        timeout_sec=args.timeout,
    )
    message = log.read_text(encoding="utf-8", errors="replace")
    result = json.loads(report.read_text(encoding="utf-8"))
    if restore:
        state = stage_assertion(stage, message)
        if stage.area == DEV_ROOM:
            blocked = f"Blocked non-menu entry into Dev Room area {DEV_ROOM}; redirecting to area 7"
            if blocked not in message or not any(
                "/area007/" in image["image"] and image["vblank"] > stage.tick
                for image in result["images"]
            ):
                raise ValueError("An unarmed Dev Room restore must return to the last field")
    else:
        state = stage.check_capture(result, message)
    return rows, state


def recorded_stage(directory, stage, expected, reuse):
    """Reuse requires a complete review pair. Fresh verification can replay older records."""
    names = stage.artifacts if reuse or stage.room is not None else ARTIFACT_NAMES
    for name in (*names, "manifest.json"):
        path = directory / name
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Missing or linked checkpoint artifact: {name}")
    manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
    if not isinstance(manifest, dict) or any(manifest.get(k) != v for k, v in expected.items()):
        raise ValueError("Stage, executable, game module, disc, route or proof window has changed")
    for name in names:
        if sha256(directory / name) != manifest["artifacts"][name]:
            raise ValueError(f"Checkpoint artifact changed: {name}")
    if (directory / "input.txt").read_text(encoding="utf-8") != stage.inputs(replay=True):
        raise ValueError("The stage input script has changed")
    return manifest


def verified_state(stage, manifest, reference):
    """Reuse requires a full uninterrupted reference or a complete menu-guard window."""
    seed = stage.tick if stage.area == DEV_ROOM else FIELD_START
    if manifest["verification"] != reference_window(
        reference, stage.tick, stage.tick + stage.future, seed
    ):
        raise ValueError("The saved proof does not cover the reference window")
    fields = {"chapter", "party", "level", "genes", "enemy_types", "mode"}
    if not isinstance(manifest["state"], dict) or not fields <= manifest["state"].keys():
        raise ValueError("The recorded stage state is incomplete")
    return manifest["state"]


def stage_case(args, stage, seed, identity, work, *, reuse=False):
    target = args.root / stage.case
    saved = args.verify_only or reuse
    directory = target if saved else work
    if directory.is_symlink():
        raise ValueError("Refusing to use a symlink as the checkpoint directory")
    snapshot, script, path = (
        directory / name for name in ("checkpoint.b3s", "input.txt", "manifest.json")
    )
    end = stage.tick + stage.future
    # Area 190 is a menu-only room. An unarmed resume intentionally redirects.
    # Compare that transition with a second unarmed load, never with an open menu.
    guard = stage.area == DEV_ROOM
    expected = {
        "schema": 1,
        "id": stage.case,
        "mechanic": stage.title,
        **identity,
        "checkpoint_vblank": stage.tick,
        "verified_through": end,
        "domains": list(DOMAINS),
        "comparison": "menu guard" if guard else "uninterrupted",
        "flags": list(STAGE_FLAGS),
    }
    if stage.room is not None:
        expected.update(room_id=stage.room, visit_vblank=stage.tick - 1)
    if not args.verify_only:
        expected["review_vblank"] = stage.review_tick
    if saved:
        manifest = recorded_stage(directory, stage, expected, reuse)
    else:
        script.write_text(stage.inputs(replay=True), encoding="utf-8")
        _, captured = stage_run(args, stage, directory, "capture", seed, script, capture=True)
    if snapshot_vblank(snapshot) != stage.tick:
        raise ValueError("Capture shifted outside the intended mechanic")
    if saved:
        reference = lockstep.parse_digest_log(directory / "reference.tsv")
        if reuse:
            return verified_state(stage, manifest, reference)
    else:
        reference, baseline = stage_run(
            args, stage, directory, "reference", snapshot if guard else seed, script, restore=guard
        )
    replay, state = stage_run(args, stage, work, "resumed", snapshot, script, restore=True)
    proof = check_future(
        reference, replay, stage.tick, end, seed=stage.tick if guard else FIELD_START
    )
    if args.verify_only:
        if manifest["state"] != state:
            raise ValueError("Restored chapter, party, unlocks or encounter has changed")
    else:
        # The lift and the tidal caves can open a message between the first
        # valid field frame and the snapshot. Their progression must be identical.
        for key in ("chapter", "party", "level", "genes", "enemy_types"):
            if not captured[key] == baseline[key] == state[key]:
                raise ValueError(f"{stage.title} changed {key} between capture and restore")
        write_json(
            path,
            expected
            | {
                "state": state,
                "artifacts": {name: sha256(directory / name) for name in stage.artifacts},
                "verification": proof,
            },
        )
        # Save only the replay contract. Per-process logs and temporary configs
        # belong to this invocation and never accumulate across verification runs.
        artifacts = work / "verified"
        artifacts.mkdir(mode=0o700)
        for name in (*stage.artifacts, path.name):
            (work / name).rename(artifacts / name)
        if target.exists() or target.is_symlink():
            raise ValueError(f"Refusing to overwrite {target}")
        artifacts.rename(target)
    return state


@functools.cache
def enemy_names():
    path = lockstep.REPO_ROOT / "third_party/bof3-decomp/include/game/enemy.h"
    return (
        {
            int(value, 16): "Dragon Lord" if key == "D_LORD" else key.replace("_", " ").title()
            for key, value in re.findall(
                r"\bENEMY_ID_([A-Z_0-9]+)\s*=\s*(?:ENEMY_ID\(\w+,\s*)?(0x[\dA-Fa-f]+)",
                path.read_text(encoding="utf-8"),
            )
        }
        if path.is_file()
        else {}
    )


def stage_caption(state, effects=None):
    """Display the active roster, including variant fights in the same room."""
    names = (
        "Young Ryu",
        "Young Nina",
        "Garr",
        "Teepo",
        "Rei",
        "Momo",
        "Peco",
        "Ryu",
        "Nina",
        "Ryu",
        "Whelp",
    )
    party = [names[i] if 0 <= i < len(names) else f"Guest {i}" for i in state["party"]]
    parts = [", ".join(party)]
    if 0 in state["party"] or 7 in state["party"]:
        parts.append(f"Ryu Lv. {state['level']}")
    if state["enemy_types"]:
        foes = [enemy_names().get(i, f"Enemy {i}") for i in state["enemy_types"]]
        parts.append("Facing " + ", ".join(foes))
    if effects is None:
        count = int(state["genes"]).bit_count()
        genes = f"{count} genes" if count > 1 else ("1 gene" if count else "No genes")
        return " · ".join([*parts, genes])
    genes = [
        effect["name"]
        for effect in effects
        if effect["event"][0] == "gene" and state["genes"] & (1 << effect["event"][1])
    ]
    parts.append("Genes " + ", ".join(genes) if genes else "No genes")
    return " · ".join(parts)


INDEX_MARK = "<!doctype html><!-- BOF3 checkpoint review -->"
REVIEW_HEAD = """<html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Checkpoint review | BOF3 Enhanced</title><link rel="icon" href="data:,">
<style>
:root{color-scheme:dark;font:15px/1.5 system-ui;background:#0e141b;color:#ebf1f5}
body{max-width:1450px;margin:auto;padding:2vw}h1,h2,p{margin:0 0 .4rem}
h2{font-size:1.04rem}a,output{color:#77dfcb}small{color:#eab879;font-weight:650}
p{color:#becdd7}strong{color:#ffb5a2}input{font:inherit;padding:.45rem;min-width:0}
header{position:sticky;top:0;background:#0e141bf5;padding:.75rem 0;z-index:1}
main{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,332px),1fr));gap:1rem}
article{background:#151e27;border:1px solid #2b3945;border-radius:.7rem;overflow:hidden;padding:1rem}
figure{margin:.65rem 0 0;position:relative;background:#05080c}img{width:100%;aspect-ratio:auto 4/3;display:block;image-rendering:pixelated}
img+img{position:absolute;inset:0;clip-path:inset(0 0 0 var(--split,50%))}
figure:after{content:"";position:absolute;inset:0 auto 0 var(--split,50%);border-right:1px solid white}
input[type=range]{width:100%;margin:0;padding:0;accent-color:#eab879}
nav{display:flex;justify-content:space-between;gap:.5rem}nav,small{font-size:.87rem}article{overflow-wrap:anywhere;scroll-margin-top:5rem}article:target{border-color:#eab879}input[type=search]{max-width:70%}
</style><body><small>BOF3 ENHANCED / LOCAL REPLAY</small><h1>Checkpoint review</h1>
<p>Drag to compare the same frame. Open either image for full size.
The replay checks game state. Check the artwork by eye.</p>
<header><input type="search" placeholder="Find a case, place or party" aria-label="Find a checkpoint">
<output aria-live="polite"></output></header><main>"""
REVIEW_END = """</main><script>
const search = document.querySelector('[type=search]'), cards = [...document.querySelectorAll('article')];
function filter() {
  const words = search.value.toLowerCase().split(/\\s+/);
  for (const card of cards) card.hidden = !words.every(w => card.textContent.toLowerCase().includes(w));
  document.querySelector('output').value = cards.filter(c => !c.hidden).length + ' of ' + cards.length;
}
search.addEventListener('input', filter); filter();
for (const el of document.querySelectorAll('[type=range]')) {
  el.oninput = () => el.parentNode.style.setProperty('--split', el.value + '%');
  el.oninput();
}
</script></body></html>"""


def review_card(case, title, data, images):
    """Distinguish verified state, unverified appearance and the two menu guard runs."""
    label = f"<small>{escape(case)}</small><h2>{escape(title)}</h2>"
    if not data:
        return label + "<strong>Failed. No verified replay.</strong>"
    tick = data["checkpoint_vblank"]
    guard = data.get("comparison") == "menu guard"
    note = "Menu guard returns to area 007" if guard else "Direct run and reload"
    content = f"{label}<p>{note} · {int(data['verified_through']) - int(tick)} matching frames</p>"
    if state := data.get("state"):
        content += f"<p>Chapter {int(state['chapter'])} · {escape(stage_caption(state))}</p>"
    if images:
        if "room_id" in data:
            content += f"""<a href="{case}/visit.png"><img loading="lazy"
src="{case}/visit.png" alt="Visit {escape(title)}"></a>
<details><summary>Compare the two guarded returns</summary>"""
        left, right = ("Guard A", "Guard B") if guard else ("Direct", "Restored")
        content += f"""<figure><img loading="lazy" src="{case}/reference.png" alt="{left}">
<img loading="lazy" src="{case}/resumed.png" alt="{right}"></figure>
<input type="range" min="0" max="100" value="50" aria-label="Compare {case}">
<nav><a href="{case}/reference.png">{left}</a><a href="{case}/manifest.json">Record</a>
<a href="{case}/resumed.png">{right}</a></nav>"""
        if "room_id" in data:
            content += "</details>"
    else:
        content += "<strong>Frames unavailable</strong>"
    return content


def write_review(root, failed):
    """One local page indexes all recorded cases under a private checkpoint root."""
    target = root / "index.html"
    if target.is_symlink() or (
        target.exists() and not target.read_text(encoding="utf-8").startswith(INDEX_MARK)
    ):
        raise ValueError(f"Refusing to overwrite an unrelated page at {target}")
    cases = {key: spec.mechanic for key, spec in CHECKPOINTS.items()}
    cases.update({s.case: s.title for s in selected_stages([])})
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        draft = Path(tmp) / "index.html"
        with draft.open("w", encoding="utf-8") as out:
            out.write(INDEX_MARK + REVIEW_HEAD)
            for case, title in cases.items():
                folder = root / case
                record = folder / "manifest.json"
                if (
                    folder.is_symlink()
                    or record.is_symlink()
                    or (not record.is_file() and case not in failed)
                ):
                    continue
                data = None if case in failed else json.loads(record.read_text(encoding="utf-8"))
                frames = [folder / "reference.png", folder / "resumed.png"]
                if data and "room_id" in data:
                    frames.append(folder / "visit.png")
                images = all(not path.is_symlink() and path.is_file() for path in frames)
                out.write(
                    f'<article id="{escape(case)}">'
                    + review_card(case, title, data, images)
                    + "</article>"
                )
            out.write(REVIEW_END)
        draft.replace(target)


def selected_stages(patterns):
    stages = [stage for _, stage in stage_catalog()]
    for pattern in patterns:
        if not any(fnmatchcase(stage.case, pattern) for stage in stages):
            raise ValueError(f"No stage matches {pattern}")
    return [s for s in stages if not patterns or any(fnmatchcase(s.case, p) for p in patterns)]


@functools.cache
def seed_routes():
    """Expanded commands and switches identify the common camp and field inputs."""
    digests = {}
    for name in ("h3-camp-save.txt", "h3-story.txt"):
        source = route.load(route.ROUTES_DIR / name)
        flags = [route.REQUIRES[key] for key in source.requires]
        digests[name] = hashlib.sha256(json.dumps([source.flat, flags]).encode()).hexdigest()
    return digests


def review_build(binary, disc):
    """Cases selected on separate runs share a private folder for matching inputs."""
    catalog = [(s, s.future, s.review_tick, s.inputs(replay=True)) for s in selected_stages([])]
    signature = [binary, disc, STAGE_FLAGS, seed_routes(), catalog]
    return hashlib.sha256(json.dumps(signature, sort_keys=True).encode()).hexdigest()[:16]


def run_stages(args, binary, disc):
    stages = selected_stages(args.case)
    existing = {
        s.case for s in stages if (args.root / s.case).exists() or (args.root / s.case).is_symlink()
    }
    if existing and not (args.verify_only or args.resume):
        raise ValueError("Checkpoint exists. Use --resume, --verify-only or a new private root.")
    if args.jobs < 1:
        raise ValueError("Use at least one worker")
    print(f"TAP version 13\n1..{len(stages)}", flush=True)
    with tempfile.TemporaryDirectory(dir=None if args.verify_only else args.root) as tmp:
        identity = {"binary": binary, "disc": disc}
        seed = None
        if not args.verify_only:
            identity["seed_routes"] = seed_routes()
            if len(existing) < len(stages):
                seed = stage_seed(args, Path(tmp))

        def test(stage):
            try:
                work = Path(tmp) / stage.case
                reuse = args.resume and stage.case in existing
                if not reuse:
                    work.mkdir(mode=0o700)
                state = stage_case(args, stage, seed, identity, work, reuse=reuse)
                label = "SKIP reused saved proof without replay. " if reuse else ""
                return (
                    True,
                    f"{label}chapter {state['chapter']}, party {state['party']}, enemies {state['enemy_types']}",
                )
            except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
                return False, " ".join(str(error).splitlines())

        failures = set()
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for i, (stage, (ok, message)) in enumerate(
                zip(stages, pool.map(test, stages), strict=True), start=1
            ):
                if not ok:
                    failures.add(stage.case)
                status = "ok" if ok else "not ok"
                print(
                    f"{status} {i} - {stage.case} {stage.title.split(' · ', 1)[-1]} # {message}",
                    flush=True,
                )
    if not args.verify_only:
        write_review(args.root, failures)
        print(f"# Review {(args.root / 'index.html').as_uri()}")
    return int(bool(failures))


def prepare_directory(args, directory):
    if directory.is_symlink():
        raise ValueError("The checkpoint directory must not be a symbolic link")
    if args.command == "generate" and directory.exists():
        raise ValueError(f"Checkpoint already exists. Choose a new root or verify {directory}")
    if not (args.command == "verify" or getattr(args, "verify_only", False)):
        args.root.mkdir(mode=0o700, parents=True, exist_ok=True)
    elif not directory.is_dir():
        raise ValueError("No matching review to verify")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    listing = commands.add_parser("list", help="List available checkpoints")
    listing.add_argument(
        "--stages", action="store_true", help="List independent field, fight and Dev Room cases"
    )
    for name, description in (
        ("generate", "Capture a checkpoint and verify it before publishing its manifest"),
        ("verify", "Replay an existing checkpoint in a fresh process"),
        ("stages", "Generate or recheck independent field, fight and Dev Room snapshots"),
    ):
        command = commands.add_parser(name, help=description)
        if name == "stages":
            command.add_argument(
                "--case",
                nargs="+",
                action="extend",
                default=[],
                help="Case IDs or quoted globs, default all",
            )
            command.add_argument("--jobs", type=int, default=1, help="Number of simultaneous games")
            command.add_argument(
                "--resolve-battle",
                action="store_true",
                help="Drive fight-* stages past the command menu through battle resolution",
            )
            mode = command.add_mutually_exclusive_group()
            mode.add_argument(
                "--verify-only", action="store_true", help="Replay every selected case"
            )
            mode.add_argument(
                "--resume",
                action="store_true",
                help="Generate missing cases and reuse intact local proofs without replay",
            )
        else:
            command.add_argument("checkpoint", choices=CHECKPOINTS)
        command.add_argument("--binary", type=Path, required=True)
        command.add_argument("--disc", type=Path, required=True)
        destination = command.add_mutually_exclusive_group(required=True)
        destination.add_argument("--root", type=Path, help="Private directory outside the checkout")
        if name == "stages":
            destination.add_argument(
                "--library",
                type=Path,
                help="Private parent folder with a separate review per build",
            )
        command.add_argument(
            "--timeout", type=int, default=900, help="Per-process timeout in seconds"
        )
    args = parser.parse_args(argv)
    if args.command == "list":
        if args.stages:
            for stage in selected_stages([]):
                print(f"{stage.case}  {stage.title}")
            return 0
        for name, spec in CHECKPOINTS.items():
            print(f"{name:13} {spec.mechanic} ({spec.image})")
        return 0

    args.binary, args.disc = args.binary.resolve(), args.disc.resolve()
    library = getattr(args, "library", None)
    root = args.root or library
    directory = root
    try:
        if root.is_symlink() or root.resolve().is_relative_to(lockstep.REPO_ROOT):
            raise ValueError("Choose an unlinked private directory outside the source checkout")
        binary, disc = binary_identity(args.binary), disc_identity(args.disc)
        args.root = root.resolve()
        if library:
            args.root /= review_build(binary, disc)
        directory = args.root if args.command == "stages" else args.root / args.checkpoint
        prepare_directory(args, directory)
        if args.command == "stages":
            return run_stages(args, binary, disc)
        spec = CHECKPOINTS[args.checkpoint]
        action = generate if args.command == "generate" else verify
        proof = action(args, directory, spec, binary, disc)
        if args.command == "generate":
            write_review(args.root, set())
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\nCheckpoint evidence directory: {directory}\n")
    print(
        f"{args.checkpoint}: {proof['rows']} matching VBlanks ({proof['first']} to {proof['last']})"
    )
    print(f"Manifest: {directory / 'manifest.json'}")
    print(f"Evidence: {directory / proof['evidence']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
