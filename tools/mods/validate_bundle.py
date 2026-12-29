"""Validate selectable mod archives for distribution with Enhanced."""

import argparse
import re
import stat
import tomllib
import zipfile
from pathlib import Path

ARCHIVE_LIMIT = 256 * 1024 * 1024
PAYLOAD_LIMITS = {
    "theme": 64 * 1024,
    "profile": 64 * 1024,
    "ui_layout": 64 * 1024,
    "brightmaps": 64 * 1024,
    "mapping": 64 * 1024,
}
BOOL_PAYLOAD_KEYS = {"scripts", "textures", "movie", "media"}
COMMON_KEYS = {
    "schema",
    "api_version",
    "id",
    "name",
    "description",
    "version",
    "author",
    "category",
    "min_engine_version",
    "default_enabled",
}
SCRIPT_KEYS = {
    "api",
    "scripts",
    "dependencies",
    "settings",
    "capabilities",
    "internals",
    "heap_mb",
    "interrupts",
}


def validate(path: Path) -> None:
    if path.is_symlink() or not path.is_file() or path.stat().st_size > ARCHIVE_LIMIT:
        raise ValueError("expected a regular ZIP pack file of at most 256 MiB")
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
        has_scripts = "api" in manifest or manifest.get("scripts") is True
        if not has_scripts and len(document.encode()) > 4096:
            raise ValueError("oversized asset manifest")
        validate_payload(archive, manifest, path)
        if bad_entry := archive.testzip():
            raise ValueError(f"corrupt archive entry {bad_entry!r}")


def _check_base_version(manifest: dict) -> None:
    has_schema = "schema" in manifest
    has_api_version = "api_version" in manifest
    if not has_schema and not has_api_version:
        raise ValueError("expected schema = 1 (or api_version = 1)")
    if has_schema and (type(manifest["schema"]) is not int or manifest["schema"] != 1):
        raise ValueError("expected schema = 1")
    if has_api_version and (
        type(manifest["api_version"]) is not int or manifest["api_version"] != 1
    ):
        raise ValueError("expected api_version = 1")


def _check_manifest_metadata(manifest: dict) -> None:
    for key in BOOL_PAYLOAD_KEYS:
        if key in manifest and manifest[key] is not True:
            raise ValueError(f"expected {key} = true when present")
    if "default_enabled" in manifest and manifest["default_enabled"] is not True:
        raise ValueError("expected default_enabled = true when present")
    for key in ("id", "name", "description", "version", "author", "category", "min_engine_version"):
        value = manifest.get(key)
        if value is not None and (
            not isinstance(value, str) or not 1 <= len(value.encode()) <= 128
        ):
            raise ValueError(f"invalid {key} in mod.toml")


def _check_movie_entries(archive: zipfile.ZipFile) -> None:
    movies = [
        entry
        for entry in archive.infolist()
        if entry.filename.startswith("media/movies/") and entry.filename.endswith(".mpg")
    ]
    if not movies:
        raise ValueError("movie = true pack must include media/movies/*.mpg")


def validate_payload(archive: zipfile.ZipFile, manifest: dict, path: Path) -> None:
    _check_base_version(manifest)
    pack_id = manifest.get("id")
    if (
        not isinstance(pack_id, str)
        or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", pack_id)
        or pack_id.startswith("locale-")
        or path.name
        not in {
            f"{pack_id}.zip",
            f"bof3-{pack_id}.zip",
            f"{pack_id}.pk4",
            f"bof3-{pack_id}.pk4",
        }
    ):
        raise ValueError("expected a v1 selectable mod whose ID matches the archive name")

    has_scripts = "api" in manifest or manifest.get("scripts") is True
    active_bools = {key for key in BOOL_PAYLOAD_KEYS if manifest.get(key) is True}
    active_files = {key for key in PAYLOAD_LIMITS if key in manifest}
    if not has_scripts and not active_bools and not active_files:
        raise ValueError(
            "expected at least one payload (scripts, textures, movie, media, theme, or profile)"
        )

    allowed = COMMON_KEYS | set(PAYLOAD_LIMITS) | BOOL_PAYLOAD_KEYS
    if has_scripts:
        allowed |= SCRIPT_KEYS
    if "theme" in active_files:
        allowed.add("emblem")
    if manifest.keys() - allowed:
        raise ValueError("unsupported selectable mod manifest field")

    _check_manifest_metadata(manifest)

    if has_scripts:
        validate_scripts(archive, manifest)
    for key in active_files:
        read_text(archive, manifest[key], PAYLOAD_LIMITS[key])
    if "emblem" in manifest:
        read_text(archive, manifest["emblem"], 256)
    if manifest.get("movie") is True:
        _check_movie_entries(archive)


def validate_scripts(archive: zipfile.ZipFile, manifest: dict) -> None:
    if "api" in manifest and (type(manifest["api"]) is not int or manifest["api"] != 1):
        raise ValueError("expected api = 1")
    files = [
        entry
        for entry in archive.infolist()
        if entry.filename.startswith("scripts/") and entry.filename.endswith(".luau")
    ]
    if not any(
        entry.filename
        in {
            "scripts/control.luau",
            "scripts/mod.luau",
            "scripts/data.luau",
            "scripts/data-updates.luau",
            "scripts/data-final-fixes.luau",
        }
        for entry in files
    ):
        raise ValueError("missing script entry point")
    if len(files) > 128 or sum(entry.file_size for entry in files) > 2 * 1024 * 1024:
        raise ValueError("too many scripts or too much source")
    for entry in files:
        name = entry.filename.removeprefix("scripts/")
        if ".." in name or not re.fullmatch(r"[a-z0-9_./-]{1,128}", name):
            raise ValueError(f"invalid script path {name!r}")
        read_text(archive, entry.filename, 256 * 1024)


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
