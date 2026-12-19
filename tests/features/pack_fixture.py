"""Shared ZIP and mod-pack fixture writers for the Python test drivers."""

import zipfile
from collections.abc import Mapping
from pathlib import Path

SCRIPT = "scripts/plugin.luau"
THEME_FILE = "theme.toml"
MANIFEST = 'api_version = 1\nid = "zulu"\nname = "First theme"\ntheme = "theme.toml"\n'


def write_zip(
    path: Path,
    members: Mapping[str, str | bytes],
    compression: int = zipfile.ZIP_STORED,
) -> None:
    with zipfile.ZipFile(path, "w", compression=compression) as archive:
        for name, payload in members.items():
            archive.writestr(name, payload)


def write_pack(path: Path, manifest: str, **files: str) -> None:
    write_zip(path, {"mod.toml": manifest, **files})
