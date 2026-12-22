"""Tests for the WebAssembly browser shell, CMake presets, and Makefile verbs."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent


class WASMShellAndDXTest(unittest.TestCase):
    def test_web_shell_files_exist_and_avoid_bundled_assets(self) -> None:
        web_dir = REPO_ROOT / "web"
        for name in ("index.html", "shell.js", "styles.css", "README.md"):
            self.assertTrue((web_dir / name).is_file(), f"missing web/{name}")

        html = (web_dir / "index.html").read_text(encoding="utf-8")
        self.assertIn('id="canvas"', html)
        self.assertIn('accept=".cue,.bin,.iso"', html)
        self.assertIn('accept=".mcr,.mcd,.srm"', html)
        self.assertIn("{{{ SCRIPT }}}", html)

        js = (web_dir / "shell.js").read_text(encoding="utf-8")
        self.assertIn("IDBFS", js)
        self.assertIn("/disc", js)
        self.assertIn("/saves", js)

    def test_cmake_presets_define_wasm_targets(self) -> None:
        data = json.loads((REPO_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        configure_names = {entry["name"] for entry in data["configurePresets"]}
        build_names = {entry["name"] for entry in data["buildPresets"]}
        test_names = {entry["name"] for entry in data["testPresets"]}
        for preset in ("wasm-dev", "wasm-release"):
            self.assertIn(preset, configure_names)
            self.assertIn(preset, build_names)
            self.assertIn(preset, test_names)

        by_name = {entry["name"]: entry for entry in data["configurePresets"]}
        dev_vars = by_name["wasm-dev"]["cacheVariables"]
        self.assertEqual(dev_vars["BOF3_USE_LIBCURL"], "OFF")
        self.assertEqual(dev_vars["BOF3_RETROACHIEVEMENTS"], "OFF")
        self.assertEqual(dev_vars["BOF3_CLASSIC"], "OFF")

    def test_makefile_declares_universal_verbs(self) -> None:
        makefile = (REPO_ROOT / "Makefile").read_text(encoding="utf-8")
        targets = set(re.findall(r"^([a-z0-9-]+):(?!=)", makefile, re.MULTILINE))
        expected = {
            "help",
            "doctor",
            "setup",
            "sync",
            "dev",
            "build",
            "release",
            "run",
            "run-dev",
            "test",
            "test-asan",
            "test-rpi3",
            "test-steamdeck",
            "wasm-dev",
            "wasm-release",
            "test-wasm",
            "format",
            "lint",
            "check-fast",
            "check",
            "bench",
            "clean",
            "distclean",
        }
        missing = expected - targets
        self.assertEqual(missing, set(), f"Missing Makefile verbs: {sorted(missing)}")


if __name__ == "__main__":
    unittest.main()
