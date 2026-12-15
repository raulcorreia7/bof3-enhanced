"""Verify Enhanced and Classic shared game module loading, edition checks, and link boundaries."""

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
    for name, pattern in forbidden_engine:
        if pattern.search(exe_out):
            raise RuntimeError(f"{engine_bin.name} must not define game symbol {name}")

    mod_defined = subprocess.check_output([nm, "--defined-only", "-C", str(game_module)], text=True)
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
    parser.add_argument("--classic-bin", type=Path)
    parser.add_argument("--classic-module", type=Path)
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

        if args.classic_bin is not None and args.classic_module is not None:
            if not args.classic_module.is_file():
                raise RuntimeError(f"Expected Classic game module at {args.classic_module}")
            if args.classic_module.resolve() == args.game_module.resolve():
                raise RuntimeError("Classic and Enhanced game modules must not overwrite each other")

            wrong_for_enhanced = run_bin(
                args.enhanced_bin,
                ["--version"],
                env_override={
                    "BOF3_GAME_MODULE": str(args.classic_module),
                    # On Windows the Classic DLL imports its host by executable name.
                    "PATH": os.pathsep.join((str(args.classic_bin.parent), os.environ["PATH"])),
                },
                cwd=cwd,
            )
            if wrong_for_enhanced.returncode != 2 or "rejected host ABI" not in wrong_for_enhanced.stderr:
                raise RuntimeError(
                    f"Expected wrong-edition rejection on Enhanced, got rc={wrong_for_enhanced.returncode}, "
                    f"stderr={wrong_for_enhanced.stderr!r}"
                )

            wrong_for_classic = run_bin(
                args.classic_bin,
                [str(cwd / "missing.cue")],
                env_override={"BOF3_GAME_MODULE": str(args.game_module)},
                cwd=cwd,
            )
            if wrong_for_classic.returncode != 2 or (
                "rejected host ABI" not in wrong_for_classic.stderr
                and "failed to load game module" not in wrong_for_classic.stderr
            ):
                raise RuntimeError(
                    f"Expected wrong-edition rejection on Classic, got rc={wrong_for_classic.returncode}, "
                    f"stderr={wrong_for_classic.stderr!r}"
                )

            missing_classic = run_bin(
                args.classic_bin,
                [str(cwd / "missing.cue")],
                env_override={
                    "BOF3_GAME_MODULE": str(args.classic_bin.parent / "missing_classic_game.bin")
                },
                cwd=cwd,
            )
            if (
                missing_classic.returncode != 2
                or "failed to load game module" not in missing_classic.stderr
            ):
                raise RuntimeError(
                    f"Expected missing module error on Classic, got rc={missing_classic.returncode}, "
                    f"stderr={missing_classic.stderr!r}"
                )

            classic_from_other_cwd = run_bin(
                args.classic_bin,
                [str(cwd / "missing.cue")],
                cwd=cwd,
            )
            if (
                classic_from_other_cwd.returncode != 2
                or "failed to load game module" in classic_from_other_cwd.stderr
                or "rejected host ABI" in classic_from_other_cwd.stderr
            ):
                raise RuntimeError(
                    f"Classic failed to load co-located module from another cwd: "
                    f"rc={classic_from_other_cwd.returncode}, stderr={classic_from_other_cwd.stderr!r}"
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
        if args.classic_bin is not None and args.classic_module is not None:
            check_symbols(
                args.nm,
                args.classic_bin,
                args.classic_module,
                (
                    ("SYS_Main", re.compile(r"\bSYS_Main\b")),
                    ("GameDescriptor", re.compile(r"\bgame::GameDescriptor\b")),
                ),
            )


if __name__ == "__main__":
    main()
