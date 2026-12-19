"""Deployment tool configuration and CLI tests."""

from __future__ import annotations

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEPLOY = REPO_ROOT / "tools/deploy.sh"
DEPLOY_ENV_KEYS = (
    "DEPLOY_MACHINE",
    "DEPLOY_PLATFORM",
    "DEPLOY_HOST",
    "DEPLOY_DIR",
    "DEPLOY_DISC",
    "DEPLOY_VARIANT",
    "DEPLOY_CONTAINER",
    "DEPLOY_JOBS",
    "DEPLOY_REMOTE_TMP",
    "DEPLOY_SSH_OPTIONS",
    "DEPLOY_CONFIG_DIR",
    "XDG_CONFIG_HOME",
)


def clean_env(**extra: str) -> dict[str, str]:
    env = {key: value for key, value in os.environ.items() if key not in DEPLOY_ENV_KEYS}
    env.update(extra)
    return env


def run_deploy(*args: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(DEPLOY), *args],
        text=True,
        capture_output=True,
        check=False,
        env=clean_env() if env is None else env,
    )


def write_config(directory: Path) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "defaults.conf").write_text(
        'DEFAULT_MACHINE="box"\n'
        'HOST="default-host"\n'
        'REMOTE_DIR="/srv/default"\n'
        'DISC="/srv/default.cue"\n'
        'VARIANT="release"\n'
        'JOBS="3"\n'
        'REMOTE_TMP="/var/tmp"\n',
        encoding="utf-8",
    )
    machine_dir = directory / "machines"
    machine_dir.mkdir()
    (machine_dir / "box.conf").write_text(
        'HOST="box-host"\nREMOTE_DIR="/srv/box"\n',
        encoding="utf-8",
    )


class DeployConfigTests(unittest.TestCase):
    def test_defaults_machine_environment_and_flags_precedence(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config_dir = Path(tmp) / "deploy"
            write_config(config_dir)
            result = run_deploy(
                "config",
                "--config-dir",
                str(config_dir),
                "--host",
                "cli-host",
                "--dir",
                "/srv/cli",
                "--variant",
                "debug",
                "--native",
                "--jobs",
                "7",
                "--ssh-option",
                "-o",
                "--ssh-option",
                "Foo=bar",
                env=clean_env(DEPLOY_HOST="env-host", DEPLOY_DISC="/srv/env.cue"),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            lines = dict(
                line.split(": ", 1) for line in result.stdout.splitlines()[:12] if ": " in line
            )
            self.assertEqual(lines["machine"].split()[0], "box")
            self.assertEqual(lines["platform"], "linux-x64")
            self.assertEqual(lines["host"], "cli-host")
            self.assertEqual(lines["dir"], "/srv/cli")
            self.assertEqual(lines["disc"], "/srv/env.cue")
            self.assertEqual(lines["variant"], "debug")
            self.assertEqual(lines["container"], "(native)")
            self.assertEqual(lines["jobs"], "7")
            self.assertEqual(lines["remote_tmp"], "/var/tmp")
            self.assertEqual(lines["ssh_options"], "'-o' 'Foo=bar'")

    def test_environment_overrides_machine_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config_dir = Path(tmp) / "deploy"
            write_config(config_dir)
            result = run_deploy(
                "config",
                "--config-dir",
                str(config_dir),
                env=clean_env(DEPLOY_HOST="env-host", DEPLOY_DIR="/srv/env"),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("host: env-host\n", result.stdout)
            self.assertIn("dir: /srv/env\n", result.stdout)
            self.assertIn("disc: /srv/default.cue\n", result.stdout)
            self.assertIn("container: bof3-deploy:ubuntu24.04\n", result.stdout)

    def test_unknown_machine_and_invalid_values_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config_dir = Path(tmp) / "deploy"
            write_config(config_dir)
            missing = run_deploy("config", "--config-dir", str(config_dir), "--machine", "missing")
            self.assertEqual(missing.returncode, 2)
            self.assertIn("machine config not found", missing.stderr)
            bad_variant = run_deploy(
                "config",
                "--config-dir",
                str(config_dir),
                env=clean_env(DEPLOY_VARIANT="profile"),
            )
            self.assertEqual(bad_variant.returncode, 2)
            self.assertIn("VARIANT must be debug or release", bad_variant.stderr)
            bad_jobs = run_deploy("config", "--config-dir", str(config_dir), "--jobs", "0")
            self.assertEqual(bad_jobs.returncode, 2)
            self.assertIn("JOBS must be a positive integer", bad_jobs.stderr)

    def test_platform_selection_and_validation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config_dir = Path(tmp) / "deploy"
            write_config(config_dir)
            windows = run_deploy(
                "config", "--config-dir", str(config_dir), "--platform", "windows-x64"
            )
            self.assertEqual(windows.returncode, 0, windows.stderr)
            self.assertIn("platform: windows-x64\n", windows.stdout)
            self.assertIn("debug: build=build/container-windows-x64-debug", windows.stdout)
            self.assertIn("archive=(not packaged)", windows.stdout)
            msvc = run_deploy(
                "config", "--config-dir", str(config_dir), "--platform", "windows-x64-msvc"
            )
            self.assertEqual(msvc.returncode, 0, msvc.stderr)
            self.assertIn("container: bof3-deploy:msvc-wine\n", msvc.stdout)
            self.assertIn(
                "debug: build=build/container-windows-x64-msvc-debug archive=(not packaged)",
                msvc.stdout,
            )
            bad = run_deploy("config", "--config-dir", str(config_dir), "--platform", "android-x64")
            self.assertEqual(bad.returncode, 2)
            self.assertIn("unknown platform", bad.stderr)

    def test_help_and_missing_command(self) -> None:
        helped = run_deploy("--help")
        self.assertEqual(helped.returncode, 0)
        self.assertIn("Usage: tools/deploy.sh COMMAND", helped.stdout)
        for command in (
            "config",
            "image",
            "build",
            "package",
            "sync",
            "update",
            "run",
            "debug",
            "profile",
        ):
            self.assertIn(f"  {command}", helped.stdout)
        self.assertIn("benchmark", helped.stdout)
        missing = run_deploy()
        self.assertEqual(missing.returncode, 2)
        self.assertIn("Usage: tools/deploy.sh COMMAND", missing.stderr)


if __name__ == "__main__":
    unittest.main()
