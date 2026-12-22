#!/usr/bin/env python3
"""Recompress a release .tar.gz or .zip archive with the strongest level for its format.

CPack's archiver does not expose compression levels on every supported CMake version.
The archive members, ordering and timestamps are preserved; only the compressed stream is
rewritten when the result is smaller. Fixed gzip metadata keeps release outputs reproducible.
"""

from __future__ import annotations

import argparse
import gzip
import os
import sys
import tempfile
import time
import zipfile
from pathlib import Path

COMPRESSION_LEVEL = 9


def _gzip_mtime() -> int:
    raw = os.environ.get("SOURCE_DATE_EPOCH")
    if raw:
        try:
            return max(int(raw), 0)
        except ValueError:
            pass
    return int(time.time())


def recompress_gzip(path: Path) -> bool:
    raw = path.read_bytes()
    if not raw:
        return False
    tar_bytes = gzip.decompress(raw)
    rewritten = gzip.compress(tar_bytes, compresslevel=COMPRESSION_LEVEL, mtime=_gzip_mtime())
    if len(rewritten) >= len(raw):
        return False
    path.write_bytes(rewritten)
    return True


def recompress_zip(path: Path) -> bool:
    if path.stat().st_size == 0:
        return False
    before = path.stat().st_size
    with zipfile.ZipFile(path) as source:
        entries = [(info, source.read(info.filename)) for info in source.infolist()]
        comment = source.comment
    fd, tmp_name = tempfile.mkstemp(dir=path.parent, prefix=path.name + ".", suffix=".tmp")
    os.close(fd)
    tmp = Path(tmp_name)
    try:
        with zipfile.ZipFile(
            tmp,
            "w",
            compression=zipfile.ZIP_DEFLATED,
            compresslevel=COMPRESSION_LEVEL,
        ) as target:
            target.comment = comment
            for info, data in entries:
                copy = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                copy.compress_type = zipfile.ZIP_STORED if info.is_dir() else zipfile.ZIP_DEFLATED
                copy.create_system = info.create_system
                copy.create_version = info.create_version
                copy.extract_version = info.extract_version
                copy.external_attr = info.external_attr
                copy.internal_attr = info.internal_attr
                copy.comment = info.comment
                copy.extra = info.extra
                target.writestr(copy, data)
        if tmp.stat().st_size >= before:
            return False
        os.replace(tmp, path)
        return True
    finally:
        tmp.unlink(missing_ok=True)


def recompress(path: Path) -> bool:
    name = path.name.lower()
    if name.endswith(".tar.gz") or name.endswith(".tgz"):
        return recompress_gzip(path)
    if name.endswith(".zip"):
        return recompress_zip(path)
    raise ValueError(f"unsupported archive: {path}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args(argv)
    if not args.archive.is_file():
        print(f"recompress_archive: not a file: {args.archive}", file=sys.stderr)
        return 2
    try:
        changed = recompress(args.archive)
    except (OSError, ValueError, zipfile.BadZipFile, gzip.BadGzipFile) as error:
        print(f"recompress_archive: {args.archive}: {error}", file=sys.stderr)
        return 1
    print(f"{'Recompressed' if changed else 'Kept'} {args.archive}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
