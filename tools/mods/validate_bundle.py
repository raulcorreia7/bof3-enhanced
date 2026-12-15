"""Validate selectable mod archives for distribution with Enhanced."""

import argparse
import re
import stat
import tomllib
import zipfile
from pathlib import Path

ARCHIVE_LIMIT = 64 * 1024 * 1024
PAYLOAD_LIMITS = {"theme": 64 * 1024, "profile": 64 * 1024}


def validate(path: Path) -> None:
    if path.is_symlink() or not path.is_file() or path.stat().st_size > ARCHIVE_LIMIT:
        raise ValueError("expected a regular PK4 file of at most 64 MiB")
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        if len(entries) > 1024 or sum(entry.file_size for entry in entries) > ARCHIVE_LIMIT:
            raise ValueError("archive exceeds the entry or uncompressed size limit")
        names = set()
        for entry in entries:
            name = entry.filename.rstrip("/")
            if (
                any(part in {"", ".", ".."} for part in name.split("/"))
                or any(char in name for char in "\\:\x00")
                or name in names
                or stat.S_ISLNK(entry.external_attr >> 16)
                or entry.compress_type not in {zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED}
                or entry.flag_bits & 1
            ):
                raise ValueError(f"unsupported archive entry {entry.filename!r}")
            names.add(name)

        document = read_text(archive, "mod.toml", 64 * 1024)
        manifest = tomllib.loads(document)
        if "api" not in manifest and len(document.encode()) > 4096:
            raise ValueError("oversized asset manifest")
        if "themes" in manifest:
            validate_theme_bundle(archive, manifest, path)
            if bad_entry := archive.testzip():
                raise ValueError(f"corrupt archive entry {bad_entry!r}")
            return
        validate_payload(archive, manifest, path)
        if bad_entry := archive.testzip():
            raise ValueError(f"corrupt archive entry {bad_entry!r}")


def validate_payload(archive: zipfile.ZipFile, manifest: dict, path: Path) -> None:
    pack_id = manifest.get("id")
    kind = manifest.keys() & (PAYLOAD_LIMITS.keys() | {"api"})
    if (
        type(manifest.get("api_version")) is not int
        or manifest["api_version"] != 1
        or not isinstance(pack_id, str)
        or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", pack_id)
        or pack_id.startswith("locale-")
        or path.name not in {f"{pack_id}.pk4", f"bof3-{pack_id}.pk4"}
        or len(kind) != 1
    ):
        raise ValueError("expected a v1 selectable mod whose ID matches the archive name")
    payload = kind.pop()
    allowed = {"api_version", "id", "name", "description", payload}
    if payload == "api":
        allowed.update(
            {
                "author",
                "version",
                "dependencies",
                "settings",
                "capabilities",
                "internals",
                "heap_mb",
                "interrupts",
            }
        )
        validate_scripts(archive, manifest)
    if payload == "theme":
        allowed.add("emblem")
    if manifest.keys() - allowed:
        raise ValueError("unsupported selectable mod manifest field")
    for key in ("id", "name", "description"):
        value = manifest.get(key, "" if key != "description" else None)
        if value is not None and (
            not isinstance(value, str) or not 1 <= len(value.encode()) <= 128
        ):
            raise ValueError(f"invalid {key} in mod.toml")
    if payload != "api":
        read_text(archive, manifest[payload], PAYLOAD_LIMITS[payload])
    if "emblem" in manifest:
        read_text(archive, manifest["emblem"], 256)


def validate_scripts(archive: zipfile.ZipFile, manifest: dict) -> None:
    if type(manifest["api"]) is not int or manifest["api"] != 1:
        raise ValueError("expected api = 1")
    files = [
        entry
        for entry in archive.infolist()
        if entry.filename.startswith("scripts/") and entry.filename.endswith(".luau")
    ]
    if not any(entry.filename in {"scripts/control.luau", "scripts/data.luau"} for entry in files):
        raise ValueError("missing script entry point")
    if len(files) > 128 or sum(entry.file_size for entry in files) > 2 * 1024 * 1024:
        raise ValueError("too many scripts or too much source")
    for entry in files:
        name = entry.filename.removeprefix("scripts/")
        if ".." in name or not re.fullmatch(r"[a-z0-9_./-]{1,128}", name):
            raise ValueError(f"invalid script path {name!r}")
        read_text(archive, entry.filename, 256 * 1024)


def validate_theme_bundle(archive: zipfile.ZipFile, manifest: dict, path: Path) -> None:
    """A themes bundle ships every stock palette in one archive."""
    entries = manifest.get("themes")
    if (
        type(manifest.get("api_version")) is not int
        or manifest["api_version"] != 1
        or manifest.get("id") != "themes"
        or path.name != "themes.pk4"
        or manifest.keys() - {"api_version", "id", "name", "description", "themes"}
        or not isinstance(entries, list)
        or not 1 <= len(entries) <= 32
    ):
        raise ValueError("expected a v1 themes bundle named themes.pk4")
    for key in ("id", "name", "description"):
        value = manifest.get(key, "" if key != "description" else None)
        if value is not None and (
            not isinstance(value, str) or not 1 <= len(value.encode()) <= 128
        ):
            raise ValueError(f"invalid {key} in mod.toml")
    seen = set()
    for entry in entries:
        if not isinstance(entry, dict) or entry.keys() - {"id", "name", "emblem"}:
            raise ValueError("unsupported themes bundle entry")
        theme_id = entry.get("id")
        if (
            not isinstance(theme_id, str)
            or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", theme_id)
            or theme_id in seen
            or not isinstance(entry.get("name"), str)
            or not 1 <= len(entry["name"].encode()) <= 128
        ):
            raise ValueError("invalid themes bundle entry")
        seen.add(theme_id)
        if "emblem" in entry and entry["emblem"] is not True:
            raise ValueError("invalid themes bundle entry")
        read_text(archive, f"assets/themes/{theme_id}.toml", PAYLOAD_LIMITS["theme"])
        if entry.get("emblem") is True:
            pixels = read_text(archive, f"assets/themes/{theme_id}.txt", 257)
            if not re.fullmatch(r"[0-3]{256}\n?", pixels):
                raise ValueError(f"invalid emblem for {theme_id}")


def read_text(archive: zipfile.ZipFile, entry: str, limit: int) -> str:
    if not isinstance(entry, str) or not 1 <= archive.getinfo(entry).file_size <= limit:
        raise ValueError(f"missing, empty or oversized entry {entry!r}")
    text = archive.read(entry).decode("utf-8")
    if "\x00" in text:
        raise ValueError(f"NUL in text entry {entry!r}")
    return text


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("packs", nargs="+", type=Path)
    packs = parser.parse_args().packs
    if len(packs) > 32:
        parser.error("the bundle exceeds the 32-pack discovery limit")
    for path in packs:
        try:
            validate(path)
        except (KeyError, OSError, ValueError, zipfile.BadZipFile) as error:
            parser.error(f"{path}: {error}")


if __name__ == "__main__":
    main()
