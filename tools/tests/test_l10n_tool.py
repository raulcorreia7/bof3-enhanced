"""Exercise localization extraction, disc imports and format validation."""

from __future__ import annotations

import importlib.util
import io
import struct
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "tools/l10n_tool.py"
SPEC = importlib.util.spec_from_file_location("l10n_tool", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
l10n_tool = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = l10n_tool
SPEC.loader.exec_module(l10n_tool)


def _write_minimal_iso(path: Path, entry_name: str = "SLES_013.05;1") -> None:
    """Create a synthetic 20-sector ISO9660/2048 image with a single dummy directory record."""
    sector_size = 2048
    buf = bytearray(sector_size * 20)
    # Primary Volume Descriptor at sector 16.
    pvd = 16 * sector_size
    buf[pvd] = 1
    buf[pvd + 1 : pvd + 6] = b"CD001"
    buf[pvd + 6] = 1
    # Root directory record at PVD + 156: extent LBA 18, size 2048.
    root_rec = pvd + 156
    buf[root_rec] = 34
    struct.pack_into("<I", buf, root_rec + 2, 18)
    struct.pack_into("<I", buf, root_rec + 10, sector_size)
    buf[root_rec + 25] = 0x02

    # Root directory sector at LBA 18 containing one synthetic file entry.
    dir_pos = 18 * sector_size
    raw_name = entry_name.encode("ascii")
    rec_len = 33 + len(raw_name) + (1 if (33 + len(raw_name)) % 2 else 0)
    buf[dir_pos] = rec_len
    struct.pack_into("<I", buf, dir_pos + 2, 19)
    struct.pack_into("<I", buf, dir_pos + 10, 16)
    buf[dir_pos + 25] = 0x00
    buf[dir_pos + 32] = len(raw_name)
    buf[dir_pos + 33 : dir_pos + 33 + len(raw_name)] = raw_name
    path.write_bytes(buf)


def _run_cli(*args: str | Path) -> tuple[int, str, str]:
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        status = l10n_tool.main([str(arg) for arg in args])
    return status, out.getvalue(), err.getvalue()


class OverlayExtractionTests(unittest.TestCase):
    def test_extract_overlay_keeps_adjacent_literals_and_visible_choices(self) -> None:
        strings = {}
        l10n_tool._extract_settings(
            'array<ChoiceOption, 1> opts = {{{"day", "Day", 0}}};'
            '.id="lamp", .label="Light", .help="Hidden details", .menu_help="Keep " "warm", .choices=opts,'
            '.id="internal", .label="Hidden", .menu_page=SettingPage::None,',
            strings,
        )
        l10n_tool._extract_menu(
            '.label_key="tab.video.label", .title="Video", {"Return", "menu.hint.back"},'
            'loc.Text("menu.save", "Save " "now"); builder.Group("Skills & Masters", "group:skills"); '
            'Localize("menu.advanced.label","Advanced")',
            strings,
        )
        self.assertEqual(
            strings,
            {
                "setting.lamp.label": "Light",
                "setting.lamp.help": "Keep warm",
                "setting.lamp.choice.day": "Day",
                "tab.video.label": "Video",
                "menu.hint.back": "Return",
                "menu.save": "Save now",
                "menu.advanced.label": "Advanced",
                "group.skills_masters": "Skills & Masters",
            },
        )


class DiscWorkspaceTests(unittest.TestCase):
    def test_import_only_changed_alias_from_disc_workspace(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ref, trans = root / "ref", root / "trans"
            for folder, title in ((ref, "Initial"), (trans, "Modifié")):
                folder.mkdir()
                (folder / "coverage.tsv").write_text("table\tslots\nphysical.save-title\t1\n")
                (folder / "physical.save-title.toml").write_text(
                    'version = 1\n[strings]\n"physical.save-title.0" = "Initial{END}"\n'
                )
                (folder / "save_title.toml").write_text(
                    'version = 1\n[game.save_title]\n"0" = "' + title + '{END}"\n', encoding="utf-8"
                )
            (trans / "dialogue.toml").write_text(
                'version = 1\n[game.dialogue.area006]\n"4" = "Exemple{NEWLINE}Fin{END}"\n'
            )
            pack = root / "fr.pk4"
            command = ("import", "--source", trans, "--region", "FR", "--changes-only")
            empty = root / "empty"
            empty.mkdir()
            for invalid in (root / "missing", root / "missing.toml", empty):
                status, _, error = _run_cli(*command, "--reference", invalid, "--out", pack)
                self.assertEqual(status, 1)
                self.assertIn("reference", error)
                self.assertFalse(pack.exists())

            status, _, error = _run_cli(*command, "--reference", ref, "--out", pack)
            self.assertEqual(status, 0, error)
            status, output, error = _run_cli("coverage", "--source", ref, "--translation", trans)
            self.assertEqual(status, 0, error)
            self.assertRegex(output, r"total\s+1\s+1\s+100.0%")
            with zipfile.ZipFile(pack) as archive:
                self.assertIn(
                    b"game.dialogue.area006.4", archive.read("assets/localizations/dialogue.toml")
                )
                self.assertNotIn(b"Initial", archive.read("assets/localization.toml"))
                self.assertIn(
                    "Modifié{END}", archive.read("assets/localizations/save_title.toml").decode()
                )

            status, _, error = _run_cli(*command, "--validate-only")
            self.assertEqual(status, 1)
            self.assertIn("requires --reference", error)
            status, _, error = _run_cli(*command, "--reference", trans, "--validate-only")
            self.assertEqual(status, 1)
            self.assertIn("No entries differ", error)

    def test_disc_images_only_support_metadata_inspection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            iso = Path(tmp) / "synthetic_fr.iso"
            _write_minimal_iso(iso)
            status, output, error = _run_cli("import", "--source", iso, "--validate-only")
            self.assertEqual(status, 0, error)
            self.assertIn("ISO9660/2048", output)
            self.assertIn("--export-text", error)
            status, _, error = _run_cli("import", "--source", iso)
            self.assertEqual(status, 1)
            self.assertIn("metadata only", error)


class PrintfParityTests(unittest.TestCase):
    def test_extract_printf_specifiers_and_natural_percents(self) -> None:
        self.assertEqual(
            l10n_tool.extract_printf_specifiers("HP %3d/%3d {COLOR:02}%-8s{NOCOLOR} 100%%"),
            ["%3d", "%3d", "%-8s"],
        )
        self.assertEqual(
            l10n_tool.extract_printf_specifiers("Restores 50% damage and 100% HP"),
            [],
        )
        self.assertIsNone(
            l10n_tool._validate_printf_parity("game.shared.0", "HP %3d/%3d{END}", "PV %3d/%3d{END}")
        )
        self.assertIsNotNone(
            l10n_tool._validate_printf_parity("game.shared.0", "HP %3d/%3d{END}", "PV %3d{END}")
        )
        self.assertIsNotNone(l10n_tool._validate_printf_parity("game.shared.0", "Lv %2d", "Nv %2s"))
        self.assertIsNotNone(l10n_tool._validate_printf_parity("game.shared.0", "%s %2d", "%2d %s"))

    def test_validate_and_import_preserve_format_and_control_markers(self) -> None:
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        ref, trans = root / "ref.toml", root / "fr.toml"
        catalog = 'version = 1\n[strings]\n"game.shared.0" = "{}"\n'
        ref.write_text(catalog.format("HP %3d/%3d 100% ok{END}"), encoding="utf-8")
        commands = (
            ("validate", trans, "--source", ref),
            ("import", "--source", trans, "--reference", ref, "--validate-only"),
        )
        for translated, issue in (
            ("PV %3d/%3d 100% bom{END}", ""),
            ("PV %3s/%3d 100% bom{END}", "printf specifier mismatch"),
            ("PV %d/%3d 100% bom{END}", "printf specifier mismatch"),
            ("PV %3d/%3d 100% bom{WAIT}", "control"),
        ):
            trans.write_text(catalog.format(translated), encoding="utf-8")
            for command in commands:
                with self.subTest(command=command[0], translated=translated):
                    status, _, error = _run_cli(*command)
                    self.assertEqual(status, 1 if issue else 0, error)
                    self.assertRegex(error, issue or "^$")


if __name__ == "__main__":
    unittest.main()
