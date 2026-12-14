"""Pass tracked C++ paths to clang-format without shell splitting or Git quoting."""

import os
import subprocess
import sys


def main() -> int:
    if len(sys.argv) < 2:
        sys.exit("usage: format_cpp.py <formatter> [options ...]")
    paths = subprocess.check_output(
        ["git", "ls-files", "-z", "--", "src/*.cpp", "src/*.h", "tests/*.cpp", "tests/*.h"]
    )
    sources = [os.fsdecode(path) for path in paths.split(b"\0") if path]
    if not sources:
        sys.exit("format: no tracked C++ sources")
    return subprocess.call([*sys.argv[1:], *sources])


if __name__ == "__main__":
    raise SystemExit(main())
