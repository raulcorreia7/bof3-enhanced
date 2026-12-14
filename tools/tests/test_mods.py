"""Loose authoring projects with synthetic references only."""

import io
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from mods.check import check, main  # noqa: E402

BASE = """id = "beacon"
version = "1.0"
edition = "enhanced"
api = 1
schema = 1
dependencies = []
capabilities = []
"""
MASK = """
[[overrides]]
kind = "brightmap"
target = "lamp"
path = "assets/mask.png"
"""
BRIGHT = BASE.replace("capabilities = []", 'capabilities = ["brightmap"]') + MASK


class ModTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.manifest = self.root / "mod.toml"
        (self.root / "assets").mkdir()

    def test_optional_brightmap(self):
        for manifest in (BASE, BRIGHT):
            with self.subTest(manifest=manifest):
                if manifest == BRIGHT:
                    (self.root / "assets/mask.png").write_bytes(b"placeholder")
                self.manifest.write_text(manifest)
                output = io.StringIO()
                with redirect_stdout(output):
                    self.assertEqual(main([str(self.root)]), 0)
                self.assertIn("Runtime compatibility unverified", output.getvalue())

    def test_texture_model_and_mask(self):
        for name in ("mask.png", "lamp.png", "lamp.glb"):
            (self.root / "assets" / name).write_bytes(b"placeholder")
        self.manifest.write_text(
            BRIGHT.replace('["brightmap"]', '["brightmap", "texture", "model"]')
            + MASK.replace("brightmap", "texture").replace("mask.png", "lamp.png")
            + MASK.replace("brightmap", "model").replace("mask.png", "lamp.glb")
        )
        check([self.root])

    def test_invalid_metadata(self):
        for field in (
            'edition = "classic"',
            "api = true",
            "schema = 2",
            'id = "../x"',
            'version = ""',
            'capabilities = ["native"]',
            'dependencies = ["x","x"]',
        ):
            key = field.split()[0]
            lines = [field if line.startswith(key) else line for line in BASE.splitlines()]
            self.manifest.write_text("\n".join(lines))
            with self.subTest(field=field), self.assertRaises(ValueError):
                check([self.root])

    def test_missing_and_malformed_manifest(self):
        for content in (None, b"bad =", b"\xff", b"#" * 262145):
            if content:
                self.manifest.write_bytes(content)
            errors = io.StringIO()
            with redirect_stderr(errors):
                self.assertEqual(main([str(self.root)]), 1)
            self.assertIn("mod.toml", errors.getvalue())

    def test_invalid_references(self):
        (self.root / "assets/mask.png").write_bytes(b"placeholder")
        for manifest, message in (
            (BASE + MASK, "undeclared"),
            (BRIGHT + MASK, "duplicate brightmap target"),
            (BRIGHT + MASK.replace("lamp", "other").replace("mask", "MASK"), "duplicate asset"),
            (BRIGHT.replace("mask.png", "missing.png"), "missing"),
            (BRIGHT.replace("mask.png", "mask.dll"), "invalid brightmap"),
            (BRIGHT.replace("mask.png", "../mask.png"), "unsafe path"),
            (BRIGHT.replace("assets/", "/assets/"), "invalid brightmap"),
        ):
            self.manifest.write_text(manifest)
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                check([self.root])

    def test_symlink_directory(self):
        (self.root / "assets/link").symlink_to(self.root, target_is_directory=True)
        self.manifest.write_text(BRIGHT.replace("mask.png", "link/mask.png"))
        with self.assertRaisesRegex(ValueError, "symlink"):
            check([self.root])

    def test_script_directive_only(self):
        (self.root / "scripts").mkdir()
        path = self.root / "scripts/main.luau"
        manifest = BASE + 'scripts = ["scripts/main.luau"]'
        self.manifest.write_text(manifest)
        with self.assertRaisesRegex(ValueError, "capability"):
            check([self.root])
        self.manifest.write_text(manifest.replace("capabilities = []", 'capabilities = ["luau"]'))
        path.write_bytes(b"--!strictly\n")
        with self.assertRaisesRegex(ValueError, "--!strict"):
            check([self.root])
        path.write_bytes(b"--!strict\r\nintentionally invalid syntax !")
        check([self.root])

    def test_dependency_closure(self):
        other = self.root / "other"
        other.mkdir()
        self.manifest.write_text(BASE.replace("dependencies = []", 'dependencies = ["other"]'))
        with self.assertRaisesRegex(ValueError, "missing dependencies"):
            check([self.root])
        (other / "mod.toml").write_text(BASE)
        with self.assertRaisesRegex(ValueError, "duplicate mod id"):
            check([self.root, other])
        second = BASE.replace("beacon", "other")
        (other / "mod.toml").write_text(second)
        check([self.root, other])
        (other / "mod.toml").write_text(
            second.replace("dependencies = []", 'dependencies = ["beacon"]')
        )
        with self.assertRaisesRegex(ValueError, "dependency cycle"):
            check([self.root, other])
