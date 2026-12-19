#!/usr/bin/env python3
"""Verify link boundaries for Classic, headless Classic and feature-stripped Enhanced."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

REQUIRED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("machine", re.compile(r"machine::Machine::(Create|RunVBlank|RunGameTrampoline)\b")),
    ("game", re.compile(r"\bSYS_Main\b")),
    ("spu", re.compile(r"psx::Spu::")),
)

SCRIPT_RUNTIME = ("script_runtime", re.compile(r"\b(?:Luau::|lua[A-Z]?_|luau_)"))

CLASSIC_FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    SCRIPT_RUNTIME,
    ("enhanced_engine", re.compile(r"\bengine::")),
    ("settings_table", re.compile(r"engine::(SettingsTable|ApplyVanillaSettings|ReadSettings)\b")),
    (
        "feature_registry",
        re.compile(
            r"engine::(CFeatureRegistry|CHudFeature|CRewindFeature|CFastForwardFeature|"
            r"CWidescreenFeature|CFastStoryFeature|CCrashBackupFeature|CCrashRecorderFeature|"
            r"CScreenshotFeature|CInputDisplayFeature)\b"
        ),
    ),
    ("overlay_ui", re.compile(r"engine::(OverlayController|SessionObserver|CSDLInput)\b")),
    (
        "engine_cheats",
        re.compile(
            r"engine::CCheats\b|\bBof3Cheat|\bBof3ApplyFastStory\b|\bBof3ApplyMessageSpeed\b"
        ),
    ),
    ("sim", re.compile(r"\bBof3Sim|game::SimSetupAdapter\b")),
    ("save_codec", re.compile(r"\bBof3SaveSlotCodec\b|engine::(RunSaveCli|SetSaveSlotCodec)\b")),
    ("ui_skin", re.compile(r"game::(Bof3UISkinProvider|BakeBof3UISkin|BakeFirstEmiSkin)\b")),
    ("ui2d", re.compile(r"\bui2d::")),
    ("imgui", re.compile(r"\b(ImGui|ImDrawList|ImFont)\b")),
    ("stb", re.compile(r"\b(stbtt_|stbrp_)")),
    ("rewind_codec", re.compile(r"core::(RewindBuffer|DeltaCodec)\b|\bLZ4_")),
    (
        "post_filters",
        re.compile(
            r"frontend::RegisterPostFilters\b|\b(RunFxaaPass|TryRunCrtPass|RunSmaaPass|"
            r"RunPreScalePostPasses|TryRunFsr1Pass)\b"
        ),
    ),
    ("tex_upscale", re.compile(r"frontend::(UpscaleTextureRgba|RegisterTextureUpscaler)\b")),
    ("toml", re.compile(r"\btoml::")),
)

HEADLESS_FORBIDDEN_PATTERNS = (
    *CLASSIC_FORBIDDEN_PATTERNS,
    ("sdl", re.compile(r"\bSDL_")),
    ("frontend", re.compile(r"\bfrontend::")),
)

NONE_FEATURES_FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    SCRIPT_RUNTIME,
    (
        "game_cheats",
        re.compile(
            r"\bBof3Cheat|\bBof3ApplyFastStory\b|\bBof3ApplyMessageSpeed\b|\bBof3ReadPartyPos\b"
        ),
    ),
    (
        "engine_cheats",
        re.compile(r"engine::(CCheats|TurboConfirm|ClampCheatMultiplier|NextCheatMultiplier)\b"),
    ),
    (
        "rewind_codec",
        re.compile(r"engine::CRewindFeature\b|core::(RewindBuffer|DeltaCodec)\b|\bLZ4_"),
    ),
    (
        "post_filters",
        re.compile(
            r"frontend::RegisterPostFilters\b|\b(RunFxaaPass|TryRunCrtPass|RunSmaaPass|"
            r"RunPreScalePostPasses|TryRunFsr1Pass)\b"
        ),
    ),
    ("tex_upscale", re.compile(r"frontend::(UpscaleTextureRgba|RegisterTextureUpscaler)\b")),
    (
        "crash_recorder",
        re.compile(r"engine::(CCrashRecorderFeature|CCrashReporter|SymbolizeCrashBundle)\b"),
    ),
    (
        "feature_modules",
        re.compile(
            r"engine::(CHudFeature|CFastForwardFeature|CInputDisplayFeature|CScreenshotFeature|"
            r"CWidescreenFeature|CVideoFiltersFeature|CTextureScaleFeature|CAudioFiltersFeature|"
            r"CCrashBackupFeature|CFastStoryFeature|CBattleFastForwardFeature|CLogoSkipFeature|"
            r"CAutoSaveAreaFeature)\b"
        ),
    ),
)

SOURCE_SUFFIXES = {".cpp", ".h", ".c", ".cmake"}

# Inspect input names as well as demangled symbols. An object can contribute
# anonymous functions or data without exporting a recognizable feature name.
ENHANCED_INPUT = re.compile(
    r"\b(?:libbof3_(?:engine|gameplay|game_save|game_ui_skin|sim|stb|post_filters|tex_upscale)\.a"
    r"|libLuau\.[A-Za-z]+\.a\b"
    r"|CMakeFiles/(?:bof3-enhanced|bof3_game_cheats|bof3_sim_glue|native_game_widescreen)\.dir/"
    r"|(?:ui2d_sdl3|rewind|codec)\.cpp\.o\b)"
)


def check_game_imports(
    binary: Path, objects: Path, nm_path: str, *, host_binary: Path | None = None
) -> None:
    """Reject unexpected host imports originating in the native game objects."""

    def imports(*args: str) -> set[str]:
        output = subprocess.check_output([nm_path, "-u", "-j", *args], text=True)
        return {name.partition("@")[0] for name in output.splitlines()}

    # Native C uses these libc operations directly, plus compiler stack protection.
    allowed = {
        "__stack_chk_fail",
        "__stack_chk_guard",
        # glibc fortifies these same operations in optimized Ubuntu builds.
        "__memcpy_chk",
        "__sprintf_chk",
        "__strcat_chk",
        "__strcpy_chk",
        "memcpy",
        "memmove",
        "memset",
        "sprintf",
        "strcat",
        "strcpy",
        "strlen",
        "strncmp",
        "strncpy",
    }
    shared = imports(f"@{objects}") & imports("-D", str(binary))
    if host_binary is not None:
        host_exports = subprocess.check_output(
            [nm_path, "-D", "--defined-only", "-j", str(host_binary)], text=True
        )
        shared -= {name.partition("@")[0] for name in host_exports.splitlines()}
    unexpected = sorted(
        name for name in shared - allowed if not name.startswith(("__asan_", "__ubsan_"))
    )
    if unexpected:
        raise ValueError(f"Unexpected native game imports: {', '.join(unexpected)}")


GAME_INPUT = re.compile(
    r"(?:CMakeFiles/native_game(?:_widescreen)?\.dir/|libbof3_game(?:_save|_ui_skin|_sim)?\.a\()"
)


def check_link_map(path: Path) -> None:
    """Require the ordinary native game and reject Enhanced inputs in a Linux link map."""
    game = entry = False
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if match := ENHANCED_INPUT.search(line):
                raise ValueError(f"Enhanced input in {path}: {match[0]}")
            game |= "CMakeFiles/native_game.dir/" in line
            entry |= "SYS_Main" in line
    if not (game and entry):
        raise ValueError(f"Missing native_game or SYS_Main in {path}")


def check_engine_link_map(path: Path) -> None:
    """Reject Enhanced and native game/Decomp inputs in a split Classic engine link map."""
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if match := ENHANCED_INPUT.search(line):
                raise ValueError(f"Enhanced input in {path}: {match[0]}")
            if match := GAME_INPUT.search(line):
                raise ValueError(f"Game input in engine link map {path}: {match[0]}")


NM_POSIX_LINE_RE = re.compile(
    r"^(?P<name>.*\S)\s+(?P<sym_type>[A-Za-z?])(?:\s+[0-9a-fA-F]+(?:\s+[0-9a-fA-F]+)?)?\s*$"
)


def _read_defined_symbols(binary: Path, nm_path: str) -> list[str]:
    proc = subprocess.run(
        [nm_path, "-C", "-P", str(binary)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raw = subprocess.run(
            [nm_path, "-P", str(binary)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        demangle = subprocess.run(
            ["c++filt"],
            input=raw,
            capture_output=True,
            text=True,
            check=False,
        )
        stdout = demangle.stdout if demangle.returncode == 0 else raw
    else:
        stdout = proc.stdout

    return _parse_defined_symbols(stdout)


def _normalize_symbol(name: str) -> str:
    # Mach-O (macOS) nm output prefixes every symbol with one underscore;
    # strip it so the patterns match the same names on every host.
    return name[1:] if name.startswith("_") else name


def _parse_defined_symbols(stdout: str) -> list[str]:
    defined: list[str] = []
    for line in stdout.splitlines():
        match = NM_POSIX_LINE_RE.match(line)
        if match is not None:
            if match.group("sym_type") in ("U", "u"):
                continue
            defined.append(_normalize_symbol(match.group("name")))
        elif line.strip():
            defined.append(_normalize_symbol(line.strip()))
    return defined


def inspect_binary(
    binary: Path, nm_path: str, mode: str
) -> tuple[list[str], list[tuple[str, str]]]:
    lines = _read_defined_symbols(binary, nm_path)
    missing = [
        label for label, pat in REQUIRED_PATTERNS if not any(pat.search(line) for line in lines)
    ]
    forbidden = {
        "classic": CLASSIC_FORBIDDEN_PATTERNS,
        "headless": HEADLESS_FORBIDDEN_PATTERNS,
        "none": NONE_FEATURES_FORBIDDEN_PATTERNS,
    }[mode]
    forbidden_hits: list[tuple[str, str]] = []
    for label, pattern in forbidden:
        for line in lines:
            if pattern.search(line):
                forbidden_hits.append((label, line.strip()))
                break
    return missing, forbidden_hits


def count_source_lines(source_dir: Path) -> tuple[int, list[tuple[str, int]]]:
    breakdown: list[tuple[str, int]] = []
    total = 0
    for path in sorted(source_dir.rglob("*")):
        if path.is_file() and (path.suffix in SOURCE_SUFFIXES or path.name == "CMakeLists.txt"):
            n = sum(1 for _ in path.open("rb"))
            breakdown.append((path.relative_to(source_dir).as_posix(), n))
            total += n
    return total, breakdown


def _inspect_targets(
    binary: Path, game_module: Path | None, nm_path: str, mode: str
) -> tuple[list[str], list[tuple[str, str]], bool]:
    failed = False
    missing, hits = inspect_binary(binary, nm_path, mode)
    if game_module is None:
        return missing, hits, failed

    # In split mode, the game group lives exclusively in the loadable module.
    game_pat = dict(REQUIRED_PATTERNS)["game"]
    for line in _read_defined_symbols(binary, nm_path):
        if game_pat.search(line):
            print(f"FAIL: game symbol statically linked into {binary.name}: {line}")
            failed = True
            break
    missing = [m for m in missing if m != "game"]
    mod_missing, mod_hits = inspect_binary(game_module, nm_path, mode)
    if "game" in mod_missing:
        missing.append("game")
    hits.extend(mod_hits)
    return missing, hits, failed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--game-module", type=Path, help="Loadable Classic game module library")
    parser.add_argument("--engine-map", type=Path, help="Check split Classic engine linker inputs")
    parser.add_argument("--link-map", type=Path, help="Check Linux Classic linker inputs")
    parser.add_argument(
        "--game-objects", type=Path, help="Response file listing native game objects"
    )
    parser.add_argument("--nm", default="nm")
    parser.add_argument("--mode", choices=("classic", "headless", "none"), default="classic")
    parser.add_argument("--source-dir", type=Path)
    parser.add_argument("--max-lines", type=int)
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 1
    if args.game_module is not None and not args.game_module.is_file():
        print(f"error: game module not found: {args.game_module}", file=sys.stderr)
        return 1

    game_target = args.game_module if args.game_module is not None else args.binary
    try:
        if args.engine_map is not None:
            check_engine_link_map(args.engine_map)
        if args.link_map is not None:
            check_link_map(args.link_map)
        if args.game_objects is not None:
            check_game_imports(
                game_target,
                args.game_objects,
                args.nm,
                host_binary=args.binary if args.game_module is not None else None,
            )
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1

    missing, hits, failed = _inspect_targets(args.binary, args.game_module, args.nm, args.mode)
    if missing:
        print(f"FAIL: missing required core symbol group(s): {', '.join(missing)}")
        failed = True
    for label, sample in hits:
        print(f"FAIL: forbidden symbol group '{label}' linked into {args.binary.name}: {sample}")
        failed = True

    budget_msg = ""
    if args.source_dir is not None and args.max_lines is not None:
        total, breakdown = count_source_lines(args.source_dir)
        summary = ", ".join(f"{name}={n}" for name, n in breakdown)
        budget_msg = f"; {args.source_dir.name} = {total}/{args.max_lines} lines ({summary})"
        if total > args.max_lines:
            print(
                f"FAIL: {args.source_dir} exceeds line budget: {total} > {args.max_lines} ({summary})"
            )
            failed = True

    if failed:
        return 1
    print(f"PASS: {args.binary.name} ({args.mode}) has 0 forbidden symbol groups{budget_msg}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
