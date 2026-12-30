"""Verify disc-free synthetic Vulkan/Slang showcase output, determinism, and batch capture."""

from __future__ import annotations

import json
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SCENES = ("lighting", "shadows", "water", "occlusion", "wind", "particles")
PNG_SIG = b"\x89PNG\r\n\x1a\n"


def read_png_dimensions(path: Path) -> tuple[int, int]:
    data = path.read_bytes()
    if len(data) < 24 or data[:8] != PNG_SIG or data[12:16] != b"IHDR":
        raise RuntimeError(f"Invalid PNG header in {path}")
    return struct.unpack(">II", data[16:24])


def run_checked(cmd: list[str], cwd: Path) -> str:
    env = os.environ.copy()
    env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
    env.setdefault("SDL_AUDIO_DRIVER", "dummy")
    res = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True, timeout=180)
    combined = f"{res.stdout}\n{res.stderr}"
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {cmd}\n{combined[-1500:]}")
    if "Validation Error:" in combined or "VUID-" in combined:
        raise RuntimeError(f"Vulkan validation error detected:\n{combined[-1500:]}")
    return res.stdout


def main() -> None:
    if len(sys.argv) < 3:
        raise RuntimeError("Usage: synthetic_showcase_test.py <bof3-preview> <tools/preview.py>")
    probe = Path(sys.argv[1]).resolve()
    preview_py = Path(sys.argv[2]).resolve()

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        diorama_dir = root / "diorama"
        out = run_checked(
            [
                str(probe),
                "--synthetic-showcase",
                "--scene",
                "all",
                "--out",
                str(diorama_dir),
                "--preset",
                "diorama",
                "--width",
                "1280",
                "--height",
                "720",
            ],
            root,
        )
        payload = json.loads(out)
        if payload["preset"] != "diorama" or payload["width"] != 1280 or payload["height"] != 720:
            raise RuntimeError(f"Unexpected metadata: {payload}")
        if len(payload["scenes"]) != len(SCENES):
            raise RuntimeError(f"Expected {len(SCENES)} scenes, got {len(payload['scenes'])}")

        for name in SCENES:
            png = diorama_dir / f"{name}.png"
            if not png.is_file() or png.stat().st_size < 1024:
                raise RuntimeError(f"Missing or empty PNG: {png}")
            dims = read_png_dimensions(png)
            if dims != (1280, 720):
                raise RuntimeError(f"Expected 1280x720 for {name}, got {dims}")

        # Determinism check: identical scene and preset must produce byte-identical PNG.
        repeat_dir = root / "repeat"
        run_checked(
            [
                str(probe),
                "--synthetic-showcase",
                "--scene",
                "lighting",
                "--out",
                str(repeat_dir),
                "--preset",
                "diorama",
                "--width",
                "1280",
                "--height",
                "720",
            ],
            root,
        )
        if (diorama_dir / "lighting.png").read_bytes() != (repeat_dir / "lighting.png").read_bytes():
            raise RuntimeError("Synthetic showcase output is not deterministic across runs")

        # Batch capture check: parallel vanilla vs diorama sweep emits valid pack-input.json.
        batch_dir = root / "batch"
        batch_out = run_checked(
            [
                sys.executable,
                str(preview_py),
                "--batch-capture",
                "--probe",
                str(probe),
                "--out",
                str(batch_dir),
                "--scenes",
                "lighting,water",
                "--presets",
                "vanilla,diorama",
                "--width",
                "1280",
                "--height",
                "720",
                "--jobs",
                "2",
            ],
            root,
        )
        summary = json.loads(batch_out)
        pack_path = Path(summary["packInput"])
        if not pack_path.is_file():
            raise RuntimeError(f"Missing pack-input.json at {pack_path}")
        manifest = json.loads(pack_path.read_text(encoding="utf-8"))
        if manifest["schema"] != 1 or manifest["mode"] != "synthetic" or len(manifest["entries"]) != 2:
            raise RuntimeError(f"Unexpected pack-input.json: {manifest}")
        for entry in manifest["entries"]:
            before_png = batch_dir / entry["before"]
            after_png = batch_dir / entry["after"]
            if read_png_dimensions(before_png) != (1280, 720):
                raise RuntimeError(f"Invalid before PNG: {before_png}")
            if read_png_dimensions(after_png) != (1280, 720):
                raise RuntimeError(f"Invalid after PNG: {after_png}")
            if before_png.read_bytes() == after_png.read_bytes():
                raise RuntimeError(f"Expected vanilla and diorama to differ for {entry['scene']}")


if __name__ == "__main__":
    main()
