#!/usr/bin/env python3
"""Verify link boundaries for headless Classic."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

REQUIRED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("machine", re.compile(r"runtime::Machine::(Create|RunVBlank|RunGameTrampoline)\b")),
    ("game", re.compile(r"\bSYS_Main\b")),
    ("spu", re.compile(r"psx::SPU::")),
)

HEADLESS_FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("script_runtime", re.compile(r"\b(?:Luau::|lua[A-Z]?_|luau_)")),
    ("settings_table", re.compile(r"runtime::(SettingsTable|ApplyVanillaSettings|ReadSettings)\b")),
    (
        "feature_registry",
        re.compile(
            r"runtime::(FeatureRegistry|HudController|RewindSystem|FastForwardController|"
            r"WidescreenController|FastStoryController|CrashBackupSystem|CrashRecorderSystem|"
            r"ScreenshotController|InputDisplayController)\b"
        ),
    ),
    (
        "overlay_ui",
        re.compile(r"ui::(OverlayController|SessionObserver)\b|runtime::SdlInputController\b"),
    ),
    (
        "engine_cheats",
        re.compile(r"runtime::CheatSystem\b|\bCheat|\bApplyFastStory\b|\bApplyMessageSpeed\b"),
    ),
    ("sim", re.compile(r"\bSim|bof3::SimSetupAdapter\b")),
    ("save_codec", re.compile(r"\bSaveSlotCodec\b|runtime::(RunSaveCli|SetSaveSlotCodec)\b")),
    ("ui_skin", re.compile(r"bof3::(UISkinProvider|BakeUISkin|BakeFirstEmiSkin)\b")),
    ("ui2d", re.compile(r"\bui2d::")),
    ("imgui", re.compile(r"\b(ImGui|ImDrawList|ImFont)\b")),
    ("stb", re.compile(r"\b(stbtt_|stbrp_)")),
    ("rewind_codec", re.compile(r"runtime::(RewindBuffer|DeltaCodec)\b|\bLZ4_")),
    (
        "post_filters",
        re.compile(
            r"platform::gfx::RegisterPostFilters\b|\b(RunFxaaPass|TryRunCrtPass|RunSmaaPass|"
            r"RunPreScalePostPasses|TryRunFsr1Pass)\b"
        ),
    ),
    ("tex_upscale", re.compile(r"platform::gfx::(UpscaleTextureRgba|RegisterTextureUpscaler)\b")),
    ("toml", re.compile(r"\btoml::")),
    ("sdl", re.compile(r"\bSDL_")),
    ("frontend", re.compile(r"\bplatform::(?!memory::)")),
)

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


def inspect_binary(binary: Path, nm_path: str) -> tuple[list[str], list[tuple[str, str]]]:
    lines = _read_defined_symbols(binary, nm_path)
    missing = [
        label for label, pat in REQUIRED_PATTERNS if not any(pat.search(line) for line in lines)
    ]
    forbidden_hits: list[tuple[str, str]] = []
    for label, pattern in HEADLESS_FORBIDDEN_PATTERNS:
        for line in lines:
            if pattern.search(line):
                forbidden_hits.append((label, line.strip()))
                break
    return missing, forbidden_hits


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--nm", default="nm")
    parser.add_argument("--mode", choices=("headless",), default="headless")
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 1

    missing, hits = inspect_binary(args.binary, args.nm)
    failed = False
    if missing:
        print(f"FAIL: missing required core symbol group(s): {', '.join(missing)}")
        failed = True
    for label, sample in hits:
        print(f"FAIL: forbidden symbol group '{label}' linked into {args.binary.name}: {sample}")
        failed = True

    if failed:
        return 1
    print(f"PASS: {args.binary.name} ({args.mode}) has 0 forbidden symbol groups")
    return 0


if __name__ == "__main__":
    sys.exit(main())
