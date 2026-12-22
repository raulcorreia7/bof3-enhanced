"""Validate GitHub Actions workflows, composite actions, and Android CMake presets."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

try:
    import yaml
except ModuleNotFoundError:  # pragma: no cover
    yaml = None

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SHA_PIN_RE = re.compile(r"^[^@]+@[0-9a-f]{40}$")
ANDROID_EXPECTED_ABIS = {
    "android-arm64": "arm64-v8a",
    "android-x86_64": "x86_64",
}


@unittest.skipIf(yaml is None, "PyYAML is required to validate workflow YAML files")
class WorkflowValidationTest(unittest.TestCase):
    def _iter_yaml_files(self) -> list[Path]:
        files = sorted((REPO_ROOT / ".github/workflows").glob("*.y*ml"))
        files.extend(sorted((REPO_ROOT / ".github/actions").glob("*/action.y*ml")))
        return files

    def _collect_uses(self, node: object) -> list[str]:
        found: list[str] = []
        if isinstance(node, dict):
            uses = node.get("uses")
            if isinstance(uses, str):
                found.append(uses)
            for value in node.values():
                found.extend(self._collect_uses(value))
        elif isinstance(node, list):
            for item in node:
                found.extend(self._collect_uses(item))
        return found

    def test_workflows_and_actions_parse_and_pin_third_party_actions(self) -> None:
        files = self._iter_yaml_files()
        self.assertGreaterEqual(len(files), 8)
        for path in files:
            doc = yaml.safe_load(path.read_text(encoding="utf-8"))
            self.assertIsInstance(doc, dict, str(path))
            for uses in self._collect_uses(doc):
                if uses.startswith("./.github/"):
                    target = REPO_ROOT / uses.removeprefix("./")
                    self.assertTrue(target.exists(), f"{path}: missing local ref {uses}")
                else:
                    self.assertRegex(uses, SHA_PIN_RE, f"{path}: unpinned action {uses}")

    def test_composite_actions_define_bash_shell_for_run_steps(self) -> None:
        for path in sorted((REPO_ROOT / ".github/actions").glob("*/action.y*ml")):
            doc = yaml.safe_load(path.read_text(encoding="utf-8"))
            steps = doc.get("runs", {}).get("steps", [])
            self.assertTrue(steps, f"{path}: empty composite action")
            for step in steps:
                if "run" in step:
                    self.assertIn("shell", step, f"{path}: run step missing shell")

    def test_release_and_android_enforce_movie_asset_guard(self) -> None:
        release_text = (REPO_ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        android_wf_text = (REPO_ROOT / ".github/workflows/android.yml").read_text(encoding="utf-8")
        android_py_text = (REPO_ROOT / "android/build.py").read_text(encoding="utf-8")
        self.assertIn("tools/check_release_assets.py", release_text)
        self.assertIn("tools/check_release_assets.py", android_wf_text)
        self.assertIn("verify_archive(aligned)", android_py_text)

    def test_android_presets_use_shared_cpp_runtime(self) -> None:
        presets = json.loads((REPO_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        configure_by_name = {p["name"]: p for p in presets["configurePresets"]}
        build_names = {p["name"] for p in presets["buildPresets"]}
        for preset_name, abi in ANDROID_EXPECTED_ABIS.items():
            self.assertIn(preset_name, configure_by_name)
            self.assertIn(preset_name, build_names)
            preset = configure_by_name[preset_name]
            cache = preset.get("cacheVariables", {})
            parent_name = preset.get("inherits")
            if isinstance(parent_name, str) and parent_name in configure_by_name:
                merged = dict(configure_by_name[parent_name].get("cacheVariables", {}))
                merged.update(cache)
                cache = merged
            self.assertEqual(cache.get("ANDROID_ABI"), abi)
            self.assertEqual(cache.get("ANDROID_STL"), "c++_shared")


if __name__ == "__main__":
    unittest.main()
