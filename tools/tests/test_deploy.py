"""Deployment tool configuration and CLI tests."""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEPLOY = REPO_ROOT / "tools/deploy.sh"
DEPLOY_ENV_KEYS = (
    "DEPLOY_ENV",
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
    (directory / ".env").write_text(
        'DEFAULT_MACHINE="box"\n'
        'HOST="default-host"\n'
        'REMOTE_DIR="/srv/default"\n'
        'DISC="/srv/default.cue"\n'
        'VARIANT="release"\n'
        'JOBS="3"\n'
        'REMOTE_TMP="/var/tmp"\n',
        encoding="utf-8",
    )
    (directory / ".env.box").write_text(
        'HOST="box-host"\nREMOTE_DIR="/srv/box"\n',
        encoding="utf-8",
    )


def _supported_bash() -> bool:
    bash = shutil.which("bash")
    if bash is None:
        return False
    try:
        output = subprocess.check_output(
            [bash, "-c", 'printf "%s.%s" "${BASH_VERSINFO[0]}" "${BASH_VERSINFO[1]}"'],
            text=True,
            stderr=subprocess.DEVNULL,
        )
        major, minor = (int(part) for part in output.split(".", 1))
    except (OSError, subprocess.CalledProcessError, ValueError):
        return False
    return (major, minor) >= (4, 4)


@unittest.skipIf(sys.platform == "win32", "deploy.sh requires a POSIX shell")
@unittest.skipUnless(_supported_bash(), "deploy requires bash 4.4 or newer")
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

    def test_env_flag_loads_single_file_and_conflicts_with_machine(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config_dir = Path(tmp) / "deploy"
            write_config(config_dir)
            custom = Path(tmp) / ".env.custom"
            custom.write_text(
                'HOST="custom-host"\nREMOTE_DIR="/srv/custom"\nSSH_OPTIONS="-p 2222"\n',
                encoding="utf-8",
            )
            result = run_deploy(
                "config",
                "--config-dir",
                str(config_dir),
                "--env",
                str(custom),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("machine: custom (", result.stdout)
            self.assertIn("host: custom-host\n", result.stdout)
            self.assertIn("dir: /srv/custom\n", result.stdout)
            # Isolated from deploy/.env defaults.
            self.assertIn("disc: (unset)\n", result.stdout)
            self.assertNotIn("defaults:", result.stdout)
            self.assertIn("remote_tmp: /tmp\n", result.stdout)
            self.assertIn("ssh_options: '-p' '2222'\n", result.stdout)

            conflict = run_deploy("config", "--env", str(custom), "--machine", "box")
            self.assertEqual(conflict.returncode, 2)
            self.assertIn("cannot combine --env with --machine", conflict.stderr)

            missing = run_deploy("config", "--env", str(Path(tmp) / ".env.nope"))
            self.assertEqual(missing.returncode, 2)
            self.assertIn("env config not found", missing.stderr)

    def test_update_fails_fast_without_host_or_remote_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            empty_dir = Path(tmp) / "empty"
            empty_dir.mkdir()
            no_host = run_deploy("update", "--config-dir", str(empty_dir))
            self.assertEqual(no_host.returncode, 2)
            self.assertIn("remote host is not configured", no_host.stderr)
            no_dir = run_deploy("update", "--config-dir", str(empty_dir), "--host", "deck@box")
            self.assertEqual(no_dir.returncode, 2)
            self.assertIn("REMOTE_DIR", no_dir.stderr)

    def test_help_and_missing_command(self) -> None:
        helped = run_deploy("--help")
        self.assertEqual(helped.returncode, 0)
        self.assertIn("Usage: tools/deploy.sh COMMAND", helped.stdout)
        self.assertIn("deploy/.env.<machine>", helped.stdout)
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
