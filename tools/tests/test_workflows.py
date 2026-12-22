"""Validate GitHub Actions workflows, composite actions, runner fallbacks, and Android presets."""

from __future__ import annotations

import json
import os
import re
import subprocess
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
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
RESOLVER_JOBS = {
    "check.yml": "changes",
    "release.yml": "prepare",
    "android.yml": "resolve-runners",
    "desktop.yml": "resolve-runners",
}


class _MockRunnersHandler(BaseHTTPRequestHandler):
    runners_payload: list[dict[str, object]] = []
    status_code: int = 200

    def do_GET(self) -> None:  # noqa: N802
        self.send_response(self.status_code)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        body = json.dumps({"runners": self.runners_payload}).encode("utf-8")
        self.wfile.write(body)

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002
        return


def _parse_github_output(path: Path) -> dict[str, str]:
    result: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            result[key] = value
    return result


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

    def test_every_workflow_job_falls_back_to_github_hosted_runners(self) -> None:
        wf_dir = REPO_ROOT / ".github/workflows"
        for wf_name, resolver_name in RESOLVER_JOBS.items():
            doc = yaml.safe_load((wf_dir / wf_name).read_text(encoding="utf-8"))
            jobs = doc["jobs"]
            self.assertEqual(jobs[resolver_name]["runs-on"], "ubuntu-24.04", wf_name)
            for job_name, job in jobs.items():
                if "uses" in job:
                    continue
                runs_on = str(job.get("runs-on", ""))
                condition = str(job.get("if", ""))
                self.assertNotIn("vars.SELF_HOSTED_", runs_on, f"{wf_name}:{job_name}")
                self.assertNotIn("vars.DESKTOP_", runs_on, f"{wf_name}:{job_name}")
                self.assertNotRegex(
                    condition,
                    r"vars\.(?:SELF_HOSTED|DESKTOP)_[A-Z0-9_]*\s*!=\s*''",
                    f"{wf_name}:{job_name}",
                )
                if job_name != resolver_name:
                    self.assertIn(" || '", runs_on, f"{wf_name}:{job_name} missing fallback")

    def test_no_private_runner_names_or_private_repos_in_github_dir(self) -> None:
        for path in sorted((REPO_ROOT / ".github").rglob("*")):
            if not path.is_file():
                continue
            text = path.read_text(encoding="utf-8").lower()
            self.assertNotIn("athena", text, str(path))
            self.assertNotIn("openbof3", text, str(path))
            self.assertNotIn("bof3-studio", text, str(path))

    def test_check_runner_resolver_online_probe_and_fallbacks(self) -> None:
        doc = yaml.safe_load((REPO_ROOT / ".github/workflows/check.yml").read_text("utf-8"))
        step = next(s for s in doc["jobs"]["changes"]["steps"] if s.get("id") == "runners")
        script = step["run"]

        server = HTTPServer(("127.0.0.1", 0), _MockRunnersHandler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        api_url = f"http://127.0.0.1:{server.server_port}"
        try:
            with tempfile.TemporaryDirectory() as tmp:

                def run_case(
                    name: str,
                    *,
                    env_overrides: dict[str, str],
                    runners: list[dict[str, object]],
                    status_code: int = 200,
                ) -> dict[str, str]:
                    _MockRunnersHandler.runners_payload = runners
                    _MockRunnersHandler.status_code = status_code
                    out_file = Path(tmp) / f"{name}.out"
                    env = {
                        "PATH": os.environ.get("PATH", ""),
                        "GITHUB_OUTPUT": str(out_file),
                        "GITHUB_REPOSITORY": "raulcorreia7/bof3-enhanced",
                        "RUNNER_API_URL": api_url,
                        "EVENT_NAME": "pull_request",
                        "IS_OWNER": "true",
                        "IS_FORK": "false",
                        "RUNNER_PROBE_TOKEN": "test-token",
                        "SELF_HOSTED_LINUX_RUNNER": "",
                        "SELF_HOSTED_LINUX_ARM64_RUNNER": "",
                        "SELF_HOSTED_WINDOWS_RUNNER": "",
                        "SELF_HOSTED_MSVC_RUNNER": "",
                        "SELF_HOSTED_ANDROID_RUNNER": "",
                        "SELF_HOSTED_MACOS_RUNNER": "",
                    }
                    env.update(env_overrides)
                    subprocess.run(["bash", "-ec", script], env=env, check=True)
                    return _parse_github_output(out_file)

                # 1. Owner + online self-hosted runners.
                out = run_case(
                    "online",
                    env_overrides={
                        "SELF_HOSTED_LINUX_RUNNER": "sh-linux",
                        "SELF_HOSTED_ANDROID_RUNNER": "sh-android",
                        "SELF_HOSTED_MSVC_RUNNER": "sh-msvc",
                    },
                    runners=[
                        {"status": "online", "labels": [{"name": "sh-linux"}]},
                        {"status": "online", "labels": [{"name": "sh-android"}]},
                        {"status": "online", "labels": [{"name": "sh-msvc"}]},
                    ],
                )
                self.assertEqual(out["linux"], "sh-linux")
                self.assertEqual(out["linux_release"], "sh-linux")
                self.assertEqual(out["android"], "sh-android")
                self.assertEqual(out["msvc"], "sh-msvc")
                self.assertEqual(out["linux_arm64"], "ubuntu-26.04-arm")

                # 2. Owner + offline self-hosted runners -> fall back to GitHub-hosted.
                out = run_case(
                    "offline",
                    env_overrides={
                        "SELF_HOSTED_LINUX_RUNNER": "sh-linux",
                        "SELF_HOSTED_ANDROID_RUNNER": "sh-android",
                        "SELF_HOSTED_WINDOWS_RUNNER": "sh-win",
                    },
                    runners=[
                        {"status": "offline", "labels": [{"name": "sh-linux"}]},
                        {"status": "offline", "labels": [{"name": "sh-android"}]},
                    ],
                )
                self.assertEqual(out["linux"], "ubuntu-26.04")
                self.assertEqual(out["linux_release"], "ubuntu-24.04")
                self.assertEqual(out["android"], "ubuntu-24.04")
                self.assertEqual(out["windows"], "windows-2025")

                # 3. Owner + no probe token -> trusts configured vars; Android falls back to linux var.
                out = run_case(
                    "no_token",
                    env_overrides={
                        "RUNNER_PROBE_TOKEN": "",
                        "SELF_HOSTED_LINUX_RUNNER": "sh-linux",
                    },
                    runners=[],
                )
                self.assertEqual(out["linux"], "sh-linux")
                self.assertEqual(out["android"], "sh-linux")
                self.assertEqual(out["macos"], "macos-latest")

                # 4. Owner + vars unset -> GitHub-hosted fallbacks.
                out = run_case("unset", env_overrides={}, runners=[])
                self.assertEqual(out["linux"], "ubuntu-26.04")
                self.assertEqual(out["linux_release"], "ubuntu-24.04")
                self.assertEqual(out["linux_arm64"], "ubuntu-26.04-arm")
                self.assertEqual(out["windows"], "windows-2025")
                self.assertEqual(out["msvc"], "windows-2025")
                self.assertEqual(out["android"], "ubuntu-24.04")
                self.assertEqual(out["macos"], "macos-latest")

                # 5. Fork PR -> always GitHub-hosted even when vars are set and runners are online.
                out = run_case(
                    "fork",
                    env_overrides={
                        "IS_FORK": "true",
                        "SELF_HOSTED_LINUX_RUNNER": "sh-linux",
                        "SELF_HOSTED_ANDROID_RUNNER": "sh-android",
                    },
                    runners=[
                        {"status": "online", "labels": [{"name": "sh-linux"}]},
                        {"status": "online", "labels": [{"name": "sh-android"}]},
                    ],
                )
                self.assertEqual(out["linux"], "ubuntu-26.04")
                self.assertEqual(out["android"], "ubuntu-24.04")
        finally:
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    unittest.main()
