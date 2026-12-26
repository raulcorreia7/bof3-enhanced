#!/usr/bin/env python3
"""Localization extraction, validation, coverage, and .pk4 packaging CLI."""

from __future__ import annotations

import argparse
import os
import re
import sys
import tomllib
import zipfile
from datetime import UTC, datetime
from pathlib import Path

SCHEMA_VERSION = 1
MAX_CATALOG_BYTES = 16 * 1024 * 1024
MAX_FONT_BYTES = 8 * 1024 * 1024
MAX_KEY_BYTES = 256
MAX_VALUE_BYTES = 8192
MAX_TABLE_DEPTH = 8
DOMAIN_ROOTS = ("game", "master", "area")
KEY_RE = re.compile(r"^[a-z0-9._-]+$")
HEX_LINE_RE = re.compile(r"^([0-9A-Fa-f]{4,6}):([0-9A-Fa-f]{32}|[0-9A-Fa-f]{64})$")
MASTER_NAME_RE = re.compile(r'"([^"]+)"')
SETTING_SPEC_RE = re.compile(
    r'\.id\s*=\s*"([a-z0-9._-]+)".*?\.label\s*=\s*"((?:[^"\\]|\\.)*)".*?\.help\s*=\s*"((?:[^"\\]|\\.)*)"',
    re.DOTALL,
)


def _zip_date_time() -> tuple[int, int, int, int, int, int]:
    raw = os.environ.get("SOURCE_DATE_EPOCH")
    moment = None
    if raw:
        try:
            moment = datetime.fromtimestamp(int(raw), tz=UTC)
        except (ValueError, OverflowError, OSError):
            moment = None
    if moment is None:
        moment = datetime.now(tz=UTC)
    if moment.year < 1980:
        moment = moment.replace(year=1980, month=1, day=1, hour=0, minute=0, second=0)
    return (moment.year, moment.month, moment.day, moment.hour, moment.minute, moment.second)


def _is_unicode_scalar(cp: int) -> bool:
    return 0 <= cp <= 0x10FFFF and not (0xD800 <= cp <= 0xDFFF)


def _valid_key(key: str) -> bool:
    return bool(key) and len(key.encode("utf-8")) <= MAX_KEY_BYTES and bool(KEY_RE.match(key))


def _valid_value(value: str) -> bool:
    if not value or len(value.encode("utf-8")) > MAX_VALUE_BYTES:
        return False
    for ch in value:
        cp = ord(ch)
        if not _is_unicode_scalar(cp) or cp < 0x20 or (0x7F <= cp <= 0x9F):
            return False
    return True


def _flatten_table(
    table: dict[str, object], prefix: str, depth: int, out: dict[str, str], path: Path
) -> list[str]:
    if depth > MAX_TABLE_DEPTH:
        return [f"{path}: table nesting exceeds {MAX_TABLE_DEPTH}"]
    errors: list[str] = []
    for raw_key, value in table.items():
        full_key = f"{prefix}.{raw_key}" if prefix else raw_key
        if isinstance(value, dict):
            errors.extend(_flatten_table(value, full_key, depth + 1, out, path))
            continue
        if not isinstance(value, str):
            errors.append(f"{path}:{full_key}: expected string value")
            continue
        if not _valid_key(full_key):
            errors.append(f"{path}:{full_key}: invalid key")
            continue
        if not _valid_value(value):
            errors.append(f"{path}:{full_key}: invalid translation text")
            continue
        if full_key in out:
            errors.append(f"{path}:{full_key}: duplicate key")
            continue
        out[full_key] = value
    return errors


def load_catalog_file(path: Path) -> tuple[dict[str, str], list[str]]:
    """Parse one flat or nested TOML localization catalog."""
    raw = path.read_bytes()
    if len(raw) > MAX_CATALOG_BYTES:
        return {}, [f"{path}: exceeds {MAX_CATALOG_BYTES} bytes"]
    try:
        parsed = tomllib.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as exc:
        return {}, [f"{path}: {exc}"]
    version = parsed.get("version", parsed.get("schema", parsed.get("schema_version")))
    if version != SCHEMA_VERSION or isinstance(version, bool):
        return {}, [f"{path}: expected version = {SCHEMA_VERSION}"]
    entries: dict[str, str] = {}
    errors: list[str] = []
    found_any = False
    if "strings" in parsed:
        node = parsed["strings"]
        if not isinstance(node, dict):
            return {}, [f"{path}: [strings] must be a table"]
        found_any = True
        errors.extend(_flatten_table(node, "", 0, entries, path))
    for root in DOMAIN_ROOTS:
        if root not in parsed:
            continue
        node = parsed[root]
        if not isinstance(node, dict):
            return {}, [f"{path}: [{root}] must be a table"]
        found_any = True
        errors.extend(_flatten_table(node, root, 0, entries, path))
    if not found_any:
        errors.append(f"{path}: expected [strings], [game], [master], or [area] table")
    return entries, errors


def collect_toml_files(paths: list[Path]) -> list[Path]:
    files: list[Path] = []
    for item in paths:
        if item.is_dir():
            files.extend(sorted(p for p in item.rglob("*.toml") if p.is_file()))
        elif item.is_file():
            files.append(item)
    return files


def extract_markers(text: str) -> list[str] | None:
    """Extract ordered {CONTROL} markers, returning None on unbalanced braces."""
    markers: list[str] = []
    idx = 0
    while idx < len(text):
        start = text.find("{", idx)
        close = text.find("}", idx)
        if close != -1 and (start == -1 or close < start):
            return None
        if start == -1:
            break
        end = text.find("}", start + 1)
        nested = text.find("{", start + 1)
        if end == -1 or (nested != -1 and nested < end):
            return None
        markers.append(text[start : end + 1])
        idx = end + 1
    return markers


def is_name_key(key: str) -> bool:
    name_markers = (
        ".items.",
        ".vital-items.",
        ".weapons.",
        ".armor.",
        ".accessories.",
        ".abilities.",
        ".characters.",
        ".enemies.",
        "game.item.",
        "game.vital_item.",
        "game.weapon.",
        "game.armor.",
        "game.accessory.",
        "game.ability.",
        "game.character.",
        "game.enemy.",
    )
    return any(marker in key for marker in name_markers)


def is_trailing_end_only(original: str) -> bool:
    first = original.find("{")
    if first == -1:
        return False
    tail = original[first:]
    while tail:
        if not tail.startswith("{END}"):
            return False
        tail = tail[5:]
    return True


def validate_hex_font_bytes(raw: bytes, label: str = "font") -> tuple[set[int], list[str]]:
    if not raw or len(raw) > MAX_FONT_BYTES:
        return set(), [f"{label}: exceeds valid bounds (1..{MAX_FONT_BYTES} bytes)"]
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        return set(), [f"{label}: {exc}"]
    glyphs: set[int] = set()
    errors: list[str] = []
    for lineno, raw_line in enumerate(text.splitlines(), 1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        match = HEX_LINE_RE.match(line)
        if not match:
            errors.append(f"{label}:{lineno}: invalid Unifont HEX entry")
            continue
        cp = int(match.group(1), 16)
        if not _is_unicode_scalar(cp):
            errors.append(f"{label}:{lineno}: invalid Unicode scalar U+{cp:04X}")
            continue
        if cp in glyphs:
            errors.append(f"{label}:{lineno}: duplicate glyph U+{cp:04X}")
            continue
        glyphs.add(cp)
    return glyphs, errors


def validate_hex_font(path: Path) -> tuple[set[int], list[str]]:
    return validate_hex_font_bytes(path.read_bytes(), str(path))


def _needs_external_glyph(cp: int) -> bool:
    if 0x20 <= cp <= 0x7E:
        return False
    if 0xA0 <= cp <= 0x17F:
        return False
    if cp in (
        0x0218,
        0x0219,
        0x021A,
        0x021B,
        0x2013,
        0x2014,
        0x2022,
        0x2026,
        0x20AC,
        0x2190,
        0x2192,
    ):
        return False
    if 0x0391 <= cp <= 0x03C9 or 0x0401 <= cp <= 0x045F:
        return False
    return cp not in (0x3000, 0x3001, 0x3002, 0x300C, 0x300D, 0x30FB, 0x30FC, 0xFF1F)


def _validate_against_source(entries: dict[str, str], source_dir: Path) -> list[str]:
    source_entries: dict[str, str] = {}
    errors: list[str] = []
    for src_file in collect_toml_files([source_dir]):
        loaded, file_errors = load_catalog_file(src_file)
        errors.extend(file_errors)
        source_entries.update(loaded)
    for key, value in entries.items():
        if key not in source_entries:
            continue
        original = source_entries[key]
        if (
            is_name_key(key)
            and "{" not in value
            and "}" not in value
            and is_trailing_end_only(original)
        ):
            continue
        expected_markers = extract_markers(original)
        actual_markers = extract_markers(value)
        if actual_markers is None or actual_markers != expected_markers:
            errors.append(
                f"{key}: control marker mismatch (expected {expected_markers}, got {actual_markers})"
            )
    return errors


def _toml_quote(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def _unescape_cpp(value: str) -> str:
    return value.replace('\\"', '"').replace("\\\\", "\\")


def _parse_c_string_array(text: str, marker: str) -> list[str]:
    pos = text.find(marker)
    if pos == -1:
        return []
    brace_open = text.find("{", pos)
    brace_close = text.find("};", brace_open)
    if brace_open == -1 or brace_close == -1:
        return []
    body = text[brace_open + 1 : brace_close]
    return [_unescape_cpp(m.group(1)) for m in MASTER_NAME_RE.finditer(body)]


def cmd_validate(args: argparse.Namespace) -> int:
    files = collect_toml_files([Path(p) for p in args.paths])
    if not files:
        print("No TOML files found.", file=sys.stderr)
        return 1
    merged: dict[str, str] = {}
    errors: list[str] = []
    for path in files:
        loaded, file_errors = load_catalog_file(path)
        errors.extend(file_errors)
        for key, value in loaded.items():
            if key in merged:
                errors.append(f"{path}:{key}: duplicate key across files")
            else:
                merged[key] = value
    if args.source:
        errors.extend(_validate_against_source(merged, Path(args.source)))
    if args.font:
        glyphs, font_errors = validate_hex_font(Path(args.font))
        errors.extend(font_errors)
        missing = sorted(
            {
                ord(ch)
                for value in merged.values()
                for ch in value
                if _needs_external_glyph(ord(ch)) and ord(ch) not in glyphs
            }
        )
        if missing:
            preview = ", ".join(f"U+{cp:04X}" for cp in missing[:16])
            errors.append(f"{args.font}: missing {len(missing)} glyph(s): {preview}")
    for err in errors:
        print(f"error: {err}", file=sys.stderr)
    if errors:
        return 1
    print(f"Validated {len(merged)} string(s) across {len(files)} file(s).")
    return 0


def cmd_extract_overlay(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    strings: dict[str, str] = {}
    settings_dir = repo / "src/engine/settings"
    if settings_dir.is_dir():
        for cpp in sorted(settings_dir.glob("settings_*.cpp")):
            text = cpp.read_text(encoding="utf-8")
            for match in SETTING_SPEC_RE.finditer(text):
                sid, label, help_text = match.groups()
                label = _unescape_cpp(label).strip()
                help_text = _unescape_cpp(help_text).strip()
                if label and _valid_value(label):
                    strings[f"setting.{sid}.label"] = label
                if help_text and _valid_value(help_text):
                    strings[f"setting.{sid}.help"] = help_text
    masters: list[str] = []
    party_cpp = repo / "src/game/party/party_editor.cpp"
    if party_cpp.is_file():
        masters = _parse_c_string_array(party_cpp.read_text(encoding="utf-8"), "kMasterNames[")
    areas: list[str] = []
    dev_inc = repo / "src/game/dev/data_dev_room.inc"
    if dev_inc.is_file():
        areas = _parse_c_string_array(dev_inc.read_text(encoding="utf-8"), "kDevAreaNames[")

    lines = ["version = 1", "", "[strings]"]
    for key in sorted(strings):
        lines.append(f"{_toml_quote(key)} = {_toml_quote(strings[key])}")
    if masters:
        lines.extend(["", "[master]"])
        for idx, name in enumerate(masters):
            if name and _valid_value(name):
                lines.append(f"{_toml_quote(str(idx))} = {_toml_quote(name)}")
    if areas:
        lines.extend(["", "[area]"])
        for idx, name in enumerate(areas):
            if name and _valid_value(name):
                lines.append(f"{_toml_quote(str(idx))} = {_toml_quote(name)}")
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(
        f"Wrote {out_path}: {len(strings)} overlay string(s), "
        f"{len(masters)} master(s), {len(areas)} area(s)."
    )
    return 0


def _classify_family(key: str) -> str:
    for suffix, name in (
        (".dialogue.", "dialogue"),
        (".shared.", "shared"),
        (".items.", "items"),
        (".vital-items.", "vital-items"),
        (".weapons.", "weapons"),
        (".armor.", "armor"),
        (".accessories.", "accessories"),
        (".abilities.", "abilities"),
        (".characters.", "characters"),
        (".enemies.", "enemies"),
        (".credits.", "credits"),
    ):
        if suffix in key:
            return name
    if key.startswith("master."):
        return "masters"
    if key.startswith("area."):
        return "areas"
    return "overlay"


def cmd_coverage(args: argparse.Namespace) -> int:
    ref: dict[str, str] = {}
    trans: dict[str, str] = {}
    for path in collect_toml_files([Path(args.source)]):
        loaded, errs = load_catalog_file(path)
        if errs:
            print("\n".join(errs), file=sys.stderr)
            return 1
        ref.update(loaded)
    for path in collect_toml_files([Path(args.translation)]):
        loaded, errs = load_catalog_file(path)
        if errs:
            print("\n".join(errs), file=sys.stderr)
            return 1
        trans.update(loaded)
    totals: dict[str, int] = {}
    done: dict[str, int] = {}
    for key in ref:
        fam = _classify_family(key)
        totals[fam] = totals.get(fam, 0) + 1
        if key in trans:
            done[fam] = done.get(fam, 0) + 1
    print(f"{'family':<16} {'done':>6} {'total':>6} {'pct':>7}")
    for fam in sorted(totals):
        d = done.get(fam, 0)
        t = totals[fam]
        pct = (100.0 * d / t) if t else 0.0
        print(f"{fam:<16} {d:>6} {t:>6} {pct:>6.1f}%")
    overall_done = sum(done.values())
    overall_total = sum(totals.values())
    overall_pct = (100.0 * overall_done / overall_total) if overall_total else 0.0
    print(f"{'total':<16} {overall_done:>6} {overall_total:>6} {overall_pct:>6.1f}%")
    return 0


def cmd_pack(args: argparse.Namespace) -> int:
    input_dir = Path(args.input)
    toml_files = collect_toml_files([input_dir])
    if not toml_files:
        print(f"No TOML files found under {input_dir}.", file=sys.stderr)
        return 1
    validate_args = argparse.Namespace(
        paths=[str(input_dir)],
        source=args.source,
        font=args.font,
    )
    if cmd_validate(validate_args) != 0:
        return 1
    manifest_lines = [
        "api_version = 1",
        f"id = {_toml_quote(args.id)}",
        f"name = {_toml_quote(args.name)}",
        'localization = "assets/localization.toml"',
    ]
    if args.font:
        manifest_lines.append('font = "assets/localization.hex"')
    manifest_text = "\n".join(manifest_lines) + "\n"
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:

        def write_det(arcname: str, data: bytes) -> None:
            info = zipfile.ZipInfo(arcname, date_time=_zip_date_time())
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, data)

        write_det("mod.toml", manifest_text.encode("utf-8"))
        primary = input_dir / "localization.toml"
        if primary.is_file():
            write_det("assets/localization.toml", primary.read_bytes())
        else:
            write_det("assets/localization.toml", toml_files[0].read_bytes())
        for path in toml_files:
            if path == primary or (not primary.is_file() and path == toml_files[0]):
                continue
            rel = path.relative_to(input_dir).as_posix()
            write_det(f"assets/localizations/{rel}", path.read_bytes())
        if args.font:
            write_det("assets/localization.hex", Path(args.font).read_bytes())
    print(f"Packed {out_path} ({len(toml_files)} catalog file(s)).")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="BOF3 Enhanced localization tooling.")
    sub = parser.add_subparsers(dest="command", required=True)

    val = sub.add_parser(
        "validate", help="Validate TOML catalogs, control markers, and .hex fonts."
    )
    val.add_argument("paths", nargs="+", help="TOML files or directories to validate.")
    val.add_argument("--source", help="Reference export directory from --export-text.")
    val.add_argument("--font", help="Optional Unifont .hex bitmap font file.")
    val.set_defaults(func=cmd_validate)

    ext = sub.add_parser(
        "extract-overlay", help="Generate a starter overlay/master/area TOML template."
    )
    ext.add_argument("--repo", default=".", help="Repository root.")
    ext.add_argument("--out", required=True, help="Output TOML file path.")
    ext.set_defaults(func=cmd_extract_overlay)

    cov = sub.add_parser("coverage", help="Report translation coverage by text family.")
    cov.add_argument("--source", required=True, help="Reference catalog directory.")
    cov.add_argument("--translation", required=True, help="Translation catalog directory.")
    cov.set_defaults(func=cmd_coverage)

    pk = sub.add_parser(
        "pack", help="Validate and package a language directory into a .pk4 archive."
    )
    pk.add_argument("--id", required=True, help="Mod ID (for example, locale-pt-br).")
    pk.add_argument("--name", required=True, help="Display name (for example, Português (BR)).")
    pk.add_argument("--input", required=True, help="Directory with localization TOML files.")
    pk.add_argument("--out", required=True, help="Output .pk4 path.")
    pk.add_argument("--source", help="Optional reference export directory for marker checks.")
    pk.add_argument("--font", help="Optional Unifont .hex bitmap font file.")
    pk.set_defaults(func=cmd_pack)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
