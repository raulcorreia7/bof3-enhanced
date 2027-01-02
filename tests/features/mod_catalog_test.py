"""Generate disposable archives for the standalone mod catalog test."""

import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from collections.abc import Callable
from pathlib import Path

from pack_fixture import MANIFEST, SCRIPT, THEME_FILE, write_pack

SOURCE = "--!strict\nreturn 1"
THEME_SOURCE = "color = 1"


TEXTURES = 'api_version = 1\nid = "zulu"\nname = "Textures"\ntextures = true\n'
RENDER = "media/render/8x12-0123456789abcdef.png"
MASK = "media/brightmaps/8x12-0123456789abcdef.png"
COVERAGE = "media/coverage/8x12-0123456789abcdef.png"
ITEM = "media/items/0/1.png"


def png(value: int, width: int = 8, color: int = 0, depth: int = 8, height: int = 12) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    header = struct.pack(">IIBBBBB", width, height, depth, color, 0, 0, 0)
    stride = width * {0: 1, 2: 3, 6: 4}[color] * (depth // 8)
    pixels = (b"\0" + bytes([value]) * stride) * height
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(pixels))
        + chunk(b"IEND", b"")
    )


def texture_packs(root: Path) -> None:
    icons = {
        f"media/items/{category}/{item}.png": png(255, width=32, height=32, color=6)
        for category, item in enumerate([91, 82, 67, 51, 15])
    }
    color = png(128, color=2)
    raw = RENDER.replace("/8x12-", "/tex-8x12-")
    normal = raw.replace("/render/", "/normals/")
    lighting = "media/materials/render.toml"
    for folder, files in [
        ("icons", icons),
        ("normal", {normal.upper(): color}),
        ("orm", {raw.replace("/render/", "/orm/"): png(128, 32, 6, height=48)}),
        ("emit", {RENDER.replace("/render/", "/emissive/"): png(127)}),
        ("alias", {raw.replace(".png", "_e.png"): png(42, 32, height=48)}),
        ("lighting", {lighting: "schema = 1"}),
        ("palette", {raw: b"png-data", MASK.replace("/8x12-", "/tex-8x12-"): png(42)}),
        ("mix", {RENDER: b"png-data", normal: color, lighting: "schema = 1"}),
        ("mix-map", {RENDER: b"png-data", normal: png(72, color=2), lighting: "schema = 1"}),
        ("mix-rule", {RENDER: b"png-data", normal: color, lighting: "[atmosphere]"}),
        ("recolored", {**icons, "media/items/0/91.png": png(128, width=32, height=32, color=6)}),
        ("covered", {RENDER: b"png-data", MASK: png(255), COVERAGE: png(128, width=32, height=48)}),
        (
            "raw-covered",
            {
                RENDER.replace(".png", ".rgba"): bytes(32 * 48 * 4),
                COVERAGE: png(255, width=32, height=48),
            },
        ),
        ("render", {RENDER: b"png-data"}),
        ("dark", {RENDER: b"png-data", MASK: png(0)}),
        ("lit", {RENDER: b"png-data", MASK: png(255)}),
        ("raw", {RENDER.replace(".png", ".rgba"): bytes(8 * 12 * 4 * 4 * 4), MASK: png(255)}),
    ]:
        dest = root / folder
        dest.mkdir()
        write_pack(dest / "art.zip", TEXTURES, **files)


def valid_packs(root: Path) -> None:
    valid = root / "valid"
    valid.mkdir()
    write_pack(
        valid / "z.zip",
        MANIFEST.replace("zulu", "alpha-test").replace("First", "Last"),
        **{THEME_FILE: "color = 2"},
    )
    write_pack(valid / "a.zip", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    for key, text in [
        ("theme", "color = 1"),
        ("profile", "schema_version = 1\n[display.resolution]\ninternal_res = 2"),
    ]:
        filename = f"{key}.toml"
        manifest = (
            MANIFEST.replace("zulu", key)
            .replace("theme =", f"{key} =")
            .replace(THEME_FILE, filename)
        )
        write_pack(valid / ("b.zip" if key == "theme" else "c.pk4"), manifest, **{filename: text})


def precedence_packs(root: Path) -> None:
    prec = root / "precedence"
    prec.mkdir()
    write_pack(
        prec / "shared.zip",
        MANIFEST.replace("zulu", "shared-mod").replace("First theme", "ZIP Wins"),
        **{THEME_FILE: "color = 10"},
    )
    write_pack(
        prec / "shared.pk4",
        MANIFEST.replace("zulu", "shared-mod").replace("First theme", "Legacy PK4"),
        **{THEME_FILE: "color = 99"},
    )
    write_pack(
        prec / "legacy-only.pk4",
        MANIFEST.replace("zulu", "legacy-only").replace("First theme", "Legacy Only"),
        **{THEME_FILE: "color = 20"},
    )


THEMES_MANIFEST = (
    'api_version = 1\nid = "themes"\nname = "Overlay themes"\ndescription = "Bundled themes."\n'
    '\n[[themes]]\nid = "lagoon"\nname = "Lagoon"\nemblem = true\n'
    '\n[[themes]]\nid = "orchid"\nname = "Orchid"\n'
)
LANGUAGES_MANIFEST = (
    'api_version = 1\nid = "languages"\nname = "Languages"\ndescription = "Bundled languages."\n'
    '\n[[languages]]\nid = "locale-en"\nname = "English"\n'
    '\n[[languages]]\nid = "locale-ja-jp"\nname = "Japanese"\nfont = true\n'
)


def bundle_packs(root: Path) -> None:
    bundle = root / "bundle"
    bundle.mkdir()
    write_pack(
        bundle / "themes.zip",
        THEMES_MANIFEST,
        **{
            "assets/themes/lagoon.toml": "backdrop = 1",
            "assets/themes/lagoon.txt": "0123" * 64,
            "assets/themes/orchid.toml": "backdrop = 2",
        },
    )
    write_pack(
        bundle / "languages.zip",
        LANGUAGES_MANIFEST,
        **{
            "assets/localizations/en.toml": 'tab.game.label = "Game"',
            "assets/localizations/ja-jp.toml": 'tab.game.label = "Game"',
            "assets/localizations/ja-jp.hex": "glyphs",
        },
    )


def invalid_icons(reject: Callable[..., None]) -> None:
    icon = png(255, width=32, height=32, color=6)
    for i, key in enumerate(
        [
            "0/0",
            "0/01",
            "00/1",
            "5/1",
            "0/92",
            "1/83",
            "2/68",
            "3/52",
            "4/16",
            "0/-1",
            "0/1a",
            "0/1/1",
            "1",
            "0/4294967297",
        ]
    ):
        reject(f"item-name{i}", TEXTURES, **{f"media/items/{key}.png": icon})
    for i, payload in enumerate(
        [
            icon[:33],
            png(1, width=32, height=32),
            png(1, width=32, height=32, color=2),
            png(1, width=32, height=32, color=6, depth=16),
            png(1, width=31, height=32, color=6),
            png(1, width=32, height=33, color=6),
        ]
    ):
        reject(f"item{i}", TEXTURES, **{ITEM: payload})
    reject("item-raw", TEXTURES, **{ITEM.replace(".png", ".rgba"): icon})
    reject("item-theme", MANIFEST, **{THEME_FILE: THEME_SOURCE, ITEM: icon})


def invalid_coverage(reject: Callable[..., None]) -> None:
    mask = png(128, width=32, height=48)
    for i, payload in enumerate(
        [
            mask[:33],
            png(1),
            png(1, width=33, height=48),
            png(1, width=32, height=47),
            png(1, width=32, height=48, color=6),
            png(1, width=32, height=48, depth=16),
        ]
    ):
        reject(f"coverage{i}", TEXTURES, **{RENDER: b"png-data", COVERAGE: payload})
    reject("coverage-only", TEXTURES, **{COVERAGE: mask})
    reject("coverage-theme", MANIFEST, **{THEME_FILE: THEME_SOURCE, COVERAGE: mask})
    reject(
        "coverage-name", TEXTURES, **{RENDER: b"png-data", COVERAGE.replace("0123", "ffff"): mask}
    )
    reject(
        "coverage-raw", TEXTURES, **{RENDER: b"png-data", COVERAGE.replace(".png", ".rgba"): mask}
    )


def invalid_texture_packs(reject: Callable[..., None]) -> None:
    invalid_icons(reject)
    invalid_coverage(reject)
    bad_version = "schema = 2"
    normal = RENDER.replace("/render/", "/normals/")
    lighting = "media/materials/render.toml"
    for i, (name, payload) in enumerate(
        [
            (normal, png(255)),
            (normal, png(1, color=2, depth=16)),
            (normal, png(1, color=2)[:33]),
            (normal.replace("8x12", "tex-8x12"), png(1, width=9, color=2)),
            (normal.replace("/normals/", "/orm/"), png(64, width=32, color=6)),
            (normal.replace("/normals/", "/emissive/"), png(1, width=16, height=24)),
            (normal.replace(".png", "_e.png"), png(80, color=2)),
            (normal.replace(".png", ".rgba"), png(36, color=6)),
            (normal.replace("0123", "GGGG"), png(36, color=6)),
            (normal.replace("8x12", "257x12"), png(255, width=257, color=2)),
            (normal.replace("8x12", "tex-tex-8x12"), png(255, color=2)),
            (RENDER.replace(".png", "_emissive.rgba"), png(255)),
            (lighting, "[broken"),
            (lighting, bad_version),
            (lighting, 'schema = "unsupported"'),
        ]
    ):
        reject(f"material-{i}", TEXTURES, **{RENDER: b"png-data", name: payload})
    for i, key in enumerate([normal, lighting]):
        reject(f"hidden-{i}", MANIFEST, **{THEME_FILE: THEME_SOURCE, key: "schema = 1"})
    for i, payload in enumerate(
        [b"", b"png-data", png(1)[:33], png(1, width=9), png(1, color=2), png(1, depth=16)]
    ):
        reject(f"mask{i}", TEXTURES, **{RENDER: b"png-data", MASK: payload})
    for i, name in enumerate(
        [
            MASK.replace(".png", ".rgba"),
            MASK.replace("0123", "ffff"),
            MASK.replace("8x12", "sub/8x12"),
        ]
    ):
        reject(f"mask-name{i}", TEXTURES, **{RENDER: b"png-data", name: png(1)})
    reject("mask-only", TEXTURES, **{MASK: png(1)})
    reject("mask-theme", MANIFEST, **{THEME_FILE: THEME_SOURCE, MASK: png(1)})
    reject(
        "mask-oversized",
        TEXTURES,
        **{
            RENDER.replace("8x12", "257x12"): b"png-data",
            MASK.replace("8x12", "257x12"): png(1, width=257),
        },
    )


def invalid_packs(root: Path) -> None:
    invalid = root / "invalid"
    invalid.mkdir()

    # Separate directories prevent duplicate-ID rejection from hiding an invalid fixture.
    def reject(label: str, manifest: str, **files: str) -> None:
        case = invalid / label
        case.mkdir()
        write_pack(case / "mod.zip", manifest, **files)

    for i, manifest in enumerate(
        [
            MANIFEST.replace("= 1", "= 2"),
            MANIFEST.replace("= 1", "= 1.0"),
            MANIFEST.replace("= 1", "= true"),
            MANIFEST.replace(THEME_FILE, "../outside"),
            MANIFEST.replace(THEME_FILE, "/absolute"),
            MANIFEST.replace("First theme", "  "),
            MANIFEST.replace("First theme", "line\\nfeed"),
            MANIFEST.replace("zulu", "invalid_id"),
            MANIFEST.replace("zulu", "bad--id"),
            MANIFEST.replace("zulu", "Upper"),
            MANIFEST.replace("zulu", "null\\u0000byte"),
            MANIFEST + 'profile = "missing.toml"\n',
            MANIFEST + 'id = "other"\n',
            MANIFEST + "[options]\n",
            "[mod]\n" + MANIFEST,
            MANIFEST.replace('"theme.toml"', "5"),
            MANIFEST.replace('"zulu"', "7"),
            MANIFEST + "description = 3\n",
            MANIFEST + "emblem = true\n",
        ]
    ):
        reject(f"bad{i}", manifest, **{THEME_FILE: THEME_SOURCE, "profile.toml": "ok = 1"})
    reject(
        "script-rejected",
        'api_version = 1\nid = "zulu"\nname = "Script"\nscript = "scripts/plugin.luau"\n',
        **{SCRIPT: SOURCE},
    )
    api = 'api_version = 1\napi = 1\nid = "zulu"\nname = "Mod"\n'
    for i, manifest in enumerate(
        [
            api.replace("api = 1", "api = 2"),
            api + 'capabilities = ["host.files"]\n',
            api + "internals = true\n",
            api + "internals = []\n",
            api + 'internals = ["Party.Gold"]\n',
            api + "version = 2\n",
        ]
    ):
        reject(f"mod{i}", manifest, **{"scripts/control.luau": SOURCE})
    reject("mod-without-scripts", api)
    for i, source in enumerate(["", THEME_SOURCE + "\x00"]):
        reject(f"source{i}", MANIFEST, **{THEME_FILE: source})
    reject("collision", MANIFEST, **{THEME_FILE: THEME_SOURCE, THEME_FILE.upper(): THEME_SOURCE})
    invalid_texture_packs(reject)
    textures = TEXTURES
    texture_path = RENDER
    for i, manifest in enumerate(
        [
            textures.replace("textures = true", "textures = false"),
            textures.replace("textures = true", 'textures = "media/render"'),
            textures + 'theme = "missing.toml"\n',
            textures.replace("Textures", "Missing"),
            textures.replace("Textures", "Bad Name"),
            textures.replace("Textures", "Nested"),
            textures.replace("Textures", "Bad Hash"),
        ]
    ):
        files = {texture_path: b"png-data"}
        if manifest.endswith('theme = "missing.toml"\n'):
            files[THEME_FILE] = THEME_SOURCE
        elif 'id = "zulu"' in manifest:
            if "Missing" in manifest:
                files = {THEME_FILE: THEME_SOURCE}
            elif "Bad Name" in manifest:
                files = {"media/render/bad.png": b"png-data"}
            elif "Nested" in manifest:
                files = {"media/render/sub/8x12-0123456789abcdef.png": b"png-data"}
            elif "Bad Hash" in manifest:
                files = {"media/render/8x12-0123456789abcdeg.png": b"png-data"}
        reject(f"textures{i}", manifest, **files)

    def reject_bundle(label: str, manifest: str, **files: str) -> None:
        case = invalid / label
        case.mkdir()
        write_pack(case / "bundle.zip", manifest, **files)

    reject_bundle(
        "bundle-payload",
        THEMES_MANIFEST + 'script = "scripts/plugin.luau"\n',
        **{
            "assets/themes/lagoon.toml": "x",
            "assets/themes/lagoon.txt": "0" * 256,
            "assets/themes/orchid.toml": "y",
        },
    )
    reject_bundle(
        "bundle-both",
        THEMES_MANIFEST + '\n[[languages]]\nid = "locale-en"\nname = "English"\n',
        **{
            "assets/themes/lagoon.toml": "x",
            "assets/themes/lagoon.txt": "0" * 256,
            "assets/themes/orchid.toml": "y",
        },
    )
    reject_bundle(
        "bundle-bad-id",
        THEMES_MANIFEST.replace("lagoon", "bad--id"),
        **{
            "assets/themes/bad--id.toml": "x",
            "assets/themes/bad--id.txt": "0" * 256,
            "assets/themes/orchid.toml": "y",
        },
    )
    reject_bundle(
        "bundle-missing",
        THEMES_MANIFEST,
        **{"assets/themes/lagoon.toml": "x", "assets/themes/lagoon.txt": "0" * 256},
    )
    reject_bundle(
        "bundle-emblem",
        THEMES_MANIFEST,
        **{
            "assets/themes/lagoon.toml": "x",
            "assets/themes/lagoon.txt": "0123",
            "assets/themes/orchid.toml": "y",
        },
    )
    reject_bundle(
        "bundle-duplicate",
        THEMES_MANIFEST.replace("orchid", "lagoon").replace("Orchid", "Lagoon again"),
        **{"assets/themes/lagoon.toml": "x", "assets/themes/lagoon.txt": "0" * 256},
    )
    reject_bundle(
        "bundle-entry-type",
        THEMES_MANIFEST.replace('name = "Orchid"', "name = 5"),
        **{
            "assets/themes/lagoon.toml": "x",
            "assets/themes/lagoon.txt": "0" * 256,
            "assets/themes/orchid.toml": "y",
        },
    )
    reject_bundle(
        "bundle-font-flag",
        LANGUAGES_MANIFEST.replace("font = true", "font = false"),
        **{
            "assets/localizations/en.toml": "x",
            "assets/localizations/ja-jp.toml": "y",
            "assets/localizations/ja-jp.hex": "glyphs",
        },
    )
    reject("unsafe-directory", MANIFEST, **{THEME_FILE: THEME_SOURCE, "../bad/": ""})
    reject("unsafe", MANIFEST, **{THEME_FILE: THEME_SOURCE, "../bad": "x"})
    reject("missing", MANIFEST)
    reject("corrupt", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    damaged = invalid / "corrupt" / "mod.zip"
    damaged.write_bytes(damaged.read_bytes().replace(b"color = 1", b"color = 9"))
    wrong = invalid / "extensions"
    wrong.mkdir()
    write_pack(wrong / "ignored.tar", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    (wrong / "nested").mkdir()
    write_pack(
        wrong / "nested" / "hidden.zip",
        MANIFEST.replace("zulu", "nested"),
        **{THEME_FILE: THEME_SOURCE},
    )
    (wrong / "broken.zip").write_bytes(b"bad")
    try:
        (wrong / "symlink.zip").symlink_to(root / "valid" / "z.zip")
        (root / "linked").symlink_to(root / "valid", target_is_directory=True)
    except OSError:
        if sys.platform != "win32":
            raise


def script_entry_packs(root: Path) -> None:
    entries = root / "script-entries"
    entries.mkdir()
    write_pack(
        entries / "alias.zip",
        'schema = 1\napi = 1\nid = "alias-mod"\nname = "Alias"\n',
        **{"scripts/mod.luau": SOURCE},
    )
    write_pack(
        entries / "updates.zip",
        'schema = 1\napi = 1\nid = "updates-mod"\nname = "Updates"\n',
        **{"scripts/data-updates.luau": SOURCE},
    )


def data_packs(root: Path) -> None:
    directory = root / "data-packs"
    loose = directory / "loose"
    manifest = 'schema = 1\nid = "{}"\nname = "Tables"\ntextures = true\nscripts = true\ncapabilities = ["asset.read"]\n'
    control = r"""
assert(mod.read_asset("data/rules.json") == '{"exp":3}')
assert(mod.read_asset("data/config.toml") == "gold = 2")
assert(mod.read_asset("../outside") == nil and mod.read_asset("link/outside") == nil)
assert(#mod.read_asset("data/table.bin") == 1048579)
assert(mod.read_asset("data/table.bin", 1048576, 8) == "a\0b")
assert(mod.read_asset("data/table.bin", 1048580, 1) == nil)
assert(#mod.list_assets("data/") == 3)
for i = 1, 257 do mod.on("frame", function() end) end
"""
    files = {
        "data/rules.json": b'{"exp":3}',
        "data/config.toml": b"gold = 2",
        "data/table.bin": bytes(1024 * 1024) + b"a\0b",
        "scripts/control.luau": control.encode() + b" " * (256 * 1024),
        "emi/bin/area.emi/0": bytes(512 * 1024 + 1),
        "media/materials/render.toml": b"schema = 1" + b" " * (256 * 1024),
    }
    for name, body in files.items():
        target = loose / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(body)
    with (loose / "scripts/control.luau").open("a") as script:
        script.write("""
local initialized, loaded = 0, 0
script.on_init(function()
    initialized += 1
    mod.storage.marker = "saved"
end)
script.on_load(function() loaded += 1 end)
commands.add_command("probe", "Inspect storage", function(cmd)
    local result = initialized .. "/" .. loaded .. "/" .. tostring(mod.storage.marker)
    mod.storage.marker = cmd.parameter
    return result
end)
""")
    (loose / "mod.toml").write_text(manifest.format("loose"))
    (directory / "outside").write_text("private")
    try:
        (loose / "link").symlink_to(directory, target_is_directory=True)
    except OSError:
        pass
    with zipfile.ZipFile(directory / "packed.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("mod.toml", manifest.format("packed") + "#" * 65536)
        for name, body in files.items():
            archive.writestr(name, body)
        for i in range(129):
            archive.writestr(f"scripts/lib/{i}.luau", b"return 1" + b" " * 16384)
        for i in range(65537):
            archive.writestr(f"extras/{i}/info", "x")
        with archive.open("large.bin", "w") as stream:
            block = bytes(1024 * 1024)
            for _ in range(65):
                stream.write(block)
            stream.write(b"end")


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        valid_packs(root)
        data_packs(root)
        precedence_packs(root)
        texture_packs(root)
        bundle_packs(root)
        script_entry_packs(root)
        invalid_packs(root)
        (root / "conflict").mkdir()
        for name in ("one", "two", "three"):
            write_pack(root / "conflict" / f"{name}.zip", MANIFEST, **{THEME_FILE: THEME_SOURCE})
        (root / "limit").mkdir()
        for i in reversed(range(1028)):
            key = f"m{i:04d}"
            write_pack(
                root / "limit" / f"{key}.zip",
                MANIFEST.replace("zulu", key),
                **{THEME_FILE: THEME_SOURCE},
            )
        subprocess.run(
            [
                *sys.argv[1:],
                "conflict",
                "absent",
                "linked",
                "valid/a.zip",
                *(root / "invalid").iterdir(),
            ],
            cwd=root,
            check=True,
        )


if __name__ == "__main__":
    main()
