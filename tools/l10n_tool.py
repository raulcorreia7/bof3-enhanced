#!/usr/bin/env python3
"""Localization extraction, validation, coverage, and .zip pack CLI."""

from __future__ import annotations

import argparse
import csv
import json
import os
import re
import struct
import sys
import tomllib
import zipfile
from collections import Counter
from collections.abc import Collection
from dataclasses import dataclass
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
PRINTF_SPEC_RE = re.compile(
    r"%([-+#0]*)(\*|\d+)?(?:\.(\*|\d+))?(hh|h|ll|l|j|z|t|L)?([diuoxXfFeEgGaAcspn])"
)
CPP_STRING = r'"(?:[^"\\]|\\.)*"'
CPP_TEXT = rf"((?:{CPP_STRING}\s*)+)"
STRING_RE = re.compile(CPP_STRING)
SETTING_ID_RE = re.compile(r'\.id\s*=\s*"([a-z0-9._-]+)"')
SETTING_FIELD_RE = re.compile(rf"\.(label|help|menu_help)\s*=\s*{CPP_TEXT}")
CHOICE_TABLE_RE = re.compile(r"array<ChoiceOption,\s*\d+>\s+(\w+)\s*=\s*\{\{(.*?)\}\};", re.DOTALL)
CHOICE_RE = re.compile(rf'\{{\s*"([a-z0-9._-]+)"\s*,\s*{CPP_TEXT},')
UI_FIELD_RE = re.compile(
    rf'"((?:tab|submenu)\.[a-z0-9._-]+\.(?:label|help))"\s*,\s*(?:\.(?:title|help)\s*=\s*)?{CPP_TEXT}'
)
UI_TEXT_RE = re.compile(rf'(?:\.Text|(?<!::)\bLocalize)\(\s*"([a-z0-9._-]+)"\s*,\s*{CPP_TEXT}\)')
UI_HINT_RE = re.compile(rf'\{{\s*{CPP_TEXT},\s*"(menu\.hint\.[a-z0-9._-]+)"\s*\}}')
SERIAL_RE = re.compile(r"\b((?:SLUS|SLES|SLPS|ULUS|ULES|ULJM)[-_]?\d{5})\b", re.IGNORECASE)
REGION_TOKEN_RE = re.compile(
    r"(?:^|[^A-Z0-9])(ZH[-_]CN|ZH[-_]TW|DE|FR|ES|IT|JP|UK|US)(?:$|[^A-Z0-9])"
)

REGION_DEFAULT_LANG: dict[str, str] = {
    "US": "en",
    "UK": "en",
    "DE": "de-DE",
    "FR": "fr-FR",
    "ES": "es-ES",
    "IT": "it-IT",
    "JP": "ja-JP",
    "ZH-CN": "zh-CN",
    "ZH-TW": "zh-TW",
}

REGION_DISPLAY_NAME: dict[str, str] = {
    "en": "English (Imported)",
    "de-DE": "Deutsch (Imported)",
    "fr-FR": "Français (Imported)",
    "es-ES": "Español (Imported)",
    "it-IT": "Italiano (Imported)",
    "ja-JP": "日本語 (Imported)",
    "zh-CN": "简体中文 (Imported)",
    "zh-TW": "繁體中文 (Imported)",
}

SERIAL_TO_REGION: dict[str, str] = {
    "SLUS-00422": "US",
    "SLES-01304": "UK",
    "SLES-01305": "FR",
    "SLES-01306": "DE",
    "SLES-01307": "ES",
    "SLES-01308": "IT",
    "SLPS-00990": "JP",
    "ULUS-10065": "US",
    "ULES-00193": "UK",
    "ULJM-05029": "JP",
}

REGION_ENCODINGS: dict[str, tuple[str, ...]] = {
    "US": ("utf-8-sig", "cp1252"),
    "UK": ("utf-8-sig", "cp1252"),
    "DE": ("utf-8-sig", "cp1252"),
    "FR": ("utf-8-sig", "cp1252"),
    "ES": ("utf-8-sig", "cp1252"),
    "IT": ("utf-8-sig", "cp1252"),
    "JP": ("utf-8-sig", "cp932", "shift_jis"),
    "ZH-CN": ("utf-8-sig", "gb18030", "cp936"),
    "ZH-TW": ("utf-8-sig", "big5", "cp950"),
}


@dataclass(frozen=True)
class DiscInfo:
    serial: str
    region: str
    format_name: str
    emi_files: tuple[str, ...]


def _zip_date_time() -> tuple[int, int, int, int, int, int]:
    raw = os.environ.get("SOURCE_DATE_EPOCH")
    moment = None
    if raw:
        try:
            moment = datetime.fromtimestamp(int(raw), tz=UTC)
        except (ValueError, OverflowError, OSError):
            moment = None
    if moment is None:
        moment = datetime(1980, 1, 1, tzinfo=UTC)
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


def extract_printf_specifiers(text: str) -> list[str]:
    """Extract ordered printf % conversion specifiers, skipping {CONTROL} markers and %%."""
    specifiers: list[str] = []
    idx = 0
    length = len(text)
    while idx < length:
        if text[idx] == "{":
            close = text.find("}", idx + 1)
            if close == -1:
                break
            idx = close + 1
            continue
        if text[idx] != "%":
            idx += 1
            continue
        if idx + 1 < length and text[idx + 1] == "%":
            idx += 2
            continue
        match = PRINTF_SPEC_RE.match(text, idx)
        if match:
            specifiers.append(match.group(0))
            idx = match.end()
        else:
            idx += 1
    return specifiers


def _validate_printf_parity(key: str, original: str, translated: str) -> str | None:
    expected = extract_printf_specifiers(original)
    actual = extract_printf_specifiers(translated)
    if expected != actual:
        return f"{key}: printf specifier mismatch expected={expected} got={actual}"
    return None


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
        printf_err = _validate_printf_parity(key, original, value)
        if printf_err:
            errors.append(printf_err)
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


def _cpp_text(value: str) -> str:
    return "".join(json.loads(m.group()) for m in STRING_RE.finditer(value)).strip()


def _extract_settings(text: str, strings: dict[str, str]) -> None:
    choices = dict(CHOICE_TABLE_RE.findall(text))
    parts = SETTING_ID_RE.split(text)
    for sid, block in zip(parts[1::2], parts[2::2], strict=True):
        if re.search(r"\.menu_page\s*=\s*SettingPage::None\b", block):
            continue
        fields = dict(SETTING_FIELD_RE.findall(block))
        for field in ("label", "help"):
            name = "menu_help" if field == "help" and "menu_help" in fields else field
            value = _cpp_text(fields.get(name, ""))
            if _valid_value(value):
                strings[f"setting.{sid}.{field}"] = value
        table = re.search(r"\.choices\s*=\s*(\w+)", block)
        if table:
            for token, label in CHOICE_RE.findall(choices.get(table[1], "")):
                value = _cpp_text(label)
                if _valid_value(value):
                    strings[f"setting.{sid}.choice.{token}"] = value


def _add_group(strings: dict[str, str], title: str) -> None:
    strings["group." + re.sub(r"[^a-z0-9]+", "_", title.lower())] = title


def _extract_menu(text: str, strings: dict[str, str]) -> None:
    for title in re.findall(r'\.Group\(\s*"([^"]+)"', text):
        _add_group(strings, title)
    for pattern in (UI_FIELD_RE, UI_TEXT_RE):
        for key, literal in pattern.findall(text):
            value = _cpp_text(literal)
            if _valid_value(value):
                strings[key] = value
    for literal, key in UI_HINT_RE.findall(text):
        strings[key] = _cpp_text(literal)


def _parse_c_string_array(text: str, marker: str) -> list[str]:
    pos = text.find(marker)
    if pos == -1:
        return []
    brace_open = text.find("{", pos)
    brace_close = text.find("};", brace_open)
    if brace_open == -1 or brace_close == -1:
        return []
    body = text[brace_open + 1 : brace_close]
    return [json.loads(m.group()) for m in STRING_RE.finditer(body)]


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
    for cpp in sorted(settings_dir.glob("settings_*.cpp")):
        _extract_settings(cpp.read_text(encoding="utf-8"), strings)
    metadata = settings_dir / "settings_meta.cpp"
    if metadata.is_file():
        for title in re.findall(
            r'\{"[a-z0-9._]+",\s*"(?!display\.)[a-z0-9._]+",\s*"([^"]+)"',
            metadata.read_text(encoding="utf-8"),
        ):
            _add_group(strings, title)
        _add_group(strings, "Other")
    for cpp in sorted((repo / "src/engine/ui").rglob("*.cpp")):
        _extract_menu(cpp.read_text(encoding="utf-8"), strings)
    masters: list[str] = []
    party_cpp = repo / "src/games/bof3/party/party_editor.cpp"
    if party_cpp.is_file():
        masters = _parse_c_string_array(party_cpp.read_text(encoding="utf-8"), "kMasterNames[")
    areas: list[str] = []
    dev_inc = repo / "src/games/bof3/dev/data_dev_room.inc"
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
        (".item.", "items"),
        (".vital_item.", "vital-items"),
        (".weapon.", "weapons"),
        (".accessory.", "accessories"),
        (".ability.", "abilities"),
        (".character.", "characters"),
        (".enemy.", "enemies"),
        (".save_title.", "save-title"),
        (".save-title.", "save-title"),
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


def _physical_tables(source: Path) -> set[str]:
    # A disc export includes a second copy of the same records under physical table IDs.
    report = source / "coverage.tsv"
    if not report.is_file():
        return set()
    with report.open(encoding="utf-8-sig") as stream:
        return {row["table"] for row in csv.DictReader(stream, delimiter="\t") if row.get("table")}


def _coverage_keys(root: Path, excluded: Collection[str] = ()) -> set[str]:
    keys: set[str] = set()
    for path in collect_toml_files([root]):
        if path.parent == root and path.stem in excluded:
            continue
        loaded, errs = load_catalog_file(path)
        if errs:
            raise ValueError("\n".join(errs))
        keys.update(loaded)
    return keys


def cmd_coverage(args: argparse.Namespace) -> int:
    source = Path(args.source)
    try:
        ref = _coverage_keys(source, _physical_tables(source))
        trans = _coverage_keys(Path(args.translation))
    except ValueError as exc:
        print(exc, file=sys.stderr)
        return 1
    totals: Counter[str] = Counter()
    done: Counter[str] = Counter()
    for key in ref:
        fam = _classify_family(key)
        totals[fam] += 1
        if key in trans:
            done[fam] += 1
    print(f"{'family':<16} {'done':>6} {'total':>6} {'pct':>7}")
    done["total"] = done.total()
    for family, total in [*sorted(totals.items()), ("total", len(ref))]:
        count = done[family]
        pct = 100.0 * count / total if total else 0.0
        print(f"{family:<16} {count:>6} {total:>6} {pct:>6.1f}%")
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


def _normalize_serial(raw: str) -> str:
    clean = raw.upper().replace("_", "-")
    if "-" not in clean and len(clean) == 9:
        return f"{clean[:4]}-{clean[4:]}"
    return clean


def _validate_control_parity(key: str, original: str, translated: str) -> str | None:
    orig_codes = extract_markers(original)
    trans_codes = extract_markers(translated)
    if orig_codes is None or trans_codes is None:
        return f"{key}: unbalanced '{{' or '}}' in control marker"
    if is_name_key(key) and not trans_codes and is_trailing_end_only(original):
        return None
    if orig_codes != trans_codes:
        return f"{key}: control-code mismatch expected={orig_codes} got={trans_codes}"
    return None


def _decode_bytes(raw: bytes, region: str, encoding_override: str | None) -> str:
    candidates = (
        (encoding_override,)
        if encoding_override
        else REGION_ENCODINGS.get(region, ("utf-8-sig", "cp1252"))
    )
    last_error: Exception | None = None
    for enc in candidates:
        try:
            return raw.decode(enc)
        except (UnicodeDecodeError, LookupError) as exc:
            last_error = exc
    raise ValueError(f"could not decode text using {candidates}: {last_error}")


def _read_sector_payload(handle, lba: int, sector_size: int, user_offset: int) -> bytes:
    handle.seek(lba * sector_size + user_offset)
    data = handle.read(2048)
    if len(data) != 2048:
        raise ValueError(f"truncated disc sector at LBA {lba}")
    return data


def _detect_iso_layout(handle) -> tuple[int, int, str]:
    handle.seek(0)
    head = handle.read(16)
    raw_sync = b"\x00" + b"\xff" * 10 + b"\x00"
    if head.startswith(raw_sync):
        return (2352, 24, "PS1 Mode2/2352")
    return (2048, 0, "ISO9660/2048")


def _walk_iso_dir(
    handle,
    lba: int,
    size: int,
    sector_size: int,
    user_offset: int,
    prefix: str,
    out: list[str],
    depth: int = 0,
) -> None:
    if depth > 6 or size <= 0 or size > 4 * 1024 * 1024:
        return
    remaining = size
    cur_lba = lba
    buf = bytearray()
    while remaining > 0:
        chunk = _read_sector_payload(handle, cur_lba, sector_size, user_offset)
        take = min(2048, remaining)
        buf.extend(chunk[:take])
        remaining -= take
        cur_lba += 1
    pos = 0
    while pos < len(buf):
        rec_len = buf[pos]
        if rec_len == 0:
            next_block = ((pos // 2048) + 1) * 2048
            if next_block <= pos:
                break
            pos = next_block
            continue
        if pos + rec_len > len(buf) or rec_len < 34:
            break
        extent_lba = struct.unpack_from("<I", buf, pos + 2)[0]
        data_len = struct.unpack_from("<I", buf, pos + 10)[0]
        flags = buf[pos + 25]
        name_len = buf[pos + 32]
        raw_name = bytes(buf[pos + 33 : pos + 33 + name_len])
        pos += rec_len
        if raw_name in (b"\x00", b"\x01"):
            continue
        name = raw_name.decode("ascii", errors="ignore").split(";", 1)[0]
        rel = f"{prefix}/{name}" if prefix else name
        if flags & 0x02:
            _walk_iso_dir(
                handle, extent_lba, data_len, sector_size, user_offset, rel, out, depth + 1
            )
        else:
            out.append(rel)


def inspect_disc_image(disc_path: Path) -> DiscInfo:
    """Inspect a user-supplied PS1/PSP ISO or BIN disc image using stdlib only."""
    with disc_path.open("rb") as handle:
        sector_size, user_offset, format_name = _detect_iso_layout(handle)
        pvd = _read_sector_payload(handle, 16, sector_size, user_offset)
        if pvd[1:6] != b"CD001":
            raise ValueError(f"{disc_path}: missing ISO9660 primary volume descriptor")
        root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
        root_len = struct.unpack_from("<I", pvd, 156 + 10)[0]
        files: list[str] = []
        _walk_iso_dir(handle, root_lba, root_len, sector_size, user_offset, "", files)
    serial = ""
    for candidate in (disc_path.stem, *files):
        match = SERIAL_RE.search(candidate)
        if match:
            serial = _normalize_serial(match.group(1))
            break
    region = SERIAL_TO_REGION.get(serial, "")
    if not region:
        upper = disc_path.name.upper()
        for code in REGION_DEFAULT_LANG:
            if code in upper:
                region = code
                break
    emi_files = tuple(sorted(f for f in files if f.upper().endswith(".EMI")))
    return DiscInfo(serial=serial, region=region, format_name=format_name, emi_files=emi_files)


def _normalize_entry_key(raw_key: str, default_prefix: str) -> str:
    cleaned = raw_key.strip().lower().replace("/", ".").replace(" ", "_")
    cleaned = re.sub(r"[^a-z0-9._-]", "", cleaned)
    if "." in cleaned or not default_prefix:
        return cleaned
    return f"{default_prefix}.{cleaned}"


def _load_kv_file(
    path: Path, region: str, encoding_override: str | None, out: dict[str, str]
) -> list[str]:
    try:
        text = _decode_bytes(path.read_bytes(), region, encoding_override)
    except ValueError as exc:
        return [f"{path}: {exc}"]
    stem = _normalize_entry_key(path.stem, "")
    prefix = f"game.{stem}" if stem else ""
    errors: list[str] = []
    for line_no, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith(("#", ";", "//", "[")):
            continue
        if "\t" in line:
            k_raw, v_raw = line.split("\t", 1)
        elif "=" in line:
            k_raw, v_raw = line.split("=", 1)
        else:
            continue
        key = _normalize_entry_key(k_raw, prefix)
        value = v_raw.strip()
        if len(value) >= 2 and value[0] == '"' and value[-1] == '"':
            value = value[1:-1].replace('\\"', '"').replace("\\\\", "\\")
        if not _valid_key(key):
            errors.append(f"{path}:{line_no}: invalid key {key!r}")
            continue
        if not _valid_value(value):
            errors.append(f"{path}:{line_no}: invalid value for {key}")
            continue
        out[key] = value
    return errors


def _load_json_file(
    path: Path, region: str, encoding_override: str | None, out: dict[str, str]
) -> list[str]:
    try:
        text = _decode_bytes(path.read_bytes(), region, encoding_override)
        parsed = json.loads(text)
    except (ValueError, json.JSONDecodeError) as exc:
        return [f"{path}: {exc}"]
    if not isinstance(parsed, dict):
        return [f"{path}: expected top-level JSON object"]
    loaded: dict[str, str] = {}
    errors = _flatten_table(parsed, "", 0, loaded, path)
    out.update(loaded)
    return errors


def load_source_entries(
    source: Path, region: str, encoding_override: str | None
) -> tuple[dict[str, str], list[str]]:
    """Load entries from a TOML/JSON/TSV/TXT/CFG directory or single file."""
    entries: dict[str, str] = {}
    errors: list[str] = []
    files = [source]
    if source.is_dir():
        files = sorted(p for p in source.rglob("*") if p.name != "coverage.tsv" and p.is_file())
    for path in files:
        suffix = path.suffix.lower()
        if suffix == ".toml":
            loaded, file_errors = load_catalog_file(path)
            entries.update(loaded)
            errors.extend(file_errors)
        elif suffix == ".json":
            errors.extend(_load_json_file(path, region, encoding_override, entries))
        elif suffix in (".tsv", ".txt", ".cfg", ".ini"):
            errors.extend(_load_kv_file(path, region, encoding_override, entries))
    return entries, errors


def _render_catalog_toml(entries: dict[str, str], title: str) -> bytes:
    lines = ["version = 1", f"# {title}", "", "[strings]"]
    for key in sorted(entries):
        lines.append(f"{_toml_quote(key)} = {_toml_quote(entries[key])}")
    return ("\n".join(lines) + "\n").encode("utf-8")


def _partition_entries(entries: dict[str, str]) -> tuple[dict[str, str], dict[str, dict[str, str]]]:
    ui_entries: dict[str, str] = {}
    modular: dict[str, dict[str, str]] = {}
    for key, value in entries.items():
        if key.startswith("game.item.") or key.startswith("game.vital_item."):
            modular.setdefault("items.toml", {})[key] = value
        elif key.startswith(("game.weapon.", "game.armor.", "game.accessory.")):
            modular.setdefault("equipment.toml", {})[key] = value
        elif key.startswith("game.ability."):
            modular.setdefault("abilities.toml", {})[key] = value
        elif key.startswith("game.character."):
            modular.setdefault("characters.toml", {})[key] = value
        elif key.startswith("game.enemy."):
            modular.setdefault("enemies.toml", {})[key] = value
        elif key.startswith("master."):
            modular.setdefault("masters.toml", {})[key] = value
        elif key.startswith("area."):
            modular.setdefault("areas.toml", {})[key] = value
        elif key.startswith("game.shared."):
            modular.setdefault("battle_messages.toml", {})[key] = value
        elif key.startswith("game.save_title."):
            modular.setdefault("save_title.toml", {})[key] = value
        elif key.startswith("game.credits."):
            modular.setdefault("credits.toml", {})[key] = value
        elif key.startswith("game.dialogue."):
            # A single stable path works with pinned mount readers that cannot enumerate directories.
            modular.setdefault("dialogue.toml", {})[key] = value
        else:
            ui_entries[key] = value
    return ui_entries, modular


def _write_deterministic_zip(out_path: Path, files: list[tuple[str, bytes]]) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    stamp = _zip_date_time()
    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(files, key=lambda item: item[0]):
            info = zipfile.ZipInfo(name, date_time=stamp)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            archive.writestr(info, data)


def _infer_region(source: Path, requested: str | None) -> str:
    if requested:
        return requested.upper()
    for part in (source.stem, source.name):
        match = REGION_TOKEN_RE.search(part.upper())
        if match:
            return match.group(1).replace("_", "-")
    return "US"


def _validate_reference(entries: dict[str, str], ref_entries: dict[str, str]) -> list[str]:
    mismatches: list[str] = []
    for key, value in sorted(entries.items()):
        if key in ref_entries:
            mismatch = _validate_control_parity(key, ref_entries[key], value)
            if mismatch:
                mismatches.append(mismatch)
            printf_mismatch = _validate_printf_parity(key, ref_entries[key], value)
            if printf_mismatch:
                mismatches.append(printf_mismatch)
    return mismatches


def _handle_disc_source(source: Path, args: argparse.Namespace) -> int:
    try:
        info = inspect_disc_image(source)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    region = args.region.upper() if args.region else (info.region or "US")
    print(
        f"Detected disc: serial={info.serial or 'unknown'} region={region} "
        f"format={info.format_name} emi_files={len(info.emi_files)}"
    )
    print(
        "Note: raw disc images are inspected for metadata only. To build a local language pack "
        "from your own copy, export US text privately with "
        "`bof3-enhanced --disc <disc> --export-text <dir>` or supply user-extracted regional "
        "TOML/JSON/TSV/TXT text to `tools/l10n_tool.py import --source <extracted-dir>`. "
        "Keep extracted retail text private and never commit or redistribute it.",
        file=sys.stderr,
    )
    return 0 if args.validate_only else 1


def _print_errors(errors: list[str]) -> int:
    for err in errors[:50]:
        print(f"error: {err}", file=sys.stderr)
    return 1


def _write_locale_pack(
    out_path: Path,
    pack_id: str,
    pack_name: str,
    lang: str,
    entries: dict[str, str],
    font_bytes: bytes | None,
) -> None:
    ui_entries, modular = _partition_entries(entries)
    manifest_lines = [
        f"id = {_toml_quote(pack_id)}",
        f"name = {_toml_quote(pack_name)}",
        'version = "1.0.0"',
        "api_version = 1",
        'localization = "assets/localization.toml"',
    ]
    if font_bytes is not None:
        manifest_lines.append('font = "assets/localization.hex"')
    manifest = "\n".join(manifest_lines) + "\n"
    pack_files: list[tuple[str, bytes]] = [
        ("mod.toml", manifest.encode("utf-8")),
        ("assets/localization.toml", _render_catalog_toml(ui_entries or {}, f"BOF3 locale {lang}")),
    ]
    for rel_name, table_entries in sorted(modular.items()):
        pack_files.append(
            (
                f"assets/localizations/{rel_name}",
                _render_catalog_toml(table_entries, f"{lang} {rel_name}"),
            )
        )
    if font_bytes is not None:
        pack_files.append(("assets/localization.hex", font_bytes))
    _write_deterministic_zip(out_path, pack_files)


def _load_import_entries(
    source: Path, region: str, args: argparse.Namespace
) -> tuple[dict[str, str], list[str]]:
    entries, errors = load_source_entries(source, region, args.encoding)
    if errors:
        return {}, errors
    if not entries:
        return {}, [f"no translatable entries found in {source}"]
    if not args.reference:
        if args.changes_only:
            return {}, ["--changes-only requires --reference"]
        return entries, []

    try:
        reference, errors = load_source_entries(Path(args.reference), "US", "utf-8-sig")
    except OSError as exc:
        return {}, [f"reference {exc}"]
    if errors:
        return {}, [f"reference {err}" for err in errors]
    if not reference:
        return {}, [f"no reference entries found in {args.reference}"]
    if args.changes_only:
        entries = {key: value for key, value in entries.items() if reference.get(key) != value}
        if not entries:
            return {}, ["No entries differ from the reference"]
    return entries, _validate_reference(entries, reference)


def cmd_import(args: argparse.Namespace) -> int:
    source = Path(args.source)
    if not source.exists():
        print(f"error: source path not found: {source}", file=sys.stderr)
        return 2
    if source.is_file() and source.suffix.lower() in (".bin", ".iso"):
        return _handle_disc_source(source, args)

    region = _infer_region(source, args.region)
    entries, errors = _load_import_entries(source, region, args)
    if errors:
        return _print_errors(errors)

    font_bytes: bytes | None = None
    if args.font:
        font_bytes = Path(args.font).read_bytes()
        _, font_errors = validate_hex_font_bytes(font_bytes)
        if font_errors:
            return _print_errors(font_errors)

    lang = args.lang or REGION_DEFAULT_LANG.get(region, "en")
    pack_id = f"locale-{lang.lower()}"
    if args.validate_only:
        print(f"Validated {len(entries)} entries for {pack_id} (region={region}).")
        return 0

    pack_name = args.name or REGION_DISPLAY_NAME.get(lang, f"{lang} (Imported)")
    out_path = Path(args.out) if args.out else Path(f"bof3-{pack_id}.zip")
    _write_locale_pack(out_path, pack_id, pack_name, lang, entries, font_bytes)
    print(f"Packed {len(entries)} entries into {out_path} ({pack_id}).")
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
        "pack", help="Validate and package a language directory into a .zip archive."
    )
    pk.add_argument("--id", required=True, help="Mod ID (for example, locale-pt-br).")
    pk.add_argument("--name", required=True, help="Display name (for example, Português (BR)).")
    pk.add_argument("--input", required=True, help="Directory with localization TOML files.")
    pk.add_argument("--out", required=True, help="Output .zip path.")
    pk.add_argument("--source", help="Optional reference export directory for marker checks.")
    pk.add_argument("--font", help="Optional Unifont .hex bitmap font file.")
    pk.set_defaults(func=cmd_pack)

    imp = sub.add_parser(
        "import",
        help="Validate raw disc metadata or pack user-extracted regional text into a .zip locale pack.",
    )
    _add_import_arguments(imp)
    return parser


def _add_import_arguments(imp: argparse.ArgumentParser) -> None:
    imp.add_argument(
        "--source",
        required=True,
        help="User-extracted text dir/file to pack, or a regional .bin/.iso image for --validate-only inspection",
    )
    imp.add_argument(
        "--region",
        choices=sorted(REGION_DEFAULT_LANG),
        help="Official region override (US, UK, DE, FR, ES, IT, JP, ZH-CN, ZH-TW)",
    )
    imp.add_argument("--lang", help="Target BCP-47 locale tag (e.g. de-DE, fr-FR, zh-CN)")
    imp.add_argument("--name", help="Display name written to mod.toml")
    imp.add_argument(
        "--encoding", help="Override source text encoding (utf-8-sig, cp936, big5, cp932, cp1252)"
    )
    imp.add_argument(
        "--reference", help="Reference US exported TOML directory for control-code parity checks"
    )
    imp.add_argument(
        "--changes-only",
        action="store_true",
        help="Exclude unchanged entries from a copy of --reference",
    )
    imp.add_argument("--font", help="Optional Unifont .hex bitmap font to bundle")
    imp.add_argument("--out", help="Output .zip path (default: bof3-locale-<lang>.zip)")
    imp.add_argument(
        "--validate-only", action="store_true", help="Validate inputs without writing a .zip"
    )
    imp.set_defaults(func=cmd_import)


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
