"""Reject optional 60fps opening movie packs and video assets from release archives."""

from __future__ import annotations

import argparse
import io
import posixpath
import sys
import tarfile
import tomllib
import zipfile
from pathlib import Path

FORBIDDEN_PK4_PREFIXES = ("opening-60fps", "bof3-opening-60fps")
FORBIDDEN_DISC_EXTENSIONS = (".bin", ".cue", ".iso", ".emi")


def _normalize(name: str) -> str:
    return posixpath.normpath(name.replace("\\", "/")).lstrip("./").lower()


def is_forbidden_asset_name(name: str) -> bool:
    """Return True if an archive entry path names an opening movie pack or video stream."""
    norm = _normalize(name)
    base = posixpath.basename(norm)
    if base.endswith(".pk4") and any(base.startswith(prefix) for prefix in FORBIDDEN_PK4_PREFIXES):
        return True
    if base.startswith("opening-") and base.endswith(".mpg"):
        return True
    return "/media/movies/" in f"/{norm}" and base.endswith(".mpg")


def is_forbidden_disc_name(name: str) -> bool:
    """Return True if a path names a retail disc image or game archive."""
    norm = _normalize(name)
    return posixpath.basename(norm).endswith(FORBIDDEN_DISC_EXTENSIONS)


def check_pk4_bytes(data: bytes, label: str) -> list[str]:
    """Return human-readable violations for a PK4 payload embedded in a release archive."""
    violations: list[str] = []
    if is_forbidden_asset_name(label):
        violations.append(f"{label}: forbidden opening movie pack filename")
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as pack:
            for member in pack.namelist():
                if is_forbidden_asset_name(member):
                    violations.append(f"{label}!{member}: forbidden opening movie video asset")
            if "mod.toml" in pack.namelist():
                raw = pack.read("mod.toml")
                if len(raw) <= 64 * 1024:
                    manifest = tomllib.loads(raw.decode("utf-8", errors="replace"))
                    if manifest.get("movie") is True:
                        violations.append(f"{label}!mod.toml: forbidden movie = true pack")
    except (zipfile.BadZipFile, tomllib.TOMLDecodeError):
        pass
    return violations


def check_pk4_file(path: Path) -> list[str]:
    """Return human-readable violations for a standalone PK4 file on disk."""
    return check_pk4_bytes(path.read_bytes(), path.name)


def verify_archive(path: Path) -> list[str]:
    """Inspect a .tar.gz, .tgz, .zip, .apk, or .pk4 archive for forbidden opening movie assets."""
    violations: list[str] = []
    lower = path.name.lower()
    if lower.endswith(".pk4"):
        return check_pk4_file(path)

    if lower.endswith((".tar.gz", ".tgz")):
        with tarfile.open(path, "r:*") as archive:
            for member in archive.getmembers():
                if not member.isfile():
                    continue
                if is_forbidden_asset_name(member.name):
                    violations.append(f"{path.name}:{member.name}")
                if member.name.lower().endswith(".pk4"):
                    extracted = archive.extractfile(member)
                    if extracted is not None:
                        violations.extend(
                            f"{path.name}:{hit}"
                            for hit in check_pk4_bytes(extracted.read(), member.name)
                        )
        return violations

    if lower.endswith((".zip", ".apk")):
        with zipfile.ZipFile(path, "r") as archive:
            for info in archive.infolist():
                if info.is_dir():
                    continue
                if is_forbidden_asset_name(info.filename):
                    violations.append(f"{path.name}:{info.filename}")
                if info.filename.lower().endswith(".pk4"):
                    violations.extend(
                        f"{path.name}:{hit}"
                        for hit in check_pk4_bytes(archive.read(info), info.filename)
                    )
        return violations

    raise ValueError(f"Unsupported archive format: {path}")


def verify_directory(path: Path) -> list[str]:
    """Inspect a directory (such as web/) for forbidden movie assets or retail disc images."""
    violations: list[str] = []
    for entry in sorted(path.rglob("*")):
        if not entry.is_file():
            continue
        rel = entry.relative_to(path).as_posix()
        if is_forbidden_asset_name(rel):
            violations.append(f"{path.name}/{rel}: forbidden opening movie asset")
        if is_forbidden_disc_name(rel):
            violations.append(f"{path.name}/{rel}: forbidden retail disc image")
        if entry.suffix.lower() == ".pk4":
            violations.extend(
                f"{path.name}/{hit}" for hit in check_pk4_bytes(entry.read_bytes(), rel)
            )
    return violations


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", nargs="+", type=Path)
    args = parser.parse_args(argv)
    all_violations: list[str] = []
    for archive in args.archives:
        try:
            if archive.is_dir():
                all_violations.extend(verify_directory(archive))
            else:
                all_violations.extend(verify_archive(archive))
        except (OSError, ValueError, tarfile.TarError, zipfile.BadZipFile) as error:
            print(f"{archive}: {error}", file=sys.stderr)
            return 1
    if all_violations:
        print("Forbidden optional opening movie assets found in release archive:", file=sys.stderr)
        for item in all_violations:
            print(f"  - {item}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
