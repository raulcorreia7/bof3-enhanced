"""Run the mod manager with independent local archives and no game files."""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from pack_fixture import MANIFEST, SCRIPT, THEME_FILE, write_pack

MODULE = "--!strict\nreturn {api_version=1,on_victory=function() return nil end}"
PROFILE = "schema_version = 1\n[display.resolution]\ninternal_res = 2\n"
THEME = '[ui]\nstyle="modern"\n' + "".join(
    f"{key}=123\n"
    for key in [
        "backdrop",
        "rail",
        "card",
        "card_active",
        "border",
        "accent",
        "text_primary",
        "text_secondary",
        "text_muted",
        "danger",
    ]
)
LOCALIZATION = "assets/localization.toml"


def language_packs(root: Path) -> None:
    base = root / "language-root/languages"
    user = root / "language-config/languages"
    base.mkdir(parents=True)
    user.mkdir(parents=True)
    write_pack(
        base / "languages.zip",
        'api_version = 1\nid = "languages"\nname = "Languages"\n'
        '\n[[languages]]\nid = "locale-de-de"\nname = "German"\n'
        '\n[[languages]]\nid = "locale-fr-fr"\nname = "French"\n',
        **{
            "assets/localizations/de-de.toml": 'version = 1\n[strings]\n"tab.game.label" = "Spiel"\n',
            "assets/localizations/fr-fr.toml": 'version = 1\n[strings]\n"tab.game.label" = "Jeu"\n',
        },
    )
    write_pack(
        user / "languages.zip",
        'api_version = 1\nid = "languages"\nname = "Languages"\n'
        '\n[[languages]]\nid = "locale-de-de"\nname = "German (updated)"\n',
        **{
            "assets/localizations/de-de.toml": 'version = 1\n[strings]\n"tab.game.label" = "Spiel"\n',
        },
    )


def localization_packs(root: Path) -> None:
    directory = root / "locales/mods"
    directory.mkdir(parents=True)
    for key, version, label in (
        ("pt", 1, "Jogo"),
        ("es", 1, "Juego"),
        ("strict", 1, "Play"),
        ("invalid", 2, "Game"),
    ):
        manifest = (
            MANIFEST.replace("zulu", key)
            .replace("theme =", "localization =")
            .replace(THEME_FILE, LOCALIZATION)
        )
        if key == "strict":
            manifest += 'dependencies = ["! es"]\n'
        catalog = f'version = {version}\n[strings]\n"tab.game.label" = "{label}"\n'
        write_pack(directory / f"{key}.zip", manifest, **{LOCALIZATION: catalog})


def media_packs(root: Path) -> None:
    directory = root / "external"
    directory.mkdir()
    for folder, key, entry, payload in (
        (directory, "chosen", "media/xa/pcm16-v1", "1"),
        (directory, "opening", "media/movies/opening.mpg", "A"),
        (directory, "score", "emi/bin/etc/demo.emi/1", "B"),
        (directory, "disabled", "media/movies/opening.mpg", "C"),
        (root, "chosen", "media/xa/pcm16-v1", "D"),
    ):
        order = "priority = 2\n" if key == "chosen" else ""
        write_pack(
            folder / f"{key}.zip",
            f'api_version = 1\nid = "{key}"\nname = "{key}"\ntextures = true\n' + order,
            **{
                "media/shared": payload,
                "media/render/8x8-0123456789abcdef.png": b"png-data",
                entry: payload,
                f"media/{key}": payload,
            },
        )


def texture_packs(root: Path) -> None:
    directory = root / "textures/mods"
    directory.mkdir(parents=True)
    manifest = (
        'api_version = 1\nid = "ui-fonts"\nname = "UI Fonts"\n'
        'description = "4x UI and font textures."\n'
        'profile = "profile.toml"\ntextures = true\n'
    )
    write_pack(
        directory / "ui-fonts.zip",
        manifest,
        **{
            "profile.toml": PROFILE,
            "media/render/8x12-0123456789abcdef.png": b"png-data",
        },
    )

    write_pack(
        directory / "world.zip",
        'api_version = 1\nid = "world"\nname = "World"\ntextures = true\n',
        **{"media/render/8x8-0123456789abcdef.png": b"png-data"},
    )


def scripted_packs(root: Path) -> None:
    directory = root / "scripted/mods"
    directory.mkdir(parents=True)
    setting = '[[settings]]\nkey="bonus"\nlabel="Bonus"\ntype="choice"\nchoices=["low","high"]\ndefault="low"\n'
    for key, extra in (
        ("beta", 'dependencies = ["zeta"]\n'),
        ("foe", 'dependencies = ["! zeta"]\n'),
        ("internalsmod", 'internals = ["party.gold"]\nversion = "1.0"\nauthor = "A"\n' + setting),
        ("zeta", ""),
    ):
        manifest = f'api_version = 1\napi = 1\nid = "{key}"\nname = "{key}"\n{extra}'
        write_pack(directory / f"{key}.zip", manifest, **{"scripts/control.luau": "return"})


def default_asset_packs(root: Path) -> None:
    directory = root / "defaults/mods"
    directory.mkdir(parents=True)
    hud_manifest = (
        'schema = 1\nid = "widescreen-hud"\nname = "Widescreen HUD"\n'
        'default_enabled = true\nui_layout = "hud_layout.toml"\n'
    )
    hud_layout = 'schema = 1\n[profiles."16:9"]\ndialog_max_width = 0.66\n'
    write_pack(
        directory / "widescreen-hud.zip",
        hud_manifest,
        **{"hud_layout.toml": hud_layout},
    )
    script_manifest = (
        'schema = 1\napi = 1\nid = "script-default"\n'
        'name = "Script Default"\ndefault_enabled = true\n'
    )
    write_pack(
        directory / "script-default.zip",
        script_manifest,
        **{"scripts/control.luau": "return\n"},
    )


def ui_packs(root: Path) -> None:
    def rgba(side: int) -> bytes:
        pixels = b"\x31\x27\x66\xff" * side * side
        header = b"\xabKTX 20\xbb\r\n\x1a\n" + struct.pack(
            "<13I2Q", 37, 1, side, side, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0
        )
        return header + struct.pack("<3Q", 104, len(pixels), len(pixels)) + pixels

    target = root / "ui-packs"
    loose = target / "face"
    (loose / "fonts").mkdir(parents=True)
    manifest = 'schema = 1\nid = "{0}"\nname = "{0}"\n'
    (loose / "mod.toml").write_text(manifest.format("face"))
    for name, path, side in (
        ("sheet", "font_page", 1024),
        ("icons", "icons/8x8/6", 16),
        ("invalid", "icons/8x8/0", 9),
    ):
        order = 'dependencies = ["sheet"]\npriority = -1\n' if name == "icons" else ""
        files = {f"ui/{path}.ktx2": rgba(side), "ui/shared": bytes([2 if name == "icons" else 1])}
        if name == "sheet":
            order += 'theme = "theme.toml"\nprofile = "profile.toml"\n'
            files.update({"theme.toml": THEME.encode(), "profile.toml": PROFILE.encode()})
        write_pack(target / f"{name}.zip", manifest.format(name) + order, **files)
    write_pack(
        target / "combo.zip",
        manifest.format("combo") + 'dependencies = ["face", "icons", "? absent", "! other"]\n',
    )
    write_pack(target / "other.zip", manifest.format("other") + 'dependencies = ["? sheet"]\n')
    write_pack(
        target / "broken.zip", manifest.format("broken") + 'dependencies = ["face", "missing"]\n'
    )
    write_pack(target / "icons.pk4", manifest.format("icons"), **{"ui/icons/8x8/6.ktx2": rgba(8)})


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        localization_packs(root)
        ui_packs(root)
        language_packs(root)
        scripted_packs(root)
        texture_packs(root)
        media_packs(root)
        default_asset_packs(root)
        for directory, key, label in (
            ("bundle/mods", "bundled", "Bundled pack"),
            ("bundle/mods", "shared", "Bundled version"),
            ("bundle-settings/mods", "installed", "Installed pack"),
            ("bundle-settings/mods", "shared", "Installed version"),
        ):
            target = root / directory
            target.mkdir(parents=True, exist_ok=True)
            manifest = MANIFEST.replace('id = "zulu"', f'id = "{key}"')
            manifest = manifest.replace('name = "First theme"', f'name = "{label}"')
            write_pack(target / f"{key}.zip", manifest, **{THEME_FILE: THEME})
        for directory in ("mods", "updated/mods"):
            target = root / directory
            target.mkdir(parents=True)
            write_pack(
                target / "ignored-script.zip",
                'api_version = 1\nid = "alpha"\nname = "Ignored script"\nscript = "scripts/plugin.luau"\n',
                **{SCRIPT: MODULE},
            )
            profile_manifest = (
                MANIFEST.replace("zulu", "fast-profile")
                .replace("theme =", "profile =")
                .replace(THEME_FILE, "profile.toml")
            )
            write_pack(
                target / "fast-profile.zip",
                profile_manifest,
                **{"profile.toml": PROFILE + ("\n" if directory == "mods" else "")},
            )
            for key, pixels in (("sky", "0" * 256), ("sun2", "1" * 256), ("void", "4" * 256)):
                manifest = MANIFEST.replace("zulu", key)
                asset = "assets/ui/emblem.txt"
                write_pack(
                    target / f"{key}.zip",
                    manifest + f'emblem = "{asset}"\n',
                    **{"theme.toml": THEME, asset: pixels},
                )
            for key, path in (("absent", "assets/ui/emblem.txt"), ("external", "../outside")):
                write_pack(
                    target / f"{key}.zip",
                    manifest.replace("void", key) + f'emblem = "{path}"\n',
                    **{"theme.toml": THEME},
                )
        subprocess.run(sys.argv[1:], cwd=root, check=True)


if __name__ == "__main__":
    main()
