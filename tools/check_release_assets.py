"""Reject optional 60fps opening movie packs and video assets from release archives."""

from __future__ import annotations

import argparse
import io
import posixpath
import re
import struct
import sys
import tarfile
import tomllib
import zipfile
from pathlib import Path

FORBIDDEN_PACK_PREFIXES = ("opening-60fps", "bof3-opening-60fps")
FORBIDDEN_PK4_PREFIXES = FORBIDDEN_PACK_PREFIXES
PACK_EXTENSIONS = (".zip", ".pk4")
FORBIDDEN_DISC_EXTENSIONS = (".bin", ".cue", ".iso", ".emi")
PE_MACHINE_AMD64 = 0x8664
PE32_PLUS_MAGIC = 0x020B
FORBIDDEN_PE_DLL_RE = re.compile(
    r"^(lib(stdc\+\+|gcc_s|winpthread)|libssp|SDL3|zlib1)[^ ]*\.dll$",
    re.IGNORECASE,
)


def _normalize(name: str) -> str:
    return posixpath.normpath(name.replace("\\", "/")).lstrip("./").lower()


def is_forbidden_asset_name(name: str) -> bool:
    """Return True if an archive entry path names an opening movie pack or video stream."""
    norm = _normalize(name)
    base = posixpath.basename(norm)
    if base.endswith(PACK_EXTENSIONS) and any(
        base.startswith(prefix) for prefix in FORBIDDEN_PACK_PREFIXES
    ):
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
                if member.name.lower().endswith(PACK_EXTENSIONS):
                    extracted = archive.extractfile(member)
                    if extracted is not None:
                        violations.extend(
                            f"{path.name}:{hit}"
                            for hit in check_pk4_bytes(extracted.read(), member.name)
                        )
        return violations

    if lower.endswith((".zip", ".apk")):
        if is_forbidden_asset_name(path.name):
            violations.append(f"{path.name}: forbidden opening movie pack filename")
        with zipfile.ZipFile(path, "r") as archive:
            for info in archive.infolist():
                if info.is_dir():
                    continue
                if is_forbidden_asset_name(info.filename):
                    violations.append(f"{path.name}:{info.filename}")
                if info.filename.lower().endswith(PACK_EXTENSIONS):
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
        if entry.suffix.lower() in PACK_EXTENSIONS:
            violations.extend(
                f"{path.name}/{hit}" for hit in check_pk4_bytes(entry.read_bytes(), rel)
            )
    return violations


def _rva_to_offset(
    rva: int, sections: list[tuple[int, int, int, int]], file_len: int
) -> int | None:
    for virtual_addr, _virtual_size, raw_ptr, raw_size in sections:
        if virtual_addr <= rva < virtual_addr + raw_size:
            offset = raw_ptr + (rva - virtual_addr)
            if offset < file_len:
                return offset
    return None


def _parse_pe_headers(data: bytes, label: str) -> tuple[int, list[tuple[int, int, int, int]]] | str:
    """Validate PE32+ x86-64 headers and return (import_rva, sections) or an error string."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return f"{label}: not a valid PE binary (missing MZ header)"

    (e_lfanew,) = struct.unpack_from("<I", data, 0x3C)
    if e_lfanew + 24 > len(data) or data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        return f"{label}: not a valid PE binary (missing PE signature)"

    coff_off = e_lfanew + 4
    machine, num_sections, _, _, _, size_of_opt_header, _ = struct.unpack_from(
        "<HHIIIHH", data, coff_off
    )
    if machine != PE_MACHINE_AMD64:
        return (
            f"{label}: expected Windows x86-64 PE machine 0x{PE_MACHINE_AMD64:04x}, "
            f"got 0x{machine:04x}"
        )

    opt_off = coff_off + 20
    if size_of_opt_header < 112 or opt_off + size_of_opt_header > len(data):
        return f"{label}: truncated or invalid PE32+ optional header"

    (opt_magic,) = struct.unpack_from("<H", data, opt_off)
    if opt_magic != PE32_PLUS_MAGIC:
        return (
            f"{label}: expected PE32+ optional header magic 0x{PE32_PLUS_MAGIC:04x}, "
            f"got 0x{opt_magic:04x}"
        )

    (num_rva_and_sizes,) = struct.unpack_from("<I", data, opt_off + 108)
    import_rva = 0
    if num_rva_and_sizes > 1 and size_of_opt_header >= 128:
        import_rva, _import_size = struct.unpack_from("<II", data, opt_off + 120)

    sec_off = opt_off + size_of_opt_header
    if sec_off + num_sections * 40 > len(data):
        return f"{label}: truncated PE section table"

    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        s_off = sec_off + i * 40
        virtual_size, virtual_addr, raw_size, raw_ptr = struct.unpack_from("<IIII", data, s_off + 8)
        sections.append((virtual_addr, virtual_size, raw_ptr, raw_size))
    return import_rva, sections


def _check_pe_import_dll(
    data: bytes,
    name_rva: int,
    sections: list[tuple[int, int, int, int]],
    label: str,
) -> str | None:
    name_off = _rva_to_offset(name_rva, sections, len(data))
    if name_off is None:
        return f"{label}: unmapped PE import DLL name RVA 0x{name_rva:x}"
    end = data.find(b"\x00", name_off, min(len(data), name_off + 512))
    if end == -1:
        return f"{label}: unterminated PE import DLL name at 0x{name_off:x}"
    dll_name = data[name_off:end].decode("ascii", errors="replace")
    if FORBIDDEN_PE_DLL_RE.match(dll_name):
        return f"{label}: depends on unbundled DLL {dll_name}"
    return None


def verify_pe_bytes(data: bytes, label: str) -> list[str]:
    """Verify a PE32+ x86-64 binary's COFF architecture and imported DLL names."""
    parsed = _parse_pe_headers(data, label)
    if isinstance(parsed, str):
        return [parsed]
    import_rva, sections = parsed
    if import_rva == 0:
        return []

    desc_off = _rva_to_offset(import_rva, sections, len(data))
    if desc_off is None:
        return [f"{label}: unmapped PE import directory RVA 0x{import_rva:x}"]

    violations: list[str] = []
    while desc_off + 20 <= len(data):
        descriptor = struct.unpack_from("<IIIII", data, desc_off)
        if descriptor == (0, 0, 0, 0, 0):
            break
        name_rva = descriptor[3]
        if name_rva != 0:
            violation = _check_pe_import_dll(data, name_rva, sections, label)
            if violation is not None:
                violations.append(violation)
        desc_off += 20
    return violations


def verify_pe_binary(path: Path) -> list[str]:
    """Verify a PE32+ x86-64 binary on disk."""
    return verify_pe_bytes(path.read_bytes(), path.name)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check-pe",
        action="store_true",
        help="Verify PE32+ x86-64 architecture and imported DLLs instead of release archives",
    )
    parser.add_argument("archives", nargs="+", type=Path)
    args = parser.parse_args(argv)
    all_violations: list[str] = []
    if args.check_pe:
        for target in args.archives:
            try:
                all_violations.extend(verify_pe_binary(target))
            except OSError as error:
                print(f"{target}: {error}", file=sys.stderr)
                return 1
        if all_violations:
            print("PE32+ verification failed:", file=sys.stderr)
            for item in all_violations:
                print(f"  - {item}", file=sys.stderr)
            return 1
        return 0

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
