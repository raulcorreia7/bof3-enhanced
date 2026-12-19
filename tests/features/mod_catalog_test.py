"""Generate disposable archives for the standalone mod catalog test."""

import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

SCRIPT = "scripts/plugin.luau"
SOURCE = "--!strict\nreturn 1"
THEME_FILE = "theme.toml"
THEME_SOURCE = "color = 1"
MANIFEST = 'api_version = 1\nid = "zulu"\nname = "First theme"\ntheme = "theme.toml"\n'


def write_pack(path: Path, manifest: str, **files: str) -> None:
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("mod.toml", manifest)
        for name, payload in files.items():
            archive.writestr(name, payload)


def valid_packs(root: Path) -> None:
    valid = root / "valid"
    valid.mkdir()
    write_pack(
        valid / "z.pk4",
        MANIFEST.replace("zulu", "alpha-test").replace("First", "Last"),
        **{THEME_FILE: "color = 2"},
    )
    write_pack(valid / "a.pk4", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    for key, text in [
        ("theme", "color = 1"),
        ("profile", "schema_version = 2\n[display.resolution]\ninternal_res = 2"),
    ]:
        filename = f"{key}.toml"
        manifest = (
            MANIFEST.replace("zulu", key)
            .replace("theme =", f"{key} =")
            .replace(THEME_FILE, filename)
        )
        write_pack(valid / ("b.pk4" if key == "theme" else "c.pk4"), manifest, **{filename: text})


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
        bundle / "themes.pk4",
        THEMES_MANIFEST,
        **{
            "assets/themes/lagoon.toml": "backdrop = 1",
            "assets/themes/lagoon.txt": "0123" * 64,
            "assets/themes/orchid.toml": "backdrop = 2",
        },
    )
    write_pack(
        bundle / "languages.pk4",
        LANGUAGES_MANIFEST,
        **{
            "assets/localizations/en.toml": 'tab.game.label = "Game"',
            "assets/localizations/ja-jp.toml": 'tab.game.label = "Game"',
            "assets/localizations/ja-jp.hex": "glyphs",
        },
    )


def invalid_packs(root: Path) -> None:
    invalid = root / "invalid"
    invalid.mkdir()

    # Separate directories prevent duplicate-ID rejection from hiding an invalid fixture.
    def reject(label: str, manifest: str, **files: str) -> None:
        case = invalid / label
        case.mkdir()
        write_pack(case / "mod.pk4", manifest, **files)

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
            MANIFEST + 'profile = "profile.toml"\n',
            MANIFEST + 'id = "other"\n',
            MANIFEST + "[options]\n",
            "[mod]\n" + MANIFEST,
            MANIFEST + "#" * 65536,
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
    textures = 'api_version = 1\nid = "zulu"\nname = "Textures"\ntextures = true\n'
    texture_path = "media/render/8x12-0123456789abcdef.png"
    for i, manifest in enumerate(
        [
            textures.replace("textures = true", "textures = false"),
            textures.replace("textures = true", 'textures = "media/render"'),
            textures + 'theme = "theme.toml"\n',
            textures.replace("Textures", "Missing"),
            textures.replace("Textures", "Bad Name"),
            textures.replace("Textures", "Nested"),
            textures.replace("Textures", "Bad Hash"),
        ]
    ):
        files = {texture_path: b"png-data"}
        if manifest.endswith('theme = "theme.toml"\n'):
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
        write_pack(case / "bundle.pk4", manifest, **files)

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
    reject("unsafe", MANIFEST, **{THEME_FILE: THEME_SOURCE, "../bad": "x"})
    reject("missing", MANIFEST)
    reject("corrupt", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    damaged = invalid / "corrupt" / "mod.pk4"
    damaged.write_bytes(damaged.read_bytes().replace(b"color = 1", b"color = 9"))
    wrong = invalid / "extensions"
    wrong.mkdir()
    write_pack(wrong / "ignored.zip", MANIFEST, **{THEME_FILE: THEME_SOURCE})
    (wrong / "nested").mkdir()
    write_pack(
        wrong / "nested" / "hidden.pk4",
        MANIFEST.replace("zulu", "nested"),
        **{THEME_FILE: THEME_SOURCE},
    )
    (wrong / "broken.pk4").write_bytes(b"bad")
    try:
        (wrong / "symlink.pk4").symlink_to(root / "valid" / "z.pk4")
        (root / "linked").symlink_to(root / "valid", target_is_directory=True)
    except OSError:
        if sys.platform != "win32":
            raise


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        valid_packs(root)
        bundle_packs(root)
        invalid_packs(root)
        (root / "conflict").mkdir()
        for name in ("one", "two", "three"):
            write_pack(root / "conflict" / f"{name}.pk4", MANIFEST, **{THEME_FILE: THEME_SOURCE})
        (root / "limit").mkdir()
        for i in reversed(range(260)):
            key = chr(97 + i // 26) + chr(97 + i % 26)
            write_pack(
                root / "limit" / f"{key}.pk4",
                MANIFEST.replace("zulu", key),
                **{THEME_FILE: THEME_SOURCE},
            )
        subprocess.run(
            [
                sys.argv[1],
                "conflict",
                "absent",
                "linked",
                "valid/a.pk4",
                *(root / "invalid").iterdir(),
            ],
            cwd=root,
            check=True,
        )


if __name__ == "__main__":
    main()
