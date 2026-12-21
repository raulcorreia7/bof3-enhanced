#!/usr/bin/env python3
"""Run decomp generators, reusing output while their decomp inputs are unchanged.

Usage: decomp_python.py --cache DIR SCRIPT [ARGS...]

Caches `native.py emit`, `emit_images.py` and `emit_units.py` output by decomp checkout state and
relevant inputs, copying it into the requested output path on a cache miss. `native.py emit`
additionally keys on the emitted image headers. Every other command runs unchanged.
"""

from __future__ import annotations

import contextlib
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from pathlib import Path
from typing import Any

KEEP = 4
STAMP = ".emit-key"
SOURCES = "sources.tsv"
REQUIRED_OUTPUTS = (SOURCES, "slots.c", "native_slots.h")


@contextlib.contextmanager
def cache_lock(cache: Path) -> Iterator[None]:
    cache.mkdir(parents=True, exist_ok=True)
    lock_path = cache / ".emit.lock"
    with lock_path.open("a+b") as lock_file:
        if os.name == "nt":
            import msvcrt

            msvcrt.locking(lock_file.fileno(), msvcrt.LK_LOCK, 1)
            try:
                yield
            finally:
                lock_file.seek(0)
                msvcrt.locking(lock_file.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX)
            try:
                yield
            finally:
                fcntl.flock(lock_file.fileno(), fcntl.LOCK_UN)


def git(root: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True).stdout


def option(args: list[str], name: str) -> Path | None:
    return Path(args[args.index(name) + 1]).resolve() if name in args else None


def cache_spec(args: list[str]) -> dict[str, Any] | None:
    if len(args) < 2:
        return None
    script = Path(args[0]).name
    if script == "native.py" and args[1] == "emit":
        out = option(args, "--output-dir")
        if out is None:
            return None
        return {
            "kind": "dir",
            "out": out,
            "out_arg": "--output-dir",
            "required": REQUIRED_OUTPUTS,
            "skip": {"--output-dir", "--images-dir"},
            "images": option(args, "--images-dir"),
        }
    if script == "emit_images.py":
        out = option(args, "--output-dir")
        if out is None:
            return None
        return {
            "kind": "dir",
            "out": out,
            "out_arg": "--output-dir",
            "required": (),
            "skip": {"--output-dir"},
            "images": None,
        }
    if script == "emit_units.py":
        out = option(args, "--output")
        if out is None:
            return None
        return {
            "kind": "file",
            "out": out,
            "out_arg": "--output",
            "required": (),
            "skip": {"--output"},
            "images": None,
        }
    return None


def staged_files(entry: Path) -> list[Path]:
    return sorted(
        path for path in entry.rglob("*") if path.is_file() and not path.name.startswith(".")
    )


def entry_valid(
    entry: Path, kind: str = "dir", required: tuple[str, ...] = REQUIRED_OUTPUTS
) -> bool:
    if kind == "file":
        return entry.is_dir() and len(staged_files(entry)) == 1
    return entry.is_dir() and all((entry / name).is_file() for name in required)


def output_valid(out: Path, kind: str, required: tuple[str, ...]) -> bool:
    if kind == "file":
        return out.is_file()
    if not out.is_dir():
        return False
    if required:
        return all((out / name).is_file() for name in required)
    return any(path.name != STAMP for path in out.iterdir())


def stamp_path(out: Path, kind: str) -> Path:
    return out / STAMP if kind == "dir" else out.parent / f".{out.name}{STAMP}"


def emit_key(
    root: Path, args: list[str], images: Path | None, skip: set[str] | None = None
) -> str | None:
    if skip is None:
        spec = cache_spec(args)
        skip = spec["skip"] if spec else {"--output-dir", "--images-dir"}
    digest = hashlib.sha256()
    try:
        digest.update(git(root, "rev-parse", "HEAD"))
        digest.update(git(root, "diff", "HEAD", "--binary", "--no-ext-diff"))
        untracked = git(root, "ls-files", "--others", "--exclude-standard", "-z")
    except (OSError, subprocess.CalledProcessError):
        return None
    for name in sorted(filter(None, untracked.split(b"\0"))):
        digest.update(name)
        candidate = root / os.fsdecode(name)
        if candidate.is_symlink() or not candidate.is_file():
            digest.update(b"<nonfile>")
            continue
        digest.update(candidate.read_bytes())
    for header in sorted(images.glob("*.image.h")) if images and images.is_dir() else ():
        digest.update(header.name.encode())
        digest.update(header.read_bytes())
    kept = [a for i, a in enumerate(args) if a not in skip and (i == 0 or args[i - 1] not in skip)]
    digest.update("\0".join([str(root), sys.version, Path(args[0]).name, *kept[1:]]).encode())
    return digest.hexdigest()


def produce(cache: Path, key: str, args: list[str]) -> Path | None:
    spec = cache_spec(args)
    if spec is None:
        return None
    entry = cache / key
    with cache_lock(cache):
        if entry_valid(entry, spec["kind"], spec["required"]):
            os.utime(entry)
            return entry
        if entry.exists():
            shutil.rmtree(entry, ignore_errors=True)
        staging = Path(tempfile.mkdtemp(prefix=f"{key}.", dir=cache))
        command = list(args)
        index = command.index(spec["out_arg"]) + 1
        if spec["kind"] == "dir":
            command[index] = str(staging)
        else:
            command[index] = str(staging / spec["out"].name)
        if subprocess.run([sys.executable, *command]).returncode != 0:
            shutil.rmtree(staging, ignore_errors=True)
            return None
        if not entry_valid(staging, spec["kind"], spec["required"]):
            shutil.rmtree(staging, ignore_errors=True)
            return None
        try:
            staging.rename(entry)
        except OSError:
            shutil.rmtree(staging, ignore_errors=True)
            if not entry_valid(entry, spec["kind"], spec["required"]):
                return None
        os.utime(entry)
        entries = sorted(
            (p for p in cache.iterdir() if p.is_dir() and "." not in p.name),
            key=os.path.getmtime,
        )
        for stale in entries[:-KEEP]:
            shutil.rmtree(stale, ignore_errors=True)
        return entry


def install(entry: Path, out: Path, kind: str = "dir") -> None:
    if kind == "file":
        files = staged_files(entry)
        data = files[0].read_bytes()
        out.parent.mkdir(parents=True, exist_ok=True)
        if not out.is_file() or out.read_bytes() != data:
            out.write_bytes(data)
        os.utime(entry)
        return
    out.mkdir(parents=True, exist_ok=True)
    expected: set[Path] = set()
    for source in entry.rglob("*"):
        if source.is_dir():
            continue
        rel = source.relative_to(entry)
        expected.add(rel)
        target = out / rel
        data = source.read_bytes()
        if not target.is_file() or target.read_bytes() != data:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    for existing in list(out.rglob("*")):
        if existing.is_dir():
            continue
        rel = existing.relative_to(out)
        if rel != Path(STAMP) and rel not in expected:
            existing.unlink(missing_ok=True)
    os.utime(entry)


def run(cache: Path, args: list[str]) -> int:
    spec = cache_spec(args)
    key = None
    if spec is not None:
        root = Path(args[0]).resolve().parents[2]
        key = emit_key(root, args, spec["images"], spec["skip"])
    if spec is None or key is None:
        return subprocess.run([sys.executable, *args]).returncode
    out = spec["out"]
    kind = spec["kind"]
    stamp = stamp_path(out, kind)
    if (
        stamp.is_file()
        and stamp.read_text(encoding="utf-8") == key
        and output_valid(out, kind, spec["required"])
    ):
        return 0
    entry = produce(cache, key, args)
    if entry is None:
        return 1
    install(entry, out, kind)
    stamp.parent.mkdir(parents=True, exist_ok=True)
    if not stamp.is_file() or stamp.read_text(encoding="utf-8") != key:
        stamp.write_text(key, encoding="utf-8")
    return 0


def main(argv: list[str]) -> int:
    if len(argv) < 3 or argv[0] != "--cache":
        print("usage: decomp_python.py --cache DIR SCRIPT [ARGS...]", file=sys.stderr)
        return 2
    return run(Path(argv[1]), argv[2:])


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
