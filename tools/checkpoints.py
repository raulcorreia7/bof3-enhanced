"""Generate and verify local Enhanced checkpoints from recorded game routes."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
from collections.abc import Sequence
from dataclasses import dataclass
from itertools import takewhile
from pathlib import Path

import route
from reference import lockstep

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
    return {"version": version, "sha256": sha256(binary)}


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


def check_future(
    reference: Sequence[lockstep.DigestRow],
    resumed: Sequence[lockstep.DigestRow],
    tick: int,
    end: int,
) -> dict:
    expected = list(range(tick + 1, end + 1))
    if not expected or [row.vblank for row in reference] != list(range(1, end + 1)):
        raise ValueError("Uninterrupted run did not cover the expected VBlanks")
    prefix = list(takewhile(lambda row: row.vblank <= tick, resumed))
    future = resumed[len(prefix) :]
    if not prefix or prefix != list(reference[: len(prefix)]):
        raise ValueError("The fresh process diverged before restoring the checkpoint")
    if len(prefix) >= tick:
        raise ValueError("No jump to the saved checkpoint in the fresh process")
    if [row.vblank for row in future] != expected:
        raise ValueError(f"Fresh process did not cover every VBlank {tick + 1} to {end}")
    result = lockstep.compare_digests("checkpoint", reference[tick:], future, DOMAINS)
    if not result.passed:
        raise ValueError(lockstep.format_summary_table([result]))
    return {"first": expected[0], "last": end, "rows": len(future), "boot_prefix_rows": len(prefix)}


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


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list", help="List available checkpoints")
    for name, description in (
        ("generate", "Capture a checkpoint and verify it before publishing its manifest"),
        ("verify", "Replay an existing checkpoint in a fresh process"),
    ):
        command = commands.add_parser(name, help=description)
        command.add_argument("checkpoint", choices=CHECKPOINTS)
        command.add_argument("--binary", type=Path, required=True)
        command.add_argument("--disc", type=Path, required=True)
        command.add_argument(
            "--root", type=Path, required=True, help="Private directory outside the checkout"
        )
        command.add_argument(
            "--timeout", type=int, default=900, help="Per-process timeout in seconds"
        )
    args = parser.parse_args(argv)
    if args.command == "list":
        for name, spec in CHECKPOINTS.items():
            print(f"{name:13} {spec.mechanic} ({spec.image})")
        return 0

    args.binary, args.disc, args.root = (
        path.resolve() for path in (args.binary, args.disc, args.root)
    )
    directory = args.root / args.checkpoint
    spec = CHECKPOINTS[args.checkpoint]
    try:
        if args.root.is_relative_to(lockstep.REPO_ROOT):
            raise ValueError("Choose a private checkpoint directory outside the source checkout")
        if directory.is_symlink():
            raise ValueError("The checkpoint directory must not be a symbolic link")
        if args.command == "generate" and directory.exists():
            raise ValueError(f"Checkpoint already exists. Choose a new root or verify {directory}")
        args.root.mkdir(mode=0o700, parents=True, exist_ok=True)
        binary, disc = binary_identity(args.binary), disc_identity(args.disc)
        action = generate if args.command == "generate" else verify
        proof = action(args, directory, spec, binary, disc)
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
