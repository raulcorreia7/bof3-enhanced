"""Select language and mod packs for Enhanced and validate selectable mods."""

import argparse
import re
import stat
import tomllib
import zipfile
from pathlib import Path

PAYLOAD_FILES = {"theme", "profile", "ui_layout", "scaling_rules", "brightmaps", "mapping"}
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
    "dependencies",
    "priority",
}
SCRIPT_KEYS = {
    "api",
    "scripts",
    "settings",
    "capabilities",
    "internals",
    "heap_mb",
    "interrupts",
}


def _pack_files(directory: Path) -> list[Path]:
    # Match the runtime's per-stem preference when upgrading a pack directory.
    by_stem = {}
    for extension in (".pk4", ".zip"):
        for path in directory.glob(f"*{extension}"):
            if path.is_file() and not path.is_symlink():
                by_stem[path.stem] = path
    return sorted(by_stem.values())


def collect_locale_packs(directory: Path) -> list[Path]:
    locales = []
    for path in _pack_files(directory):
        if path.stem == "languages":
            return [path]
        if path.stem.startswith("bof3-locale-"):
            locales.append(path)
    return locales


def collect_mod_packs(directory: Path) -> list[Path]:
    return [
        path
        for path in _pack_files(directory)
        if path.stem != "languages" and not path.stem.startswith("bof3-locale-")
    ]


def validate(path: Path) -> None:
    if path.is_symlink() or not path.is_file():
        raise ValueError("expected a regular ZIP pack file")
    with zipfile.ZipFile(path) as archive:
        entries = {}
        for entry in archive.infolist():
            name = re.sub(r"\.?;[0-9]+$", "", entry.filename.rstrip("/")).lower()
            if (
                any(part in {"", ".", ".."} for part in name.split("/"))
                or any(char in name for char in "\\:\x00")
                or name in entries
                or stat.S_ISLNK(entry.external_attr >> 16)
                or entry.compress_type not in {zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED}
                or entry.flag_bits & 1
            ):
                raise ValueError(f"unsupported archive entry {entry.filename!r}")
            entries[name] = entry

        document = read_text(archive, "mod.toml")
        manifest = tomllib.loads(document)
        _check_identity(manifest, path)
        _check_contents(archive, manifest, entries)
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


def _check_order(manifest: dict) -> None:
    if type(manifest.get("priority", 0)) is not int:
        raise ValueError("priority must be an integer")
    dependencies = manifest.get("dependencies", [])
    if not isinstance(dependencies, list) or not all(
        isinstance(dep, str) and re.fullmatch(r"(?:[?!~] )?[a-z0-9]+(?:-[a-z0-9]+)*", dep)
        for dep in dependencies
    ):
        raise ValueError("invalid mod dependencies")


def _check_manifest_metadata(manifest: dict) -> None:
    _check_order(manifest)
    for key in BOOL_PAYLOAD_KEYS:
        if key in manifest and manifest[key] is not True:
            raise ValueError(f"expected {key} = true when present")
    if "default_enabled" in manifest and manifest["default_enabled"] is not True:
        raise ValueError("expected default_enabled = true when present")
    for key in ("id", "name", "description", "version", "author", "category", "min_engine_version"):
        value = manifest.get(key)
        if value is not None and (
            not isinstance(value, str)
            or not value
            or any(ord(char) < 32 or ord(char) == 127 for char in value)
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


UI_ASSET = re.compile(
    r"(?:assets/)?fonts/ui(?:_bold)?\.(?:ttf|otf)|"
    r"ui/(?:font_page|cursor_hand|buttons/(?:circle|cross|square|triangle)|"
    r"icons/(?:8x8/(?:[0-9]|1[0-9]|2[0-2])|16x16/(?:[0-9]|1[0-9]|20)))\.(?:ktx2|png|webp)"
)
PRESENTATION_ASSET = re.compile(
    r"assets/(?:materials/(?:[^/]+/)*[^/]+\.mat\.toml|"
    r"spells/(?:[^/]+/)*[^/]+\.vfx\.toml|lighting/(?:[^/]+/)*[^/]+\.toml|"
    r"(?:textures|sprites|materials)/(?:[^/]+/)*[^/]+\.(?:png|webp|ktx2|rgba))"
)
LEGACY_TEXTURE = re.compile(
    r"media/(?:materials/render\.toml|"
    r"(?:render|sprite_extensions|brightmaps|coverage|items|normals|orm|emissive)/.+)"
)


def _check_implicit_assets(
    archive: zipfile.ZipFile, entries: dict[str, zipfile.ZipInfo], textures: bool
) -> bool:
    has_ui = has_presentation = has_legacy = False
    for name, entry in entries.items():
        if entry.is_dir():
            continue
        if not PRESENTATION_ASSET.fullmatch(name):
            has_ui |= bool(entry.file_size and UI_ASSET.fullmatch(name))
            has_legacy |= bool(LEGACY_TEXTURE.fullmatch(name))
            continue
        if not entry.file_size:
            raise ValueError(f"empty presentation asset {entry.filename!r}")
        if name.endswith(".toml"):
            schema = tomllib.loads(read_text(archive, entry.filename)).get("schema")
            if type(schema) is not int or schema != 1:
                raise ValueError(f"expected schema = 1 in {entry.filename!r}")
        has_presentation = True
    if has_presentation and has_legacy and not textures:
        raise ValueError("mixed presentation and legacy textures require textures = true")
    if textures and not (has_presentation or has_legacy):
        raise ValueError("textures = true requires presentation or legacy texture assets")
    return has_ui or has_presentation


def _check_identity(manifest: dict, path: Path) -> None:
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


def _check_contents(
    archive: zipfile.ZipFile, manifest: dict, entries: dict[str, zipfile.ZipInfo]
) -> None:
    has_scripts = "api" in manifest or manifest.get("scripts") is True
    active_bools = {key for key in BOOL_PAYLOAD_KEYS if manifest.get(key) is True}
    active_files = {key for key in PAYLOAD_FILES if key in manifest}
    has_assets = _check_implicit_assets(archive, entries, "textures" in active_bools)
    if not (
        has_scripts or active_bools or active_files or has_assets or manifest.get("dependencies")
    ):
        raise ValueError(
            "expected at least one payload (scripts, textures, movie, media, assets, theme, or profile)"
        )

    allowed = COMMON_KEYS | PAYLOAD_FILES | BOOL_PAYLOAD_KEYS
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
        read_text(archive, manifest[key])
    if "emblem" in manifest and len(read_text(archive, manifest["emblem"]).encode()) != 256:
        raise ValueError("expected a 16 by 16 emblem")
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
    for entry in files:
        name = entry.filename.removeprefix("scripts/")
        if ".." in name or not re.fullmatch(r"[a-z0-9_./-]+", name):
            raise ValueError(f"invalid script path {name!r}")
        read_text(archive, entry.filename)


def read_text(archive: zipfile.ZipFile, entry: str) -> str:
    if not isinstance(entry, str) or not archive.getinfo(entry).file_size:
        raise ValueError(f"missing or empty entry {entry!r}")
    text = archive.read(entry).decode("utf-8")
    if "\x00" in text:
        raise ValueError(f"NUL in text entry {entry!r}")
    return text


def _collect(directory: Path, kind: str) -> list[Path]:
    if not directory.is_dir():
        raise ValueError(f"expected a pack directory at {directory}")
    select = collect_locale_packs if kind == "languages" else collect_mod_packs
    packs = select(directory)
    if not packs:
        raise ValueError(f"no {kind} packs in {directory}")
    return packs


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--collect", choices=("languages", "mods"), help="List packs in a directory"
    )
    parser.add_argument("packs", nargs="+", type=Path)
    args = parser.parse_args()
    if args.collect and len(args.packs) != 1:
        parser.error("--collect expects one pack directory")
    path = args.packs[0]
    try:
        packs = _collect(path, args.collect) if args.collect else args.packs
        for path in packs:
            if args.collect != "languages":
                validate(path)
        if args.collect:
            print(*(pack.as_posix() for pack in packs), sep="\n")
    except (KeyError, OSError, ValueError, zipfile.BadZipFile) as error:
        parser.error(f"{path}: {error}")


if __name__ == "__main__":
    main()
