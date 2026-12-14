"""Classic symbol-check parsing tests (Mach-O underscore normalization)."""

from __future__ import annotations

import sys
import tempfile
import unittest
from importlib import import_module
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

check_classic_symbols = import_module("check_classic_symbols")


class GameImportsTest(unittest.TestCase):
    def test_fortified_libc_still_rejects_unexpected_calls(self) -> None:
        imports = "__stack_chk_guard\n__memcpy_chk@GLIBC_2.3.4\n__sprintf_chk\n__strcat_chk\n__strcpy_chk\n"
        with patch("subprocess.check_output", return_value=imports) as nm:
            check_classic_symbols.check_game_imports(Path("classic"), Path("objects"), "nm")
            nm.return_value += "__read_chk\n"
            with self.assertRaisesRegex(ValueError, "__read_chk"):
                check_classic_symbols.check_game_imports(Path("classic"), Path("objects"), "nm")


class ClassicLinkMapTest(unittest.TestCase):
    def test_requires_native_game_and_rejects_enhanced_inputs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "classic.map"
            valid = "src/game/decomp/CMakeFiles/native_game.dir/main.c.o:(.text)\n  SYS_Main\n"
            path.write_text(valid)
            check_classic_symbols.check_link_map(path)
            for extra in (
                "lib/libLuau.VM.a(lstate.cpp.o)",
                "lib/libbof3_engine.a(unknown.cpp.o)",
                "src/game/CMakeFiles/bof3_game_cheats.dir/cheats.c.o",
                "src/game/decomp/CMakeFiles/native_game_widescreen.dir/main.c.o",
                "lib/libbof3_core.a(rewind.cpp.o)",
                "lib/libbof3_frontend.a(ui2d_sdl3.cpp.o)",
            ):
                with self.subTest(extra=extra):
                    path.write_text(valid + extra)
                    with self.assertRaisesRegex(ValueError, "Enhanced input"):
                        check_classic_symbols.check_link_map(path)

            path.write_text("SYS_Main\n")
            with self.assertRaisesRegex(ValueError, "Missing native_game"):
                check_classic_symbols.check_link_map(path)


class ScriptBoundaryTest(unittest.TestCase):
    def test_stripped_targets_reject_script_runtime(self) -> None:
        for mode in ("classic", "headless", "none"):
            for name in ("Luau::compile", "lua_newstate", "luaL_error", "luau_load"):
                with (
                    self.subTest(mode=mode, name=name),
                    patch.object(
                        check_classic_symbols, "_read_defined_symbols", return_value=[name]
                    ),
                ):
                    _, hits = check_classic_symbols.inspect_binary(Path("app"), "nm", mode)
                    self.assertIn(("script_runtime", name), hits)


class ParseDefinedSymbolsTest(unittest.TestCase):
    def test_macho_prefixed_symbols_match_required_game_group(self) -> None:
        stdout = (
            "_SYS_Main T 0000000000000000\n"
            "_machine::Machine::Create T 0000000000000010\n"
            "___Z13some_mangled_v T 0000000000000020\n"
        )
        defined = check_classic_symbols._parse_defined_symbols(stdout)
        self.assertIn("SYS_Main", defined)
        game = dict(check_classic_symbols.REQUIRED_PATTERNS)["game"]
        self.assertTrue(any(game.search(line) for line in defined))

    def test_elf_symbols_unchanged(self) -> None:
        stdout = "SYS_Main T 0000000000000000\n"
        defined = check_classic_symbols._parse_defined_symbols(stdout)
        self.assertEqual(defined, ["SYS_Main"])

    def test_undefined_symbols_excluded(self) -> None:
        stdout = "_SYS_Main U\nSYS_Main U\n"
        defined = check_classic_symbols._parse_defined_symbols(stdout)
        self.assertEqual(defined, [])
