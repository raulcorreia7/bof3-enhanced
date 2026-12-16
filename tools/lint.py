#!/usr/bin/env python3
"""Run clang-tidy across all C++ port and test translation units in a build directory."""

from __future__ import annotations

import argparse
import contextlib
import json
import os
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
MAX_JOBS = min(os.cpu_count() or 2, 8)


def worker_count(jobs: int | None) -> int:
    limit = MAX_JOBS if jobs is None else min(jobs, MAX_JOBS)
    for name in ("HEAVY_JOBS", "JOBS"):
        value = os.getenv(name)
        if value:
            limit = min(limit, int(value))
    if limit < 1:
        raise ValueError("job counts must be positive")
    return limit


def clang_tidy() -> str:
    # Resolve the pinned wheel's CLI once, before starting workers.
    return subprocess.check_output(
        [
            "uvx",
            "--quiet",
            "--from",
            "clang-tidy==20.1.0",
            "python",
            "-I",
            "-c",
            "import shutil; print(shutil.which('clang-tidy') or '')",
        ],
        text=True,
    ).rstrip("\r\n")


def is_project_cpp_source(source: Path, build_resolved: Path, roots: tuple[Path, ...]) -> bool:
    if source.suffix not in (".cpp", ".cc", ".cxx"):
        return False
    if "CMakeFiles" in source.parts or any(
        part.endswith("_verify_interface_header_sets") for part in source.parts
    ):
        return False
    if build_resolved != ROOT and source.is_relative_to(build_resolved):
        return False
    return any(source.is_relative_to(root) for root in roots)


def source_files(build: Path) -> list[str]:
    resolved = build.resolve()
    commands: list[dict[str, Any]] = json.loads((resolved / "compile_commands.json").read_text())
    roots = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
    return sorted(
        {
            str(source)
            for entry in commands
            for source in [(Path(entry["directory"]) / entry["file"]).resolve()]
            if is_project_cpp_source(source, resolved, roots)
        }
    )


def select_sources(build: Path, changed: list[str] | None = None) -> tuple[list[str], bool]:
    sources = source_files(build)
    if not changed:
        return sources, False

    available = set(sources)
    selected = set()
    for path in changed:
        candidate = Path(path)
        if (
            not candidate.parts
            or candidate.is_absolute()
            or candidate.parts[0] not in ("src", "tests")
            or candidate.suffix not in (".cpp", ".cc", ".cxx")
        ):
            return sources, False
        source = (ROOT / candidate).resolve()
        if (
            (ROOT / candidate).is_symlink()
            or not (ROOT / candidate).is_file()
            or str(source) not in available
        ):
            return sources, False
        selected.add(str(source))
    return sorted(selected), True


def changed_paths() -> list[str] | None:
    try:
        if __package__:
            from .ci_changes import changed_paths as get_changed_paths
        else:
            from ci_changes import changed_paths as get_changed_paths

        commit = subprocess.check_output(
            ["git", "rev-list", "--parents", "-n", "1", "HEAD"], text=True
        ).split()
        if len(commit) != 3:
            print("lint: HEAD is not a two-parent PR merge; running full lint", file=sys.stderr)
            return None
        return get_changed_paths()
    except (ImportError, OSError, subprocess.SubprocessError) as error:
        print(f"lint: cannot classify changed paths ({error}); running full lint", file=sys.stderr)
        return None


def parse_shard(spec: str) -> tuple[int, int]:
    """Parse a 1-based ``INDEX/TOTAL`` shard selector."""
    head, sep, tail = spec.partition("/")
    if not sep or "/" in tail:
        raise ValueError(f"expected INDEX/TOTAL, got {spec!r}")
    index, total = int(head), int(tail)
    if total < 1 or not 1 <= index <= total:
        raise ValueError(f"shard {index}/{total} out of range")
    return index, total


@contextlib.contextmanager
def cpp_compile_database(build: Path) -> Iterator[Path]:
    """Yield a build dir whose compile_commands.json omits generated C and CMake helper units."""
    resolved = build.resolve()
    roots = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
    commands: list[dict[str, Any]] = json.loads((resolved / "compile_commands.json").read_text())
    cpp_only = [
        entry
        for entry in commands
        if is_project_cpp_source(
            (Path(entry["directory"]) / entry["file"]).resolve(), resolved, roots
        )
    ]
    if len(cpp_only) == len(commands):
        yield resolved
        return
    with tempfile.TemporaryDirectory(dir=resolved, prefix=".lint-db-") as tmp:
        db_dir = Path(tmp)
        (db_dir / "compile_commands.json").write_text(json.dumps(cpp_only))
        yield db_dir


def run_lint(
    build: Path,
    jobs: int | None = None,
    changed: list[str] | None = None,
    shard: tuple[int, int] | None = None,
) -> int:
    all_sources, filtered = select_sources(build, changed)
    if not all_sources:
        print(f"lint: no C++ sources in {build}/compile_commands.json", file=sys.stderr)
        return 1
    sources = all_sources[shard[0] - 1 :: shard[1]] if shard else all_sources
    resolved = build.resolve()
    shard_label = f" (shard {shard[0]}/{shard[1]})" if shard else ""
    if not sources:
        scope = "changed files" if filtered else "files"
        print(f"lint: 0 {scope}{shard_label}, 0 with findings")
        return 0

    try:
        workers = worker_count(jobs)
    except ValueError as error:
        print(f"lint: invalid job limit ({error})", file=sys.stderr)
        return 1

    try:
        executable = clang_tidy()
    except (OSError, subprocess.CalledProcessError) as error:
        print(f"lint: cannot resolve clang-tidy ({error})", file=sys.stderr)
        return 1

    if not executable:
        print("lint: clang-tidy missing from tool environment", file=sys.stderr)
        return 1

    with cpp_compile_database(resolved) as db_dir:

        def tidy(source: str) -> tuple[int, str]:
            res = subprocess.run(
                [executable, "-p", str(db_dir), "--extra-arg=-Wno-ignored-gch", "--quiet", source],
                capture_output=True,
                text=True,
            )
            return res.returncode, res.stdout + res.stderr

        with ThreadPoolExecutor(workers) as pool:
            results = list(pool.map(tidy, sources))
    failed = [out for rc, out in results if rc != 0]
    for out in failed:
        sys.stdout.write(out)
    scope = "changed files" if filtered else "files"
    print(f"lint: {len(sources)} {scope}{shard_label}, {len(failed)} with findings")
    return 1 if failed else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="lint.py")
    ap.add_argument("--build", type=Path, default=Path("build/linux-x64"))
    ap.add_argument("--jobs", type=int, default=None)
    ap.add_argument(
        "--shard",
        type=str,
        default=None,
        help="run only 1-based shard INDEX/TOTAL of selected translation units",
    )
    ap.add_argument(
        "--changed", action="store_true", help="lint changed standalone C++ translation units"
    )
    args = ap.parse_args(argv)
    try:
        shard = parse_shard(args.shard) if args.shard else None
    except ValueError as error:
        print(f"lint: invalid shard ({error})", file=sys.stderr)
        return 2
    changed = changed_paths() if args.changed else None
    return run_lint(args.build, args.jobs, changed, shard)


if __name__ == "__main__":
    raise SystemExit(main())
