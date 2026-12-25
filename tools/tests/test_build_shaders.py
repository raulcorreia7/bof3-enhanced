"""Unit tests for the unified cross-platform shader compiler."""

from __future__ import annotations

import importlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
build_shaders = importlib.import_module("build_shaders")


class BuildShadersTest(unittest.TestCase):
    def test_format_xxd_bytes_wraps_at_32_and_omits_trailing_comma(self) -> None:
        self.assertEqual(build_shaders.format_xxd_bytes(b""), "")
        self.assertEqual(
            build_shaders.format_xxd_bytes(bytes([0x03, 0x02, 0xFF])),
            "  0x03, 0x02, 0xff",
        )
        data = bytes(range(34))
        lines = build_shaders.format_xxd_bytes(data).splitlines()
        self.assertEqual(len(lines), 2)
        self.assertTrue(lines[0].startswith("  0x00, 0x01,"))
        self.assertTrue(lines[0].endswith("0x1f,"))
        self.assertEqual(lines[1], "  0x20, 0x21")

    def test_render_enhanced_and_classic(self) -> None:
        enhanced_data = {
            symbol: b"\x03\x02\x23\x07" for _, symbol, _ in build_shaders.ENHANCED_SHADERS
        }
        header, source = build_shaders.render_enhanced(enhanced_data)
        self.assertIn("namespace platform::gfx", header)
        self.assertIn('extern "C"', header)
        self.assertIn("extern const uint8_t kPsxVertSpv[];", header)
        self.assertIn("extern const size_t kPsxMsaaBlendFragSpvLen;", header)
        self.assertIn("  0x03, 0x02, 0x23, 0x07\n};", source)
        self.assertIn("const size_t kUpscaleMmpxCompSpvLen = 4U;", source)

        classic_data = {symbol: b"\x01\x02" for _, symbol, _ in build_shaders.CLASSIC_SHADERS}
        classic_header = build_shaders.render_classic(classic_data)
        self.assertIn("namespace platform::gfx {", classic_header)
        self.assertIn("inline constexpr std::uint8_t kPsxVertSpv[] = {0x01,0x02,};", classic_header)

    def test_main_generate_and_check(self) -> None:
        fake_classic = {symbol: b"\xaa\xbb" for _, symbol, _ in build_shaders.CLASSIC_SHADERS}
        with tempfile.TemporaryDirectory() as tmp:
            header = Path(tmp) / "psx_spv.h"
            stamp = Path(tmp) / "psx_spv.stamp"
            with patch.object(build_shaders, "compile_table", return_value=fake_classic):
                rc = build_shaders.main(
                    ["--target", "classic", "--out", str(header), "--stamp", str(stamp)]
                )
                self.assertEqual(rc, 0)
                self.assertTrue(header.is_file())
                self.assertTrue(stamp.is_file())
                self.assertEqual(
                    build_shaders.main(["--target", "classic", "--out", str(header), "--check"]),
                    0,
                )
                header.write_text("stale\n", encoding="utf-8")
                self.assertEqual(
                    build_shaders.main(["--target", "classic", "--out", str(header), "--check"]),
                    1,
                )


if __name__ == "__main__":
    unittest.main()
