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

    def test_every_workflow_job_uses_garm_native_runs_on_expression(self) -> None:
        wf_dir = REPO_ROOT / ".github/workflows"
        for wf_name in ("check.yml", "release.yml", "android.yml"):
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

    def test_release_deduplicates_ci_and_caches_uv_and_macos_ccache(self) -> None:
        wf_dir = REPO_ROOT / ".github/workflows"
        check_doc = yaml.safe_load((wf_dir / "check.yml").read_text(encoding="utf-8"))
        release_doc = yaml.safe_load((wf_dir / "release.yml").read_text(encoding="utf-8"))

        # PyYAML parses top-level YAML key "on" as boolean True.
        on_section = check_doc.get(True) or check_doc.get("on")
        inputs = on_section["workflow_call"]["inputs"]
        self.assertEqual(inputs["skip_release_duplicates"]["type"], "boolean")
        self.assertIs(inputs["skip_release_duplicates"]["default"], False)
        for job_name in (
            "linux-build",
            "linux-lint",
            "windows-build",
            "android",
            "macos",
            "linux-asan",
            "linux-clang",
        ):
            self.assertIn(
                "inputs.skip_release_duplicates != true",
                str(check_doc["jobs"][job_name]["if"]),
                job_name,
            )
        self.assertIs(release_doc["jobs"]["ci"]["with"]["skip_release_duplicates"], True)
        self.assertEqual(check_doc["jobs"]["linux-lint"]["strategy"]["max-parallel"], 2)
        self.assertEqual(check_doc["jobs"]["linux-lint"]["strategy"]["matrix"]["shard"], [1, 2])

        for wf_name, doc in (("check.yml", check_doc), ("release.yml", release_doc)):
            for job_name, job in doc["jobs"].items():
                for step in job.get("steps", []):
                    uses = str(step.get("uses", ""))
                    if uses.startswith("astral-sh/setup-uv@"):
                        self.assertEqual(
                            step["with"].get("cache-dependency-glob"),
                            ".github/workflows/check.yml",
                            f"{wf_name}:{job_name}",
                        )

        macos_uses = [
            str(step.get("uses", "")) for step in release_doc["jobs"]["build-macos"]["steps"]
        ]
        self.assertIn("./.github/actions/ccache-restore", macos_uses)
        self.assertIn("./.github/actions/ccache-save", macos_uses)

    def test_no_private_runner_names_or_private_repos_in_github_dir(self) -> None:
        for path in sorted((REPO_ROOT / ".github").rglob("*")):
            if not path.is_file():
                continue
            text = path.read_text(encoding="utf-8").lower()
            self.assertNotIn("athena", text, str(path))
            self.assertNotIn("openbof3", text, str(path))
            self.assertNotIn("bof3-studio", text, str(path))

    def test_wave1_ci_speedup_settings(self) -> None:
        setup_linux = (REPO_ROOT / ".github/actions/setup-linux-deps/action.yml").read_text(
            encoding="utf-8"
        )
        for profile in ("gcc15", "gcc14-release"):
            match = re.search(rf"{profile}\)\s+pkgs=\(([^)]+)\)", setup_linux)
            self.assertIsNotNone(match, profile)
            assert match is not None
            self.assertIn("mold", match.group(1).split(), profile)

        ccache_doc = yaml.safe_load(
            (REPO_ROOT / ".github/actions/ccache-restore/action.yml").read_text(encoding="utf-8")
        )
        self.assertEqual(ccache_doc["inputs"]["max-size"]["default"], "4G")

        wf_dir = REPO_ROOT / ".github/workflows"
        check_doc = yaml.safe_load((wf_dir / "check.yml").read_text(encoding="utf-8"))
        release_text = (wf_dir / "release.yml").read_text(encoding="utf-8")
        android_doc = yaml.safe_load((wf_dir / "android.yml").read_text(encoding="utf-8"))
        web_text = (wf_dir / "web-image.yml").read_text(encoding="utf-8")

        check_android_ccache = next(
            s for s in check_doc["jobs"]["android"]["steps"] if s.get("id") == "ccache"
        )
        self.assertEqual(check_android_ccache["with"]["prefix"], "android-arm64-v8a")
        android_ccache = next(
            s for s in android_doc["jobs"]["build"]["steps"] if s.get("id") == "ccache"
        )
        self.assertEqual(android_ccache["with"]["prefix"], "android-${{ matrix.abi }}")

        for name, text in (
            ("check.yml", (wf_dir / "check.yml").read_text(encoding="utf-8")),
            ("release.yml", release_text),
            ("android.yml", (wf_dir / "android.yml").read_text(encoding="utf-8")),
        ):
            self.assertIn("build/.cache/native-emit", text, name)

        self.assertIn("HOMEBREW_NO_AUTO_UPDATE", release_text)
        self.assertIn("HOMEBREW_NO_INSTALL_CLEANUP", release_text)
        self.assertNotIn("submodules: recursive", web_text)
        self.assertIn("third_party/psyz third_party/SDL third_party/bof3-decomp", web_text)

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
            if path.resolve() == Path(__file__).resolve() or path.name == "test_analyze.py":
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            self.assertIsNone(pillow_re.search(text), f"{path}: forbidden PIL/Pillow reference")


if __name__ == "__main__":
    unittest.main()
