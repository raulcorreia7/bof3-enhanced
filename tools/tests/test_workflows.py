"""Validate GitHub Actions workflows, composite actions, GARM runner expressions, and Android presets."""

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
HOSTED_FALLBACK_RE = re.compile(
    r"\|\|\s*(?:'(?:ubuntu-26\.04|ubuntu-24\.04|ubuntu-26\.04-arm|windows-2025|macos-latest)'|matrix\.os)"
)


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
        self.assertGreaterEqual(len(files), 7)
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

    def test_every_workflow_job_uses_garm_native_runs_on_expression(self) -> None:
        wf_dir = REPO_ROOT / ".github/workflows"
        for wf_name in ("check.yml", "release.yml", "release-game-module.yml", "android.yml"):
            text = (wf_dir / wf_name).read_text(encoding="utf-8")
            self.assertNotIn("resolve-runners", text, wf_name)
            self.assertNotIn("RUNNER_PROBE_TOKEN", text, wf_name)
            doc = yaml.safe_load(text)
            for job_name, job in doc["jobs"].items():
                if "uses" in job:
                    continue
                runs_on = str(job.get("runs-on", ""))
                condition = str(job.get("if", ""))
                ctx = f"{wf_name}:{job_name}"
                if runs_on.strip() in {"ubuntu-24.04", "ubuntu-26.04", "ubuntu-slim"}:
                    continue
                self.assertIn("github.event_name != 'pull_request_target'", runs_on, ctx)
                self.assertIn("github.actor == github.repository_owner", runs_on, ctx)
                self.assertIn(
                    "github.event.pull_request.head.repo.full_name == github.repository",
                    runs_on,
                    ctx,
                )
                self.assertIn("vars.USE_GITHUB_HOSTED_RUNNERS != 'true'", runs_on, ctx)
                self.assertRegex(runs_on, HOSTED_FALLBACK_RE, ctx)
                self.assertNotRegex(
                    condition,
                    r"vars\.(?:SELF_HOSTED|DESKTOP)_[A-Z0-9_]*\s*!=\s*''",
                    ctx,
                )

    def test_no_private_runner_names_or_private_repos_in_github_dir(self) -> None:
        for path in sorted((REPO_ROOT / ".github").rglob("*")):
            if not path.is_file():
                continue
            text = path.read_text(encoding="utf-8").lower()
            self.assertNotIn("athena", text, str(path))
            self.assertNotIn("openbof3", text, str(path))
            self.assertNotIn("bof3-studio", text, str(path))

    def test_no_private_refs_pillow_or_prose_dashes(self) -> None:
        private_terms = (
            "remaster" + "-assets",
            "cerb" + "erus",
            "ath" + "ena",
            "raulcorreia" + ".dev",
            "/home/" + "rcorreia",
            "~/bof3-" + "studio",
        )
        pillow_re = re.compile(r"(?im)(?:^\s*(?:from\s+pil\b|import\s+pil\b)|[\"']pillow\b)")
        em_dash = "\u2014"
        en_dash = "\u2013"
        spaced_double_dash = " " + "--" + " "

        for base in (REPO_ROOT / ".github", REPO_ROOT / "docs"):
            if not base.exists():
                continue
            for path in sorted(base.rglob("*")):
                if not path.is_file() or path.suffix.lower() not in {
                    ".md",
                    ".yml",
                    ".yaml",
                    ".txt",
                }:
                    continue
                text = path.read_text(encoding="utf-8", errors="replace")
                lowered = text.lower()
                for term in private_terms:
                    self.assertNotIn(term, lowered, f"{path}: private ref {term}")
                if path.suffix.lower() == ".md":
                    in_fence = False
                    for lineno, line in enumerate(text.splitlines(), 1):
                        stripped = line.lstrip()
                        if stripped.startswith("```"):
                            in_fence = not in_fence
                            continue
                        if in_fence:
                            continue
                        self.assertNotIn(em_dash, line, f"{path}:{lineno}: em dash")
                        self.assertNotIn(en_dash, line, f"{path}:{lineno}: en dash")
                        self.assertNotIn(
                            spaced_double_dash, line, f"{path}:{lineno}: spaced double dash"
                        )

        for path in sorted((REPO_ROOT / "tools").rglob("*.py")):
            if path.resolve() == Path(__file__).resolve():
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            self.assertIsNone(pillow_re.search(text), f"{path}: forbidden PIL/Pillow reference")

    def test_release_workflow_checksums_sbom_and_retires_moving_nightly(self) -> None:
        release_path = REPO_ROOT / ".github/workflows/release.yml"
        text = release_path.read_text(encoding="utf-8")
        doc = yaml.safe_load(text)
        triggers = doc.get("on", doc.get(True, {}))
        self.assertNotIn("schedule", triggers)
        self.assertNotIn("tags/nightly", text)
        self.assertNotIn("Enhanced nightly", text)

        android_job = doc["jobs"]["android"]
        self.assertEqual(android_job.get("uses"), "./.github/workflows/android.yml")
        self.assertEqual(android_job.get("secrets"), "inherit")
        self.assertIn("needs.prepare.outputs.version", str(android_job.get("with", {})))

        publish_steps = doc["jobs"]["publish"]["steps"]
        verify_step = next(
            step
            for step in publish_steps
            if step.get("name") == "Verify expected platform archives"
        )
        self.assertIn("arm64-v8a", verify_step["run"])
        self.assertIn("x86_64", verify_step["run"])

        checksum_step = next(step for step in publish_steps if step.get("name") == "Checksums")
        self.assertIn("sha256sum bof3* sbom.spdx.json | tee SHA256SUMS.txt", checksum_step["run"])
        self.assertIn("sha256sum --check SHA256SUMS.txt", checksum_step["run"])

    def test_android_workflow_builds_arm64_and_x86_64_with_optional_keystore_signing(self) -> None:
        android_path = REPO_ROOT / ".github/workflows/android.yml"
        text = android_path.read_text(encoding="utf-8")
        doc = yaml.safe_load(text)
        matrix_entries = doc["jobs"]["build"]["strategy"]["matrix"]["include"]
        abis = {entry["abi"] for entry in matrix_entries}
        self.assertEqual(abis, {"arm64-v8a", "x86_64"})
        self.assertIn("BOF3_ANDROID_KEYSTORE_B64", text)
        self.assertIn("BOF3_ANDROID_KEYSTORE_PASS", text)
        self.assertIn("ANDROID_KEYSTORE=", text)
        self.assertIn("BOF3_PACKAGE_VERSION", text)


if __name__ == "__main__":
    unittest.main()
