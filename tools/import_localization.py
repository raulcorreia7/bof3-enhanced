#!/usr/bin/env python3
"""Import user-supplied regional BOF3 disc or PC-port text into a .pk4 locale pack.

Pure Python standard library implementation (no Pillow/PIL or third-party packages).
Reads only user-supplied local files at runtime and never embeds copyrighted game text.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import struct
import sys
import tomllib
import zipfile
from dataclasses import dataclass
from datetime import UTC, datetime
from pathlib import Path

SCHEMA_VERSION = 1
MAX_KEY_BYTES = 256
MAX_VALUE_BYTES = 8192
MAX_FONT_BYTES = 8 * 1024 * 1024
KEY_RE = re.compile(r"^[a-z0-9._-]+$")
MARKER_RE = re.compile(r"\{[^{}]*\}")
HEX_LINE_RE = re.compile(r"^([0-9A-Fa-f]{4,6}):([0-9A-Fa-f]{32}|[0-9A-Fa-f]{64})$")
SERIAL_RE = re.compile(r"\b((?:SLUS|SLES|SLPS|ULUS|ULES|ULJM)[-_]?\d{5})\b", re.IGNORECASE)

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

DOMAIN_ROOTS = ("game", "master", "area")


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
        moment = datetime.now(tz=UTC)
    if moment.year < 1980:
        moment = moment.replace(year=1980, month=1, day=1, hour=0, minute=0, second=0)
    return (moment.year, moment.month, moment.day, moment.hour, moment.minute, moment.second)


def _normalize_serial(raw: str) -> str:
    clean = raw.upper().replace("_", "-")
    if "-" not in clean and len(clean) == 9:
        return f"{clean[:4]}-{clean[4:]}"
    return clean


def _is_valid_key(key: str) -> bool:
    return bool(key) and len(key.encode("utf-8")) <= MAX_KEY_BYTES and bool(KEY_RE.match(key))


def _is_valid_value(value: str) -> bool:
    if not value or len(value.encode("utf-8")) > MAX_VALUE_BYTES:
        return False
    for ch in value:
        cp = ord(ch)
        if cp < 0x20 or (0x7F <= cp <= 0x9F) or (0xD800 <= cp <= 0xDFFF):
            return False
    return True


def extract_control_codes(text: str) -> list[str]:
    """Return ordered {TOKEN} control markers in text, or raise ValueError if unbalanced."""
    markers: list[str] = []
    depth = 0
    start = -1
    for idx, ch in enumerate(text):
        if ch == "{":
            if depth != 0:
                raise ValueError("nested '{' in control marker")
            depth = 1
            start = idx
        elif ch == "}":
            if depth != 1:
                raise ValueError("unmatched '}' in control marker")
            markers.append(text[start : idx + 1])
            depth = 0
    if depth != 0:
        raise ValueError("unterminated '{' in control marker")
    return markers


def _is_trailing_end_only(original: str) -> bool:
    first = original.find("{")
    if first == -1:
        return False
    tail = original[first:]
    while tail:
        if not tail.startswith("{END}"):
            return False
        tail = tail[len("{END}") :]
    return True


def validate_control_parity(key: str, original: str, translated: str) -> str | None:
    """Validate strict control-code order and operand parity for one translated entry."""
    try:
        orig_codes = extract_control_codes(original)
        trans_codes = extract_control_codes(translated)
    except ValueError as exc:
        return f"{key}: {exc}"
    if not trans_codes and _is_trailing_end_only(original):
        return None
    if orig_codes != trans_codes:
        return f"{key}: control-code mismatch expected={orig_codes} got={trans_codes}"
    return None


def _flatten_toml(table: dict[str, object], prefix: str, out: dict[str, str]) -> list[str]:
    errors: list[str] = []
    for raw_key, value in table.items():
        full_key = f"{prefix}.{raw_key}" if prefix else raw_key
        if isinstance(value, dict):
            errors.extend(_flatten_toml(value, full_key, out))
            continue
        if not isinstance(value, str):
            errors.append(f"{full_key}: expected string value")
            continue
        if not _is_valid_key(full_key):
            errors.append(f"{full_key}: invalid key")
            continue
        if not _is_valid_value(value):
            errors.append(f"{full_key}: invalid translation value")
            continue
        out[full_key] = value
    return errors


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


def _load_toml_file(path: Path, out: dict[str, str]) -> list[str]:
    try:
        parsed = tomllib.loads(path.read_bytes().decode("utf-8"))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as exc:
        return [f"{path}: {exc}"]
    version = parsed.get("version", parsed.get("schema", parsed.get("schema_version")))
    if version != SCHEMA_VERSION or isinstance(version, bool):
        return [f"{path}: expected version = {SCHEMA_VERSION}"]
    errors: list[str] = []
    if isinstance(parsed.get("strings"), dict):
        errors.extend(_flatten_toml(parsed["strings"], "", out))
    for root in DOMAIN_ROOTS:
        if isinstance(parsed.get(root), dict):
            errors.extend(_flatten_toml(parsed[root], root, out))
    return errors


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
        if not _is_valid_key(key):
            errors.append(f"{path}:{line_no}: invalid key {key!r}")
            continue
        if not _is_valid_value(value):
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
    return _flatten_toml(parsed, "", out)


def load_source_entries(
    source: Path, region: str, encoding_override: str | None
) -> tuple[dict[str, str], list[str]]:
    """Load entries from a TOML/JSON/TSV/TXT/CFG directory or single file."""
    entries: dict[str, str] = {}
    errors: list[str] = []
    files = sorted(p for p in source.rglob("*") if p.is_file()) if source.is_dir() else [source]
    for path in files:
        suffix = path.suffix.lower()
        if suffix == ".toml":
            errors.extend(_load_toml_file(path, entries))
        elif suffix == ".json":
            errors.extend(_load_json_file(path, region, encoding_override, entries))
        elif suffix in (".tsv", ".txt", ".cfg", ".ini"):
            errors.extend(_load_kv_file(path, region, encoding_override, entries))
    return entries, errors


def validate_hex_font(font_bytes: bytes) -> list[str]:
    if not font_bytes or len(font_bytes) > MAX_FONT_BYTES:
        return [f"font exceeds valid bounds (1..{MAX_FONT_BYTES} bytes)"]
    seen: set[int] = set()
    errors: list[str] = []
    for line_no, raw in enumerate(
        font_bytes.decode("ascii", errors="strict").splitlines(), start=1
    ):
        if not raw or raw.startswith("#"):
            continue
        match = HEX_LINE_RE.fullmatch(raw)
        if not match:
            errors.append(f"font line {line_no}: invalid hex glyph format")
            continue
        cp = int(match.group(1), 16)
        if cp > 0x10FFFF or 0xD800 <= cp <= 0xDFFF or cp in seen:
            errors.append(f"font line {line_no}: invalid or duplicate codepoint U+{cp:04X}")
            continue
        seen.add(cp)
    return errors


def _toml_quote(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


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
        elif key.startswith("game.credits."):
            modular.setdefault("credits.toml", {})[key] = value
        elif key.startswith("game.dialogue."):
            parts = key.split(".")
            area = parts[2] if len(parts) > 3 else "misc"
            modular.setdefault(f"dialogue-{area}.toml", {})[key] = value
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
    upper = str(source).upper()
    for candidate in ("ZH-CN", "ZH-TW", "DE", "FR", "ES", "IT", "JP", "UK", "US"):
        if candidate in upper:
            return candidate
    return "US"


def _validate_reference(entries: dict[str, str], reference: str) -> list[str]:
    ref_entries, ref_errors = load_source_entries(Path(reference), "US", "utf-8-sig")
    if ref_errors:
        return [f"reference {err}" for err in ref_errors]
    mismatches: list[str] = []
    for key, value in sorted(entries.items()):
        if key in ref_entries:
            mismatch = validate_control_parity(key, ref_entries[key], value)
            if mismatch:
                mismatches.append(mismatch)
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
        "Note: raw disc images require extracted TOML/text via --export-text (US) "
        "or a regional extraction tool before packing translations.",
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
    manifest = (
        f'id = "{pack_id}"\n'
        f'name = "{pack_name}"\n'
        'version = "1.0.0"\n'
        "api_version = 1\n"
        f'language = "{lang}"\n'
    )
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


def build_pack(args: argparse.Namespace) -> int:
    source = Path(args.source)
    if not source.exists():
        print(f"error: source path not found: {source}", file=sys.stderr)
        return 2
    if source.is_file() and source.suffix.lower() in (".bin", ".iso"):
        return _handle_disc_source(source, args)

    region = _infer_region(source, args.region)
    lang = args.lang or REGION_DEFAULT_LANG.get(region, "en")
    pack_id = f"locale-{lang.lower()}"
    pack_name = args.name or REGION_DISPLAY_NAME.get(lang, f"{lang} (Imported)")

    entries, errors = load_source_entries(source, region, args.encoding)
    if errors:
        return _print_errors(errors)
    if not entries:
        print(f"error: no translatable entries found in {source}", file=sys.stderr)
        return 1
    if args.reference:
        ref_issues = _validate_reference(entries, args.reference)
        if ref_issues:
            return _print_errors(ref_issues)

    font_bytes: bytes | None = None
    if args.font:
        font_bytes = Path(args.font).read_bytes()
        font_errors = validate_hex_font(font_bytes)
        if font_errors:
            return _print_errors(font_errors)

    if args.validate_only:
        print(f"Validated {len(entries)} entries for {pack_id} (region={region}).")
        return 0

    out_path = Path(args.out) if args.out else Path(f"bof3-{pack_id}.pk4")
    _write_locale_pack(out_path, pack_id, pack_name, lang, entries, font_bytes)
    print(f"Packed {len(entries)} entries into {out_path} ({pack_id}).")
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Import user-supplied regional BOF3 disc/PC-port text into a .pk4 locale pack."
    )
    parser.add_argument(
        "--source", required=True, help="Regional disc image (.bin/.iso) or extracted text dir/file"
    )
    parser.add_argument(
        "--region",
        choices=sorted(REGION_DEFAULT_LANG),
        help="Official region override (US, UK, DE, FR, ES, IT, JP, ZH-CN, ZH-TW)",
    )
    parser.add_argument("--lang", help="Target BCP-47 locale tag (e.g. de-DE, fr-FR, zh-CN)")
    parser.add_argument("--name", help="Display name written to mod.toml")
    parser.add_argument(
        "--encoding", help="Override source text encoding (utf-8-sig, cp936, big5, cp932, cp1252)"
    )
    parser.add_argument(
        "--reference", help="Reference US exported TOML directory for control-code parity checks"
    )
    parser.add_argument("--font", help="Optional Unifont .hex bitmap font to bundle")
    parser.add_argument("--out", help="Output .pk4 path (default: bof3-locale-<lang>.pk4)")
    parser.add_argument(
        "--validate-only", action="store_true", help="Validate inputs without writing a .pk4"
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    return build_pack(parse_args(argv))


if __name__ == "__main__":
    raise SystemExit(main())
