"""Generate disposable ZIP (and legacy PK4) packs with the standard library, independently of libzip."""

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


def presentation_packs(root: Path, painted: str, raw: str) -> None:
    material = "assets/materials"
    ability = "assets/spells/ability_091.vfx.toml"
    write_zip(
        root / "terrain.zip",
        {
            f"assets/textures/{painted}.rgba": bytes([33, 2, 3, 255]),
            f"{material}/{raw}.mat.toml": (
                "schema = 1\n[channels]\nalbedo = 'raw.rgba'\nnormal = 'shared.png'\n"
                "orm = 'metal.rgba'\nemissive = 'glow.rgba'\n"
            ),
            f"{material}/raw.rgba": bytes([22, 2, 3, 255]),
            f"{material}/shared.png": png(1, bytes([95, 128, 255, 255])),
            f"{material}/metal.rgba": bytes([38, 74, 128, 255]),
            f"{material}/glow.rgba": bytes([122, 0, 0, 255]),
            f"{material}/areas/024/ground.mat.toml": "schema = 1\nalbedo = 'textures:stone'\n",
            "assets/textures/stone.rgba": bytes([11, 2, 3, 255]),
            f"{material}/areas/026/ground.mat.toml": (
                "schema = 1\nmode = 'indexed'\nalbedo = 'index.rgba'\nheight = 'height.rgba'\n"
            ),
            f"{material}/areas/026/index.rgba": bytes([2, 0, 0, 255]),
            f"{material}/areas/026/height.rgba": b"".join(
                bytes([level, 0, 0, 255]) for level in (0, 64, 128, 255)
            )
            * 4,
            f"{material}/areas/027/ground.mat.toml": "schema = 1\npalette_lut = 'ink.rgba'\n",
            f"{material}/areas/027/ink.rgba": bytes(15 * 4) + bytes([5, 6, 7, 255]),
            f"{material}/areas/028/ground.mat.toml": "schema = 1\npalette_lut = 'ink.rgba'\n",
            f"{material}/areas/028/ink.rgba": bytes(255 * 4) + bytes([8, 9, 10, 255]),
            "assets/lighting/global.toml": "schema = 1\n[atmosphere]\nfog_density = 0.125\n",
            "assets/lighting/area_024.toml": "schema = 1\n[atmosphere]\nfog_density = 0.375\n",
            ability: (
                "schema = 1\nduration_ms = 80\n[[phases]]\nid = 'cast'\n"
                "duration_ms = 40\ncamera_trauma = 0.125\n"
            ),
            "assets/spells/bmagic_381.vfx.toml": (
                "schema = 1\nduration_ms = 60\n[[phases]]\nid = 'module'\n"
            ),
        },
    )
    write_zip(
        root / "detail.zip",
        {
            f"{material}/{painted}.mat.toml": "schema = 1\nnormal = 'shared.png'\n",
            f"{material}/shared.png": png(1, bytes([144, 128, 255, 255])),
            f"{material}/{raw}.mat.toml": (
                "schema = 1\norm = 'ore.rgba'\nemissive = { clear = true }\n"
            ),
            f"{material}/ore.rgba": bytes([17, 74, 128, 255]),
            f"{material}/areas/024/ground.mat.toml": "schema = 1\nalbedo = 'none'\n",
            "assets/lighting/area_024.toml": "schema = 1\n[atmosphere]\nfog_density = 0.5\n",
            ability: "schema = 1\n[[phases]]\nid = 'cast'\ncamera_trauma = 0.25\n",
        },
        compression=zipfile.ZIP_DEFLATED,
    )


def texture_packs(root: Path) -> None:
    motion = "media/motion/offsets.v1"
    key = 14695981039346656037
    for byte in bytes([1, 2, 3, 255]):
        key = ((key ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    stem = f"1x1-{key:016x}"
    image = f"MEDIA/Render/{stem}.PNG"
    write_zip(root / "motion.zip", {motion: struct.pack("<Qbb", 1, -5, 2)})
    write_zip(root / "audio.zip", {"media/xa/track.xa": b"audio"})
    write_zip(
        root / "mixed.zip",
        {
            motion: struct.pack("<Qbb", 1, 7, 3),
            image: png(4, bytes([17, 34, 51, 255]) * 16),
            f"media/brightmaps/{stem}.png": png(1, bytes([128, 0, 0, 255])),
            f"media/coverage/{stem}.png": png(4, bytes(4) + bytes([255]) * 60),
            "media/items/3/7.png": png(32, bytes([1, 2, 3, 255]) * 1024),
            "media/xa/track.xa": b"audio",
        },
    )
    write_zip(root / "changed.zip", {image: png(4, bytes([3, 2, 1, 255]) * 16), motion: b"broken"})
    write_zip(root / "raw.zip", {f"media/render/{stem}.rgba": bytes([5, 6, 7, 255]) * 16})
    large_entries = {f"media/meta/e{i:04d}.txt": b"x" for i in range(1100)}
    large_entries[image] = png(4, bytes([9, 8, 7, 255]) * 16)
    write_zip(root / "large_mod.zip", large_entries)
    write_zip(root / "directory.zip", {f"{image}/nested": "hidden"})
    write_zip(root / "blocked.zip", {"media/render": "hidden"})
    raw_stem = "tex-1x1-00000000deadbeef"
    presentation_packs(root, stem, raw_stem)
    write_zip(
        root / "normal.zip", {f"media/normals/{raw_stem}.png": png(1, bytes([95, 128, 255, 255]))}
    )
    write_zip(
        root / "metal.zip", {f"media/orm/{raw_stem}.png": png(4, bytes([17, 74, 128, 255]) * 16)}
    )
    write_zip(
        root / "alias.zip", {f"media/render/{raw_stem}_e.png": png(4, bytes([122, 0, 0, 255]) * 16)}
    )
    write_zip(
        root / "companion.zip",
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
    folder = "media/sprite_extensions/clock/"
    joint = {"u": 32, "v": 56, "size": 6}
    art = {"parent_joint": joint, "w": 2, "h": 2, "file_1x": folder + "a.png"}
    clip = {
        "schema": 2,
        "areas": [7],
        "editor": {"notes": "x" * (257 * 1024)},
        "rules": [
            {
                **art,
                "op": "attach",
                "id": "strap",
                "layer": "behind",
                "rel_x": -3,
                "rel_y": 5,
                "palette": "parent",
                "artist": {"revision": 9},
            },
            {**art, "op": "replace", "id": "dial", "when": {"action": 4, "encounter": 12}},
            {
                "op": "suppress",
                "id": "pin",
                "parent_joint": {"u": 64, "v": 0, "size": 0},
                "when": {"present": joint},
            },
            {
                "op": "animate",
                "id": "hand",
                "parent_joint": joint,
                "layer": "overlay",
                "when": {"pose": 19, "actor_state": 3, "section": 2},
                "w": 2,
                "h": 2,
                "ticks": 2,
                "clock": "step",
                "frames": [{"file_1x": folder + name} for name in ("a.png", "b.png")],
            },
        ],
    }
    write_zip(
        root / "clock.zip",
        {
            folder + "extensions.json": json.dumps(clip),
            folder + "a.png": png(2, bytes([1, 0, 0, 255]) * 4),
            folder + "b.png": png(2, bytes([2, 0, 0, 255]) * 4),
            **{folder + f"frames/{i}": b"" for i in range(8192)},
        },
        compression=zipfile.ZIP_DEFLATED,
    )
    write_zip(
        root / "incomplete.zip",
        {folder + "extensions.json": json.dumps(clip)},
    )
    ext_manifest = {
        "schema": 1,
        "areas": [120, 165],
        "tiles": [
            {
                "id": "open_front",
                "stance": "open",
                "side": "front",
                "parent_joint": {"u": 64, "v": 16, "size": 1},
                "unless_present": None,
                "rel_x": -10,
                "rel_y": -5,
                "w": 2,
                "h": 2,
                "file_1x": "media/sprite_extensions/demo/open_front_1x.png",
                "file_4x": "media/sprite_extensions/demo/open_front_4x.png",
            },
            {
                "id": "open_back",
                "palette": "parent",
                "stance": "open",
                "side": "back",
                "parent_joint": {"u": 168, "v": 64, "size": 11},
                "unless_present": {"u": 0, "v": 80, "size": 3},
                "rel_x": -4,
                "rel_y": -6,
                "w": 2,
                "h": 2,
                "file_1x": "media/sprite_extensions/demo/open_back_1x.png",
                "file_4x": "media/sprite_extensions/demo/open_back_4x.png",
            },
            {
                "id": "bent_front",
                "stance": "bent",
                "side": "front",
                "parent_joint": {"u": 40, "v": 0, "size": 10},
                "unless_present": {"u": 0, "v": 0, "size": 0},
                "rel_x": -8,
                "rel_y": -3,
                "w": 2,
                "h": 2,
                "file_1x": "media/sprite_extensions/demo/bent_front_1x.png",
                "file_4x": "media/sprite_extensions/demo/bent_front_4x.png",
            },
            {
                "id": "bent_back",
                "stance": "bent",
                "side": "back",
                "parent_joint": {"u": 168, "v": 64, "size": 11},
                "unless_present": {"u": 0, "v": 80, "size": 3},
                "rel_x": -9,
                "rel_y": -7,
                "w": 2,
                "h": 2,
                "file_1x": "media/sprite_extensions/demo/bent_back_1x.png",
                "file_4x": "media/sprite_extensions/demo/bent_back_4x.png",
            },
        ],
    }
    write_zip(
        root / "sprite_ext.zip",
        {
            "media/sprite_extensions/demo/extensions.json": json.dumps(ext_manifest),
            "media/sprite_extensions/demo/open_front_1x.png": png(
                2, bytes([255, 0, 0, 255, 10, 20, 30, 0, 0, 255, 0, 255, 0, 0, 255, 255])
            ),
            "media/sprite_extensions/demo/open_front_4x.png": png(
                8, bytes([0, 128, 255, 255]) * 64
            ),
            "media/sprite_extensions/demo/open_back_1x.png": png(2, bytes([11, 22, 33, 255]) * 4),
            "media/sprite_extensions/demo/open_back_4x.png": png(8, bytes([44, 55, 66, 255]) * 64),
            "media/sprite_extensions/demo/bent_front_1x.png": png(2, bytes([77, 88, 99, 255]) * 4),
            "media/sprite_extensions/demo/bent_front_4x.png": png(8, bytes([77, 88, 99, 255]) * 64),
            "media/sprite_extensions/demo/bent_back_1x.png": png(
                2, bytes([100, 110, 120, 255]) * 4
            ),
            # Intentionally omit bent_back_4x.png to verify fallback to file_1x.
        },
    )


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        texture_packs(root)
        write_zip(root / "empty.zip", {})
        write_zip(
            root / "base.zip",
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
            root / "legacy.pk4",
            {
                "profile.toml": "schema_version = 1\n[display.window]\nwidth = 720\n",
            },
        )
        write_zip(
            root / "override.zip",
            {
                "PROFILE.toml": "schema_version = 1\n[display.window]\nwidth = 800\n"
                '[disc]\npath = "disc"\n[saves]\ncard1 = "other"\n'
            },
            compression=zipfile.ZIP_DEFLATED,
        )
        write_zip(root / "clash.zip", {"data/x": "first", "DATA\\X": "second"})
        write_zip(root / "escape.zip", {"data/../x": "bad"})
        write_zip(
            root / "bomb.zip",
            {"profile.toml": b"\x00" * (4 * 1024 * 1024)},
            compression=zipfile.ZIP_DEFLATED,
        )
        (root / "disc/BIN").mkdir(parents=True)
        (root / "disc/BIN/PAGE").write_bytes(bytes(2048) + b"abc!")
        write_zip(
            root / "assets.zip",
            {
                "assets/entries.toml": '[[entries]]\narchive="BIN/PAGE"\nentry=1\n'
                f'file="assets/page"\nsha256="{hashlib.sha256(b"abc").hexdigest()}"\n',
                "assets/page": b"xyz",
            },
        )
        with zipfile.ZipFile(root / "assets.zip") as archive:
            archive.extractall(root / "loose")
            manifest = archive.read("assets/entries.toml")
        (root / "outside").write_bytes(b"xyz")
        (root / "bad/assets").mkdir(parents=True)
        (root / "bad/assets/entries.toml").write_bytes(
            manifest.replace(b"assets/page", b"assets/../../outside")
        )
        count = 4097
        (root / "batch/BIN").mkdir(parents=True)
        (root / "batch/BIN/BATCH").write_bytes(bytes((count + 1) * 2048))
        rows = []
        digest = hashlib.sha256(bytes(1)).hexdigest()
        batch = {}
        for index in range(count):
            path = f"assets/{index}"
            batch[path] = bytes([index % 255 + 1])
            rows.append(
                f'[[entries]]\narchive="BIN/BATCH"\nentry={index}\n'
                f'file="{path}"\nsha256="{digest}"\n'
            )
        batch["assets/entries.toml"] = "".join(rows)
        write_zip(root / "batch.zip", batch)
        damaged = (root / "base.zip").read_bytes().replace(b"640", b"641")
        (root / "damaged.zip").write_bytes(damaged)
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
