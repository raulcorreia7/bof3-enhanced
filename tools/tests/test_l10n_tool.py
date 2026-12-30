"""Tests for tools/l10n_tool.py printf specifier parity and disc import validation."""

from __future__ import annotations

import importlib.util
import io
import struct
import sys
import tempfile
import unittest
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


class L10nToolTests(unittest.TestCase):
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

    def test_validate_rejects_printf_specifier_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "source.toml"
            good = root / "good.toml"
            bad = root / "bad.toml"
            src.write_text(
                'version = 1\n[strings]\n"game.shared.0" = "HP %3d/%3d 100% ok{END}"\n',
                encoding="utf-8",
            )
            good.write_text(
                'version = 1\n[strings]\n"game.shared.0" = "PV %3d/%3d 100% bom{END}"\n',
                encoding="utf-8",
            )
            bad.write_text(
                'version = 1\n[strings]\n"game.shared.0" = "PV %3s/%3d 100% bom{END}"\n',
                encoding="utf-8",
            )

            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc_good = l10n_tool.main(["validate", str(good), "--source", str(src)])
            self.assertEqual(rc_good, 0, err.getvalue())

            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc_bad = l10n_tool.main(["validate", str(bad), "--source", str(src)])
            self.assertEqual(rc_bad, 1)
            self.assertIn("printf specifier mismatch", err.getvalue())

    def test_import_reference_checks_printf_parity_and_raw_disc_guidance(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ref = root / "ref.toml"
            trans = root / "fr.toml"
            ref.write_text(
                'version = 1\n[strings]\n"game.shared.1" = "Score %2d{END}"\n',
                encoding="utf-8",
            )
            trans.write_text(
                'version = 1\n[strings]\n"game.shared.1" = "Score %d{END}"\n',
                encoding="utf-8",
            )

            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc_mismatch = l10n_tool.main(
                    [
                        "import",
                        "--source",
                        str(trans),
                        "--region",
                        "FR",
                        "--reference",
                        str(ref),
                        "--validate-only",
                    ]
                )
            self.assertEqual(rc_mismatch, 1)
            self.assertIn("printf specifier mismatch", err.getvalue())

            iso = root / "synthetic_fr.iso"
            _write_minimal_iso(iso, "SLES_013.05;1")

            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc_val = l10n_tool.main(["import", "--source", str(iso), "--validate-only"])
            self.assertEqual(rc_val, 0)
            self.assertIn("ISO9660/2048", out.getvalue())
            self.assertIn("--export-text", err.getvalue())

            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc_pack = l10n_tool.main(["import", "--source", str(iso)])
            self.assertEqual(rc_pack, 1)
            self.assertIn("metadata only", err.getvalue())


if __name__ == "__main__":
    unittest.main()
