"""Verify Enhanced shared game module loading, ABI checks, and link boundaries."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

GAME_MAP_RE = re.compile(
    r"(?:CMakeFiles/native_game(?:_widescreen)?\.dir/|libbof3_game(?:_save|_ui_skin|_sim)?\.a\()"
)


def run_bin(
    binary: Path,
    args: list[str],
    *,
    env_override: dict[str, str] | None = None,
    cwd: Path | None = None,
) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env.pop("BOF3_GAME_MODULE", None)
    env.pop("BOF3_DISC", None)
    if env_override:
        env.update(env_override)
    return subprocess.run(
        [str(binary), *args],
        env=env,
        cwd=str(cwd) if cwd is not None else None,
        capture_output=True,
        text=True,
        timeout=30,
    )


def check_symbols(
    nm: str,
    engine_bin: Path,
    game_module: Path,
    forbidden_engine: tuple[tuple[str, re.Pattern[str]], ...],
) -> None:
    if game_module.name not in ("game.so", "game.dylib", "game.dll"):
        raise RuntimeError(f"unexpected game module filename: {game_module.name}")
    exe_out = subprocess.check_output([nm, "--defined-only", "-C", str(engine_bin)], text=True)
    mod_defined = subprocess.check_output([nm, "--defined-only", "-C", str(game_module)], text=True)
    if not exe_out.strip() and not mod_defined.strip():
        # Stripped Release builds have no symbol table; runtime loading is still checked below.
        return
    for name, pattern in forbidden_engine:
        if pattern.search(exe_out):
            raise RuntimeError(f"{engine_bin.name} must not define game symbol {name}")

    for name, pattern in (
        ("EngineGameModuleInit", re.compile(r"\b_?EngineGameModuleInit\b")),
        ("SYS_Main", re.compile(r"\b_?SYS_Main\b")),
    ):
        if not pattern.search(mod_defined):
            raise RuntimeError(f"game module {game_module} must define {name}")

    for name, pattern in (
        ("psx::TryBindDefaultArenas", re.compile(r"\bpsx::TryBindDefaultArenas\b")),
        ("machine::Machine::Create", re.compile(r"\bmachine::Machine::Create\b")),
    ):
        if pattern.search(mod_defined):
            raise RuntimeError(f"game module {game_module} must not duplicate runtime symbol {name}")


def check_engine_map(map_path: Path) -> None:
    if not map_path.is_file():
        raise RuntimeError(f"Expected engine link map at {map_path}")
    with map_path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if match := GAME_MAP_RE.search(line):
                raise RuntimeError(f"Game/Decomp object linked into engine ({map_path}): {match[0]}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("enhanced_bin", type=Path)
    parser.add_argument("game_module", type=Path)
    parser.add_argument("bad_abi_module", type=Path)
    parser.add_argument("no_entry_module", type=Path)
    parser.add_argument("--enhanced-map", type=Path)
    parser.add_argument("--nm", default="")
    args = parser.parse_args()

    if not args.game_module.is_file():
        raise RuntimeError(f"Expected Enhanced game module at {args.game_module}")

    with tempfile.TemporaryDirectory() as other_cwd:
        cwd = Path(other_cwd)
        ok = run_bin(args.enhanced_bin, ["--version"], cwd=cwd)
        if ok.returncode != 0:
            raise RuntimeError(
                f"Co-located launch from another cwd failed ({ok.returncode}): {ok.stderr}"
            )

        build = run_bin(args.enhanced_bin, ["--build-info"], cwd=cwd)
        if (
            build.returncode != 0
            or not build.stdout.startswith("bof3-enhanced ")
            or "Commit: " not in build.stdout
            or "Build type: " not in build.stdout
        ):
            raise RuntimeError(
                f"Build info failed ({build.returncode}): {build.stdout}{build.stderr}"
            )

        missing = run_bin(
            args.enhanced_bin,
            ["--version"],
            env_override={
                "BOF3_GAME_MODULE": str(args.enhanced_bin.parent / "missing_game_module_test.bin")
            },
            cwd=cwd,
        )
        if missing.returncode != 2 or "failed to load game module" not in missing.stderr:
            raise RuntimeError(
                f"Expected missing module error (rc=2), got rc={missing.returncode}, stderr={missing.stderr!r}"
            )

        bad_abi = run_bin(
            args.enhanced_bin,
            ["--version"],
            env_override={"BOF3_GAME_MODULE": str(args.bad_abi_module)},
            cwd=cwd,
        )
        if bad_abi.returncode != 2 or "ABI version mismatch" not in bad_abi.stderr:
            raise RuntimeError(
                f"Expected ABI mismatch error (rc=2), got rc={bad_abi.returncode}, stderr={bad_abi.stderr!r}"
            )

        no_entry = run_bin(
            args.enhanced_bin,
            ["--version"],
            env_override={"BOF3_GAME_MODULE": str(args.no_entry_module)},
            cwd=cwd,
        )
        if no_entry.returncode != 2 or "EngineGameModuleInit" not in no_entry.stderr:
            raise RuntimeError(
                f"Expected missing entry error (rc=2), got rc={no_entry.returncode}, stderr={no_entry.stderr!r}"
            )

    if args.enhanced_map is not None:
        check_engine_map(args.enhanced_map)

    if args.nm:
        check_symbols(
            args.nm,
            args.enhanced_bin,
            args.game_module,
            (
                ("SYS_Main", re.compile(r"\bSYS_Main\b")),
                ("EnhancedGame", re.compile(r"\bgame::EnhancedGame\b")),
                ("Bof3SaveSlotCodec", re.compile(r"\bBof3SaveSlotCodec\b")),
            ),
        )


if __name__ == "__main__":
    main()
