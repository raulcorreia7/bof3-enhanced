"""Generate disposable PK4s with the standard library, independently of libzip."""

import hashlib
import json
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

from pack_fixture import write_zip


def png(side: int, rgba: bytes) -> bytes:
    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + tag
            + payload
            + struct.pack(">I", zlib.crc32(tag + payload))
        )

    head = struct.pack(">IIBBBBB", side, side, 8, 6, 0, 0, 0)
    rows = b"".join(b"\0" + rgba[i : i + 4 * side] for i in range(0, len(rgba), 4 * side))
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", head)
        + chunk(b"IDAT", zlib.compress(rows))
        + chunk(b"IEND", b"")
    )


def texture_packs(root: Path) -> None:
    motion = "media/motion/offsets.v1"
    key = 14695981039346656037
    for byte in bytes([1, 2, 3, 255]):
        key = ((key ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    stem = f"1x1-{key:016x}"
    image = f"MEDIA/Render/{stem}.PNG"
    write_zip(root / "motion.pk4", {motion: struct.pack("<Qbb", 1, -5, 2)})
    write_zip(root / "audio.pk4", {"media/xa/track.xa": b"audio"})
    write_zip(
        root / "mixed.pk4",
        {
            motion: struct.pack("<Qbb", 1, 7, 3),
            image: png(4, bytes([17, 34, 51, 255]) * 16),
            f"media/brightmaps/{stem}.png": png(1, bytes([128, 0, 0, 255])),
            f"media/coverage/{stem}.png": png(4, bytes(4) + bytes([255]) * 60),
            "media/items/3/7.png": png(32, bytes([1, 2, 3, 255]) * 1024),
            "media/xa/track.xa": b"audio",
        },
    )
    write_zip(root / "changed.pk4", {image: png(4, bytes([3, 2, 1, 255]) * 16), motion: b"broken"})
    write_zip(root / "raw.pk4", {f"media/render/{stem}.rgba": bytes([5, 6, 7, 255]) * 16})
    write_zip(root / "directory.pk4", {f"{image}/nested": "hidden"})
    write_zip(root / "blocked.pk4", {"media/render": "hidden"})
    raw_stem = "tex-1x1-00000000deadbeef"
    write_zip(
        root / "normal.pk4", {f"media/normals/{raw_stem}.png": png(1, bytes([95, 128, 255, 255]))}
    )
    write_zip(
        root / "metal.pk4", {f"media/orm/{raw_stem}.png": png(4, bytes([17, 74, 128, 255]) * 16)}
    )
    write_zip(
        root / "alias.pk4", {f"media/render/{raw_stem}_e.png": png(4, bytes([122, 0, 0, 255]) * 16)}
    )
    write_zip(
        root / "companion.pk4",
        {
            f"media/normals/{raw_stem}.png": png(1, bytes([128, 128, 255, 255])),
            f"media/orm/{raw_stem}.png": png(1, bytes([255, 180, 64, 255])),
            f"media/emissive/{raw_stem}.png": png(1, bytes([200, 0, 0, 255])),
            "media/materials/render.toml": (
                "[atmosphere]\n"
                "fog_density = 0.25\n"
                "fog_color = 0x334455\n"
                "[materials.ground]\n"
                "roughness = 0.45\n"
                "metallic = 0.15\n"
                "[[spell_rules]]\n"
                "module_id = 0x16d\n"
                "suppress = false\n"
                "gain = 1.5\n"
            ),
        },
    )


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        texture_packs(root)
        write_zip(root / "empty.pk4", {})
        write_zip(
            root / "base.pk4",
            {
                "profile.toml": "schema_version = 1\n[display.window]\nwidth = 640\n",
                "data/file.emi": b"\x00\x01\xff",
                "scripts/win.luau": "--!strict\nreturn function(v) return 1, 2 end",
                "large.luau": b"x" * (12 * 1024 + 1),
                "large.toml": b"x" * (1024 * 1024 + 1),
                "nul.toml": b"\x00",
            },
        )
        write_zip(
            root / "override.pk4",
            {
                "PROFILE.toml": "schema_version = 1\n[display.window]\nwidth = 800\n"
                '[disc]\npath = "disc"\n[saves]\ncard1 = "other"\n'
            },
            compression=zipfile.ZIP_DEFLATED,
        )
        write_zip(root / "clash.pk4", {"data/x": "first", "DATA\\X": "second"})
        write_zip(root / "escape.pk4", {"data/../x": "bad"})
        write_zip(
            root / "bomb.pk4",
            {"profile.toml": b"\x00" * (4 * 1024 * 1024)},
            compression=zipfile.ZIP_DEFLATED,
        )
        (root / "disc/BIN").mkdir(parents=True)
        (root / "disc/BIN/PAGE").write_bytes(bytes(2048) + b"abc!")
        write_zip(
            root / "assets.pk4",
            {
                "assets/entries.toml": '[[entries]]\narchive="BIN/PAGE"\nentry=1\n'
                f'file="assets/page"\nsha256="{hashlib.sha256(b"abc").hexdigest()}"\n',
                "assets/page": b"xyz",
            },
        )
        with zipfile.ZipFile(root / "assets.pk4") as archive:
            archive.extractall(root / "loose")
            manifest = archive.read("assets/entries.toml")
        (root / "outside").write_bytes(b"xyz")
        (root / "bad/assets").mkdir(parents=True)
        (root / "bad/assets/entries.toml").write_bytes(
            manifest.replace(b"assets/page", b"assets/../../outside")
        )
        count = 65
        (root / "batch/BIN").mkdir(parents=True)
        (root / "batch/BIN/BATCH").write_bytes(bytes((count + 1) * 2048))
        rows = []
        digest = hashlib.sha256(bytes(1)).hexdigest()
        batch = {}
        for index in range(count):
            path = f"assets/{index}"
            batch[path] = bytes([index + 1])
            rows.append(
                f'[[entries]]\narchive="BIN/BATCH"\nentry={index}\n'
                f'file="{path}"\nsha256="{digest}"\n'
            )
        batch["assets/entries.toml"] = "".join(rows)
        write_zip(root / "batch.pk4", batch)
        damaged = (root / "base.pk4").read_bytes().replace(b"640", b"641")
        (root / "damaged.pk4").write_bytes(damaged)
        (root / "profile.toml").write_text("bad")
        subprocess.run(sys.argv[1:], cwd=root, check=True)
        captures = root / "texture-captures"
        if captures.exists():
            [sidecar] = captures.glob("*.json")
            metadata = json.loads(sidecar.read_text(encoding="utf-8"))
            assert sidecar.stem == metadata["id"]
            assert metadata["raw_id"] == "tex-1x1-00000000deadbeef"


if __name__ == "__main__":
    main()
