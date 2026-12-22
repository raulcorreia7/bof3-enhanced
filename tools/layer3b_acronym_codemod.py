#!/usr/bin/env python3
"""Dry-run codemod and collision audit for uppercase acronyms in CamelCase identifiers.

Enforces the acronym policy documented in docs/coding-style.md across src/ and tests/
(UI, IO, API, ABI, GPU, CPU, SPU, HUD, JSON, TOML, URL, HTTP, PNG, VRAM, VFS, SHA256,
UTF8, ID) while leaving namespaces, snake_case identifiers, comments, literals,
external/OS APIs, and stable extern "C" ABI typedefs untouched.

Defaults to --dry-run (never mutates tracked files unless --apply is passed).
"""

from __future__ import annotations

import argparse
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "ast-grep"))
import check_boundaries as cb  # noqa: E402

ACRONYM_MAP: tuple[tuple[str, str], ...] = (
    ("Ui", "UI"),
    ("Io", "IO"),
    ("Api", "API"),
    ("Abi", "ABI"),
    ("Gpu", "GPU"),
    ("Cpu", "CPU"),
    ("Spu", "SPU"),
    ("Hud", "HUD"),
    ("Json", "JSON"),
    ("Toml", "TOML"),
    ("Url", "URL"),
    ("Http", "HTTP"),
    ("Png", "PNG"),
    ("Vram", "VRAM"),
    ("Vfs", "VFS"),
    ("Sha256", "SHA256"),
    ("Utf8", "UTF8"),
    ("Id", "ID"),
)

EXTERNAL_PREFIXES: tuple[str, ...] = (
    "ImGui",
    "SDL",
    "Vk",
    "VK_",
    "WinHttp",
    "Curl",
    "CURL",
    "PHYSFS",
    "MZ_",
    "Z_",
    "Spv",
    "Stb",
    "JNI",
    "EGL",
    "GL_",
    "AL_",
    "FT_",
    "HB_",
)

C_ABI_SYMBOLS: frozenset[str] = frozenset(
    {
        "Bof3HookRegistryApi",
        "InfoModeIdTable",
        "IsIdMatrix",
        "ModApi",
        "ModApiValidate",
        "SpuClearReverbWorkArea",
        "SpuCommonAttr",
        "SpuEnv",
        "SpuExtAttr",
        "SpuFlush",
        "SpuFree",
        "SpuGetAllKeysStatus",
        "SpuGetCommonAttr",
        "SpuGetIRQ",
        "SpuGetIRQAddr",
        "SpuGetKeyStatus",
        "SpuGetMute",
        "SpuGetNoiseVoice",
        "SpuGetReverb",
        "SpuGetReverbModeParam",
        "SpuGetReverbVoice",
        "SpuGetTransferMode",
        "SpuGetTransferStartAddr",
        "SpuGetVoiceAttr",
        "SpuGetVoicePitch",
        "SpuGetVoiceStartAddr",
        "SpuGetVoiceVolume",
        "SpuIRQCallbackProc",
        "SpuInit",
        "SpuInitHot",
        "SpuInitMalloc",
        "SpuIsTransferCompleted",
        "SpuMalloc",
        "SpuMallocWithStartAddr",
        "SpuQuit",
        "SpuRead",
        "SpuReserveReverbWorkArea",
        "SpuReverbAttr",
        "SpuSetCommonAttr",
        "SpuSetCommonCDMix",
        "SpuSetCommonCDReverb",
        "SpuSetCommonCDVolume",
        "SpuSetCommonMasterVolume",
        "SpuSetIRQ",
        "SpuSetIRQAddr",
        "SpuSetIRQCallback",
        "SpuSetKey",
        "SpuSetKeyOnWithAttr",
        "SpuSetMute",
        "SpuSetNoiseClock",
        "SpuSetNoiseVoice",
        "SpuSetPitchLFOVoice",
        "SpuSetReverb",
        "SpuSetReverbDepth",
        "SpuSetReverbModeParam",
        "SpuSetReverbVoice",
        "SpuSetTransferCallback",
        "SpuSetTransferMode",
        "SpuSetTransferStartAddr",
        "SpuSetVoiceADSR",
        "SpuSetVoiceADSRAttr",
        "SpuSetVoiceAttr",
        "SpuSetVoicePitch",
        "SpuSetVoiceStartAddr",
        "SpuSetVoiceVolume",
        "SpuStEnv",
        "SpuStVoiceAttr",
        "SpuStart",
        "SpuTransferCallbackProc",
        "SpuVoice",
        "SpuVoiceAttr",
        "SpuVolume",
        "SpuWrite",
        "SpuWrite0",
    }
)

_IDENT_RE = re.compile(r"\bk?[A-Z][A-Za-z0-9]*\b")
_TOKEN_PATTERNS: tuple[tuple[str, str, re.Pattern[str]], ...] = tuple(
    (
        old,
        new,
        re.compile(rf"(?:^|(?<=[a-z0-9])|(?<=^k)){re.escape(old)}(?=[A-Z0-9]|$)"),
    )
    for old, new in ACRONYM_MAP
)


def is_external_symbol(symbol: str) -> bool:
    return symbol.startswith(EXTERNAL_PREFIXES)


def normalize_identifier(symbol: str, *, include_c_abi: bool = False) -> tuple[str, list[str]]:
    """Normalize mixed-case acronym tokens inside one CamelCase/kCamelCase identifier."""
    if is_external_symbol(symbol):
        return symbol, []
    if not include_c_abi and symbol in C_ABI_SYMBOLS:
        return symbol, []
    updated = symbol
    matched_rules: list[str] = []
    for old, new, pat in _TOKEN_PATTERNS:
        updated, count = pat.subn(new, updated)
        if count:
            matched_rules.append(f"{old}->{new}")
    return updated, matched_rules


def transform_source(
    text: str, *, include_c_abi: bool = False
) -> tuple[str, Counter[str], dict[str, str], Counter[str]]:
    """Rewrite identifiers in code regions while skipping comments and literals."""
    rule_hits: Counter[str] = Counter()
    sym_map: dict[str, str] = {}
    skipped_c_abi: Counter[str] = Counter()
    parts: list[str] = []
    last = 0

    def rewrite_code(chunk: str) -> str:
        def repl(match: re.Match[str]) -> str:
            sym = match.group(0)
            if not include_c_abi and sym in C_ABI_SYMBOLS:
                skipped_c_abi[sym] += 1
                return sym
            new, rules = normalize_identifier(sym, include_c_abi=include_c_abi)
            if new != sym:
                sym_map[sym] = new
                for rule in rules:
                    rule_hits[rule] += 1
            return new

        return _IDENT_RE.sub(repl, chunk)

    for m in cb._LEX_NOISE.finditer(text):
        token = m.group(0)
        if token.startswith(("//", "/*", 'R"', '"', "'")):
            parts.append(rewrite_code(text[last : m.start()]))
            parts.append(token)
            last = m.end()
    parts.append(rewrite_code(text[last:]))
    return "".join(parts), rule_hits, sym_map, skipped_c_abi


def iter_cpp_paths(root: Path) -> list[str]:
    paths: list[str] = []
    for sub in ("src", "tests"):
        base = root / sub
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if p.is_file() and p.suffix in cb.SOURCE_SUFFIXES:
                paths.append(p.relative_to(root).as_posix())
    return paths


def collect_code_identifiers(text: str) -> set[str]:
    cleaned = cb._strip_comments_and_literals(text)
    return set(_IDENT_RE.findall(cleaned))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument(
        "--apply", action="store_true", help="Write edits to disk (default: dry-run)."
    )
    parser.add_argument(
        "--include-c-abi",
        action="store_true",
        help="Also rewrite stable extern 'C' ABI typedefs listed in C_ABI_SYMBOLS.",
    )
    parser.add_argument(
        "--audit-collisions",
        action="store_true",
        help="Print detailed collision report if any renamed symbol already exists.",
    )
    args = parser.parse_args(argv)

    root = args.root.resolve()
    paths = iter_cpp_paths(root)
    total_rule_hits: Counter[str] = Counter()
    total_skipped_c_abi: Counter[str] = Counter()
    files_by_rule: dict[str, set[str]] = defaultdict(set)
    sym_to_new: dict[str, str] = {}
    sym_files: dict[str, set[str]] = defaultdict(set)
    sym_counts: Counter[str] = Counter()
    all_existing_idents: set[str] = set()
    touched_by_dir: Counter[str] = Counter()
    touched_files = 0

    for rel in paths:
        full = root / rel
        original = full.read_text(encoding="utf-8", errors="ignore")
        all_existing_idents.update(collect_code_identifiers(original))
        updated, rule_hits, sym_map, skipped_c_abi = transform_source(
            original, include_c_abi=args.include_c_abi
        )
        total_skipped_c_abi.update(skipped_c_abi)
        if updated != original:
            touched_files += 1
            touched_by_dir[rel.split("/", 1)[0]] += 1
            total_rule_hits.update(rule_hits)
            for rule in rule_hits:
                files_by_rule[rule].add(rel)
            for old, new in sym_map.items():
                sym_to_new[old] = new
                sym_files[old].add(rel)
            cleaned = cb._strip_comments_and_literals(original)
            for m in _IDENT_RE.finditer(cleaned):
                sym = m.group(0)
                if sym in sym_map:
                    sym_counts[sym] += 1
            if args.apply:
                full.write_text(updated, encoding="utf-8")

    collisions = sorted((old, new) for old, new in sym_to_new.items() if new in all_existing_idents)

    mode = "APPLIED" if args.apply else "DRY-RUN"
    print(
        f"[{mode}] files_touched={touched_files} ({dict(touched_by_dir)}) "
        f"unique_symbols={len(sym_to_new)} total_occurrences={sum(sym_counts.values())} "
        f"rule_hits={sum(total_rule_hits.values())}"
    )
    for old, new in ACRONYM_MAP:
        key = f"{old}->{new}"
        syms = [
            s
            for s in sym_to_new
            if any(r == key for r in normalize_identifier(s, include_c_abi=args.include_c_abi)[1])
        ]
        occ = sum(sym_counts[s] for s in syms)
        print(
            f"  {key:14s}: {len(syms):3d} syms, {occ:4d} refs across {len(files_by_rule[key]):3d} files"
        )

    print(
        f"\nSkipped C ABI symbols ({len(total_skipped_c_abi)}): "
        f"{dict(sorted(total_skipped_c_abi.items()))}"
    )
    print(f"Collisions found: {len(collisions)}")
    if args.audit_collisions or collisions:
        for old, new in collisions:
            sample = ", ".join(sorted(sym_files[old])[:3])
            print(f"  COLLISION: {old} -> {new} (in {sample})")

    return 1 if collisions else 0


if __name__ == "__main__":
    raise SystemExit(main())
