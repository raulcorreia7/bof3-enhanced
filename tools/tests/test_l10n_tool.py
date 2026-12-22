"""Unit tests for tools/l10n_tool.py."""

from __future__ import annotations

import importlib.util
import tempfile
import unittest
import zipfile
from pathlib import Path

TOOL_PATH = Path(__file__).resolve().parents[1] / "l10n_tool.py"
SPEC = importlib.util.spec_from_file_location("l10n_tool", TOOL_PATH)
assert SPEC is not None and SPEC.loader is not None
l10n_tool = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(l10n_tool)


class L10nToolTest(unittest.TestCase):
    def test_validate_flat_and_nested_catalogs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cat = root / "localization.toml"
            cat.write_text(
                'version = 1\n\n[strings]\n"title.settings" = "Opções"\n\n'
                '[game.item]\n"1" = "Erva"\n\n[master]\n"0" = "Bunyan"\n',
                encoding="utf-8",
            )
            self.assertEqual(l10n_tool.main(["validate", str(cat)]), 0)
            bad = root / "bad.toml"
            bad.write_text('version = 2\n[strings]\n"a" = "b"\n', encoding="utf-8")
            self.assertNotEqual(l10n_tool.main(["validate", str(bad)]), 0)

    def test_validate_source_marker_parity_and_plain_names(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "src"
            trans = root / "trans"
            src.mkdir()
            trans.mkdir()
            (src / "dialogue.toml").write_text(
                'version = 1\n[strings]\n'
                '"slus-00422.bin.a.emi.0.dialogue.0" = "Hi{COLOR:02}!{END}"\n'
                '"slus-00422.bin.etc.game.emi.0.items.1" = "Herb{END}{END}"\n',
                encoding="utf-8",
            )
            (trans / "ok.toml").write_text(
                'version = 1\n[strings]\n'
                '"slus-00422.bin.a.emi.0.dialogue.0" = "Olá{COLOR:02}!{END}"\n'
                '"slus-00422.bin.etc.game.emi.0.items.1" = "Erva"\n',
                encoding="utf-8",
            )
            self.assertEqual(
                l10n_tool.main(["validate", str(trans / "ok.toml"), "--source", str(src)]), 0
            )
            (trans / "bad.toml").write_text(
                'version = 1\n[strings]\n'
                '"slus-00422.bin.a.emi.0.dialogue.0" = "Olá!{END}"\n',
                encoding="utf-8",
            )
            self.assertNotEqual(
                l10n_tool.main(["validate", str(trans / "bad.toml"), "--source", str(src)]), 0
            )

    def test_validate_font_and_pack_pk4(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            in_dir = root / "in"
            in_dir.mkdir()
            (in_dir / "localization.toml").write_text(
                'version = 1\n[strings]\n"title.settings" = "設定"\n',
                encoding="utf-8",
            )
            (in_dir / "items.toml").write_text(
                'version = 1\n[game.item]\n"1" = "やくそう"\n',
                encoding="utf-8",
            )
            hex_path = root / "ja.hex"
            hex_path.write_text(
                "\n".join(
                    f"{ord(ch):04X}:{'0000' * 16}"
                    for ch in ("設", "定", "や", "く", "そ", "う")
                )
                + "\n",
                encoding="utf-8",
            )
            out_pk4 = root / "locale-ja.pk4"
            rc = l10n_tool.main(
                [
                    "pack",
                    "--id",
                    "locale-ja",
                    "--name",
                    "日本語",
                    "--input",
                    str(in_dir),
                    "--out",
                    str(out_pk4),
                    "--font",
                    str(hex_path),
                ]
            )
            self.assertEqual(rc, 0)
            with zipfile.ZipFile(out_pk4) as zf:
                names = set(zf.namelist())
                self.assertIn("mod.toml", names)
                self.assertIn("assets/localization.toml", names)
                self.assertIn("assets/localizations/items.toml", names)
                self.assertIn("assets/localization.hex", names)

    def test_extract_overlay_and_coverage(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            repo = Path(__file__).resolve().parents[2]
            overlay = root / "overlay-en.toml"
            self.assertEqual(
                l10n_tool.main(["extract-overlay", "--repo", str(repo), "--out", str(overlay)]), 0
            )
            entries, errs = l10n_tool.load_catalog_file(overlay)
            self.assertEqual(errs, [])
            self.assertIn("setting.video.ui_font.label", entries)
            self.assertEqual(
                l10n_tool.main(["coverage", "--source", str(overlay), "--translation", str(overlay)]),
                0,
            )


if __name__ == "__main__":
    unittest.main()
