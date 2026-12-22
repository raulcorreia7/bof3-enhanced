#!/usr/bin/env python3
"""Compile the Classic GLSL shaders to a C++ SPIR-V header at build time.

Usage: build_shaders.py [--glslang PATH] --output HEADER [--stamp STAMP]
       build_shaders.py [--glslang PATH] --output HEADER --check
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADER_DIR = ROOT / "src" / "platform" / "classic" / "video" / "shaders"
SHADERS = (
    ("psx.vert.glsl", "kPsxVertSpv"),
    ("psx.frag.glsl", "kPsxFragSpv"),
    ("clear.vert.glsl", "kClearVertSpv"),
    ("clear.frag.glsl", "kClearFragSpv"),
    ("present.vert.glsl", "kPresentVertSpv"),
    ("present.frag.glsl", "kPresentFragSpv"),
)


def compile_one(glslang: str, source: Path, output: Path) -> None:
    result = subprocess.run(
        [
            glslang,
            "-V",
            "--target-env",
            "vulkan1.0",
            str(source),
            "-o",
            str(output),
        ],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()
        raise RuntimeError(f"glslangValidator failed for {source.name}:\n{detail}")


def compile_shaders(glslang: str) -> str:
    with tempfile.TemporaryDirectory(prefix="bof3-shaders.") as temp:
        temp_dir = Path(temp)
        outputs = {symbol: temp_dir / f"{symbol}.spv" for _, symbol in SHADERS}
        workers = min(len(SHADERS), os.cpu_count() or 1)
        with ThreadPoolExecutor(max_workers=workers) as pool:
            futures = [
                pool.submit(compile_one, glslang, SHADER_DIR / shader, outputs[symbol])
                for shader, symbol in SHADERS
            ]
            for future in futures:
                future.result()
        lines = [
            "// clang-format off",
            "#pragma once",
            "#include <cstddef>",
            "#include <cstdint>",
            "namespace classic_host {",
        ]
        for _, symbol in SHADERS:
            data = outputs[symbol].read_bytes()
            encoded = ",".join(f"0x{byte:02x}" for byte in data) + ","
            lines.append(f"inline constexpr std::uint8_t {symbol}[] = {{{encoded}}};")
            lines.append(
                f"inline constexpr std::size_t {symbol}Len = sizeof({symbol});"
            )
        lines.append("}")
        return "\n".join(lines) + "\n"


def write_if_changed(path: Path, text: str) -> None:
    data = text.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False
    ) as temp:
        temp.write(data)
        temporary = Path(temp.name)
    try:
        os.chmod(temporary, 0o644)
        temporary.replace(path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glslang", default="glslangValidator")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--stamp", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        text = compile_shaders(args.glslang)
    except (OSError, RuntimeError) as error:
        print(error, file=sys.stderr)
        return 1
    if args.check:
        expected = args.output.read_bytes() if args.output.is_file() else b""
        if expected != text.encode("utf-8"):
            print(
                f"error: {args.output} is stale; "
                "run build_shaders.py to regenerate from GLSL sources",
                file=sys.stderr,
            )
            return 1
        return 0
    write_if_changed(args.output, text)
    if args.stamp is not None:
        args.stamp.parent.mkdir(parents=True, exist_ok=True)
        args.stamp.touch()
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
