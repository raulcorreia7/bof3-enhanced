#!/usr/bin/env python3
"""Run clang-tidy across all C++ port and test translation units in a build directory."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
MAX_JOBS = min(os.cpu_count() or 2, 8)
CACHE_FILENAME = ".lint-cache.json"
ANALYZER_CACHE_FILENAME = ".lint-analyzer-cache.json"
CACHE_VERSION = 5
ANALYZER_CHECKS = (
    "-*,clang-analyzer-*,-clang-analyzer-osx.*,"
    "-clang-analyzer-optin.core.EnumCastOutOfRange,-clang-analyzer-optin.performance.Padding"
)
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)
CPP_SUFFIXES = (".cpp", ".cc", ".cxx")
HEADER_SUFFIXES = (".h", ".hh", ".hpp", ".hxx", ".inl")
INCLUDED_SOURCE_SUFFIXES = (".inc", ".def", ".in")
GLOBAL_TRIGGER_FILES = frozenset(
    {".clang-tidy", "tests/.clang-tidy", "CMakePresets.json", "tools/lint.py"}
)
GLOBAL_TRIGGER_DIRS = frozenset({"cmake", "third_party"})


def _norm_path(path: Path, root: Path) -> str:
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return str(path)


def _is_global_lint_trigger(candidate: Path) -> bool:
    posix = candidate.as_posix()
    if not candidate.parts or candidate.is_absolute():
        return True
    if posix in GLOBAL_TRIGGER_FILES:
        return True
    if candidate.name == "CMakeLists.txt" or candidate.suffix == ".cmake":
        return True
    if candidate.parts[0] in GLOBAL_TRIGGER_DIRS:
        return True
    if (
        candidate.parts[0] == "tools"
        and candidate.name.startswith("gen_")
        and candidate.suffix == ".py"
    ):
        return True
    return candidate.parts[0] in ("src", "tests") and candidate.suffix in INCLUDED_SOURCE_SUFFIXES


def worker_count(jobs: int | None) -> int:
    limit = MAX_JOBS if jobs is None else min(jobs, MAX_JOBS)
    for name in ("HEAVY_JOBS", "JOBS"):
        value = os.getenv(name)
        if value:
            limit = min(limit, int(value))
    if limit < 1:
        raise ValueError("job counts must be positive")
    return limit


def _unwrap_python_clang_tidy(path: str) -> str:
    candidate = Path(path)
    try:
        if not candidate.is_file() or candidate.stat().st_size > 4096:
            return path
        first_line = candidate.read_bytes().splitlines()[0]
    except (OSError, IndexError):
        return path
    if not first_line.startswith(b"#!") or b"python" not in first_line:
        return path
    root = candidate.resolve().parent.parent
    for native in sorted(root.glob("lib/python*/site-packages/clang_tidy/data/bin/clang-tidy")):
        if native.is_file() and os.access(native, os.X_OK):
            return str(native)
    return path


def clang_tidy() -> str:
    exe = os.getenv("CLANG_TIDY") or shutil.which("clang-tidy") or "clang-tidy"
    return _unwrap_python_clang_tidy(exe)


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


def _classify_changed_path(
    path: str, available: set[str], selected: set[str], changed_headers: set[Path]
) -> bool:
    """Classify one changed repo-relative path; return False to fail closed to the full tree."""
    if not path:
        return False
    candidate = Path(path)
    if _is_global_lint_trigger(candidate):
        return False
    if candidate.parts[0] not in ("src", "tests"):
        return True
    full_path = ROOT / candidate
    resolved = full_path.resolve()
    if candidate.suffix in CPP_SUFFIXES:
        if full_path.is_symlink():
            return False
        if full_path.is_file():
            if str(resolved) not in available:
                return False
            selected.add(str(resolved))
            return True
        return str(resolved) not in available
    if candidate.suffix in HEADER_SUFFIXES:
        if full_path.is_symlink() or not full_path.is_file():
            return False
        changed_headers.add(resolved)
    return True


def select_sources(build: Path, changed: list[str] | None = None) -> tuple[list[str], bool]:
    sources = source_files(build)
    if not sources or not changed:
        return sources, False

    available = set(sources)
    selected: set[str] = set()
    changed_headers: set[Path] = set()
    for path in changed:
        if not _classify_changed_path(path, available, selected, changed_headers):
            return sources, False

    if changed_headers:
        roots = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
        file_cache: dict[Path, tuple[str, list[Path]]] = {}
        for source_str in sources:
            if source_str in selected:
                continue
            included = _collect_local_includes(Path(source_str), roots, file_cache)
            if any(inc_path in changed_headers for inc_path, _ in included):
                selected.add(source_str)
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
        if len(commit) == 3:
            return get_changed_paths()
        local_changed: set[str] = set()
        status = subprocess.check_output(["git", "status", "--porcelain"], text=True)
        for line in status.splitlines():
            if len(line) > 3:
                path = line[3:].split(" -> ")[-1].strip()
                if path:
                    local_changed.add(path)
        if local_changed:
            return sorted(local_changed)
        diff = subprocess.check_output(
            ["git", "diff", "--name-only", "HEAD~1..HEAD"], text=True
        ).splitlines()
        return sorted(p.strip() for p in diff if p.strip()) or None
    except (ImportError, OSError, subprocess.SubprocessError) as error:
        print(f"lint: cannot classify changed paths ({error}); running full lint", file=sys.stderr)
        return None


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _resolve_local_include(inc: str, current_dir: Path, roots: tuple[Path, ...]) -> Path | None:
    for base in (current_dir, *roots):
        candidate = (base / inc).resolve()
        if candidate.is_file() and any(candidate.is_relative_to(root) for root in roots):
            return candidate
    return None


def _collect_local_includes(
    source: Path,
    roots: tuple[Path, ...],
    file_cache: dict[Path, tuple[str, list[Path]]],
) -> list[tuple[Path, str]]:
    def inspect(path: Path) -> tuple[str, list[Path]]:
        cached = file_cache.get(path)
        if cached is not None:
            return cached
        raw = path.read_bytes()
        digest = _sha256_bytes(raw)
        includes: list[Path] = []
        for match in INCLUDE_RE.finditer(raw.decode("utf-8", errors="ignore")):
            target = _resolve_local_include(match.group(1), path.parent, roots)
            if target is not None:
                includes.append(target)
        entry = (digest, includes)
        file_cache[path] = entry
        return entry

    visited: set[Path] = set()
    stack = [source]
    ordered: list[tuple[Path, str]] = []
    while stack:
        cur = stack.pop()
        if cur in visited:
            continue
        visited.add(cur)
        digest, includes = inspect(cur)
        ordered.append((cur, digest))
        stack.extend(includes)
    return ordered


def _tu_fingerprint(
    source: Path,
    command: str,
    base_digest: str,
    roots: tuple[Path, ...],
    file_cache: dict[Path, tuple[str, list[Path]]],
) -> str:
    root_str = str(ROOT.resolve())
    norm_command = command.replace(root_str, "<ROOT>") if root_str else command
    hasher = hashlib.sha256()
    hasher.update(base_digest.encode("utf-8"))
    hasher.update(b"\0")
    hasher.update(norm_command.encode("utf-8"))
    ordered = [
        (_norm_path(cur, ROOT.resolve()), digest)
        for cur, digest in _collect_local_includes(source, roots, file_cache)
    ]
    for path_str, digest in sorted(ordered):
        hasher.update(b"\0")
        hasher.update(path_str.encode("utf-8"))
        hasher.update(b"=")
        hasher.update(digest.encode("utf-8"))
    return hasher.hexdigest()


def _load_lint_cache(cache_path: Path) -> dict[str, str]:
    try:
        data = json.loads(cache_path.read_text())
        if isinstance(data, dict) and data.get("version") == CACHE_VERSION:
            entries = data.get("entries")
            if isinstance(entries, dict):
                return {str(k): str(v) for k, v in entries.items()}
    except (OSError, json.JSONDecodeError):
        pass
    return {}


def _save_lint_cache(cache_path: Path, entries: dict[str, str]) -> None:
    payload = json.dumps({"version": CACHE_VERSION, "entries": entries}, sort_keys=True)
    tmp = cache_path.with_suffix(".tmp")
    try:
        tmp.write_text(payload)
        tmp.replace(cache_path)
    except OSError:
        pass


def shard_for_source(source: Path, total: int) -> int:
    """Return the deterministic 1-based shard for a source path via blake2b."""
    rel = _norm_path(source.resolve(), ROOT.resolve())
    digest = hashlib.blake2b(rel.encode("utf-8"), digest_size=4).digest()
    return (int.from_bytes(digest, "big") % total) + 1


def parse_shard(spec: str) -> tuple[int, int]:
    """Parse a 1-based ``INDEX/TOTAL`` shard selector."""
    head, sep, tail = spec.partition("/")
    if not sep or "/" in tail:
        raise ValueError(f"expected INDEX/TOTAL, got {spec!r}")
    index, total = int(head), int(tail)
    if total < 1 or not 1 <= index <= total:
        raise ValueError(f"shard {index}/{total} out of range")
    return index, total


def _strip_pch_args(tokens: list[str]) -> list[str]:
    out: list[str] = []
    i = 0
    n = len(tokens)
    while i < n:
        tok = tokens[i]
        if tok in ("-Winvalid-pch", "-fpch-preprocess", "-gsplit-dwarf") or tok.startswith("-gz"):
            i += 1
            continue
        if (
            tok == "-Xclang"
            and i + 3 < n
            and tokens[i + 1] == "-include-pch"
            and tokens[i + 2] == "-Xclang"
        ):
            i += 4
            continue
        if tok == "-include" and i + 1 < n and "cmake_pch" in tokens[i + 1]:
            i += 2
            continue
        if tok.startswith("-include") and "cmake_pch" in tok:
            i += 1
            continue
        out.append(tok)
        i += 1
    return out


def _strip_pch_entry(entry: dict[str, Any]) -> tuple[dict[str, Any], bool]:
    import shlex

    cleaned = dict(entry)
    if "arguments" in cleaned and isinstance(cleaned["arguments"], list):
        orig = list(cleaned["arguments"])
        stripped = _strip_pch_args(orig)
        if stripped != orig:
            cleaned["arguments"] = stripped
            return cleaned, True
    elif "command" in cleaned and isinstance(cleaned["command"], str):
        orig = shlex.split(cleaned["command"])
        stripped = _strip_pch_args(orig)
        if stripped != orig:
            cleaned["command"] = shlex.join(stripped)
            return cleaned, True
    return entry, False


@contextlib.contextmanager
def cpp_compile_database(build: Path) -> Iterator[Path]:
    """Yield a build dir whose compile_commands.json omits generated C, helper units, and PCH flags."""
    resolved = build.resolve()
    roots = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
    commands: list[dict[str, Any]] = json.loads((resolved / "compile_commands.json").read_text())
    cpp_only: list[dict[str, Any]] = []
    modified = False
    for entry in commands:
        if not is_project_cpp_source(
            (Path(entry["directory"]) / entry["file"]).resolve(), resolved, roots
        ):
            modified = True
            continue
        cleaned, changed = _strip_pch_entry(entry)
        modified = modified or changed
        cpp_only.append(cleaned)
    if not modified:
        yield resolved
        return
    with tempfile.TemporaryDirectory(dir=resolved, prefix=".lint-db-") as tmp:
        db_dir = Path(tmp)
        (db_dir / "compile_commands.json").write_text(json.dumps(cpp_only))
        yield db_dir


def _command_map(build: Path) -> dict[str, str]:
    commands: list[dict[str, Any]] = json.loads((build / "compile_commands.json").read_text())
    out: dict[str, str] = {}
    for raw_entry in commands:
        entry, _ = _strip_pch_entry(raw_entry)
        source = str((Path(entry["directory"]) / entry["file"]).resolve())
        cmd = entry.get("command") or " ".join(entry.get("arguments", ()))
        out[source] = cmd
    return out


def _filter_sources(
    all_sources: list[str],
    shard: tuple[int, int] | None,
    analyzer: bool,
) -> list[str]:
    selected = all_sources
    if analyzer:
        src_root = (ROOT / "src").resolve()
        selected = [s for s in selected if Path(s).resolve().is_relative_to(src_root)]
    if shard:
        selected = [s for s in selected if shard_for_source(Path(s), shard[1]) == shard[0]]
    return selected


def _lint_base_digest(executable: str, analyzer: bool) -> str:
    root_resolved = ROOT.resolve()
    cfg_file = root_resolved / ".clang-tidy"
    cfg_bytes = cfg_file.read_bytes() if cfg_file.is_file() else b""
    tests_cfg_file = root_resolved / "tests/.clang-tidy"
    tests_cfg_bytes = tests_cfg_file.read_bytes() if tests_cfg_file.is_file() else b""
    tool_id = os.getenv("CLANG_TIDY_VERSION") or Path(executable).name
    mode_bytes = f"analyzer:{ANALYZER_CHECKS}".encode() if analyzer else b"default"
    return _sha256_bytes(
        tool_id.encode("utf-8") + b"\0" + mode_bytes + b"\0" + cfg_bytes + b"\0" + tests_cfg_bytes
    )


def _select_uncached_sources(
    sources: list[str],
    resolved: Path,
    executable: str,
    analyzer: bool,
    cache_entries: dict[str, str],
) -> tuple[list[str], dict[str, str], int]:
    root_resolved = ROOT.resolve()
    roots = tuple((root_resolved / folder).resolve() for folder in ("src", "tests"))
    base_digest = _lint_base_digest(executable, analyzer)
    cmd_by_src = _command_map(resolved)
    file_cache: dict[Path, tuple[str, list[Path]]] = {}
    fingerprints: dict[str, str] = {}
    to_run: list[str] = []
    cached_hits = 0
    for source in sources:
        fp = _tu_fingerprint(
            Path(source), cmd_by_src.get(source, ""), base_digest, roots, file_cache
        )
        fingerprints[source] = fp
        cache_key = _norm_path(Path(source), root_resolved)
        if cache_entries.get(cache_key) == fp:
            cached_hits += 1
        else:
            to_run.append(source)
    return to_run, fingerprints, cached_hits


def run_lint(
    build: Path,
    jobs: int | None = None,
    changed: list[str] | None = None,
    shard: tuple[int, int] | None = None,
    use_cache: bool = False,
    analyzer: bool = False,
) -> int:
    all_sources, filtered = select_sources(build, changed)
    if not all_sources and not filtered:
        print(f"lint: no C++ sources in {build}/compile_commands.json", file=sys.stderr)
        return 1
    sources = _filter_sources(all_sources, shard, analyzer)
    resolved = build.resolve()
    shard_label = f" (shard {shard[0]}/{shard[1]})" if shard else ""
    mode_label = "analyzer " if analyzer else ""
    if not sources:
        scope = "changed files" if filtered else "files"
        print(f"lint: 0 {mode_label}{scope}{shard_label}, 0 with findings")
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

    cache_path = resolved / (ANALYZER_CACHE_FILENAME if analyzer else CACHE_FILENAME)
    cache_entries: dict[str, str] = _load_lint_cache(cache_path) if use_cache else {}
    fingerprints: dict[str, str] = {}
    to_run = sources
    cached_hits = 0
    if use_cache:
        to_run, fingerprints, cached_hits = _select_uncached_sources(
            sources, resolved, executable, analyzer, cache_entries
        )

    results: list[tuple[str, int, str]] = []
    if to_run:
        with cpp_compile_database(resolved) as db_dir:

            def tidy(source: str) -> tuple[str, int, str]:
                cmd = [
                    executable,
                    "-p",
                    str(db_dir),
                    "--extra-arg=-Wno-ignored-gch",
                    "--quiet",
                ]
                if analyzer:
                    cmd.append(f"--checks={ANALYZER_CHECKS}")
                cmd.append(source)
                res = subprocess.run(cmd, capture_output=True, text=True)
                return source, res.returncode, res.stdout + res.stderr

            with ThreadPoolExecutor(workers) as pool:
                results = list(pool.map(tidy, to_run))

    failed = [out for _, rc, out in results if rc != 0]
    if use_cache:
        root_resolved = ROOT.resolve()
        for source, rc, _ in results:
            cache_key = _norm_path(Path(source), root_resolved)
            if rc == 0:
                cache_entries[cache_key] = fingerprints[source]
            else:
                cache_entries.pop(cache_key, None)
        _save_lint_cache(cache_path, cache_entries)

    for out in failed:
        sys.stdout.write(out)
    scope = "changed files" if filtered else "files"
    cache_note = f" ({cached_hits} cached)" if cached_hits else ""
    print(
        f"lint: {len(sources)} {mode_label}{scope}{shard_label}{cache_note}, "
        f"{len(failed)} with findings"
    )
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
    ap.add_argument(
        "--files",
        nargs="+",
        default=None,
        help="lint specific repo-relative C++ translation units",
    )
    ap.add_argument("--no-cache", action="store_true", help="disable incremental lint cache")
    ap.add_argument(
        "--analyzer",
        action="store_true",
        help="run clang-analyzer-* checks on src/ translation units only",
    )
    args = ap.parse_args(argv)
    try:
        shard = parse_shard(args.shard) if args.shard else None
    except ValueError as error:
        print(f"lint: invalid shard ({error})", file=sys.stderr)
        return 2
    changed = args.files if args.files else (changed_paths() if args.changed else None)
    return run_lint(
        args.build,
        args.jobs,
        changed,
        shard,
        use_cache=not args.no_cache,
        analyzer=args.analyzer,
    )


if __name__ == "__main__":
    raise SystemExit(main())
