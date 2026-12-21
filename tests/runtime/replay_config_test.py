"""Headless replay settings override saved mod values without editing the host profile."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile

PACK = """
api_version = 1
api = 1
id = "config-check"
name = "Replay config check"
version = "1.0.0"

[[settings]]
key = "enabled"
label = "Enabled"
type = "toggle"
default = true
"""


def main() -> None:
    if not os.environ.get("BOF3_DISC"):
        sys.exit(77)
    engine = Path(sys.argv[1]).resolve()
    disc = Path(os.environ["BOF3_DISC"]).resolve()
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        mods = root / "mods"
        mods.mkdir()
        with ZipFile(mods / "config-check.pk4", "w") as archive:
            archive.writestr("mod.toml", PACK)
            archive.writestr(
                "scripts/control.luau",
                'mods.log("config-check-value=" .. tostring(mod.settings.get("enabled")))',
            )
        preferences = root / "replay config"
        preferences.mkdir()
        settings = preferences / "mods.settings"
        settings.write_text("config-check enabled 0\n", encoding="utf-8")
        subprocess.run(
            [
                str(engine),
                str(disc),
                "--headless",
                "--mods-dir",
                str(mods),
                "--mod",
                "config-check",
                "--frames",
                "36",
                "--out",
                "run",
            ],
            cwd=root,
            env={
                **os.environ,
                "BOF3_REPLAY_CONFIG_DIR": str(preferences),
                "BOF3_SAVE_DIR": str(root / "saves"),
                "XDG_DATA_HOME": work,
                "XDG_CONFIG_HOME": work,
                "XDG_CACHE_HOME": work,
            },
            timeout=30,
            check=True,
        )
        log = (root / "run/log.txt").read_text(encoding="utf-8")
        if "config-check-value=false" not in log:
            raise RuntimeError("Replay did not read its own saved toggle")
        if settings.read_text(encoding="utf-8") != "config-check enabled 0\n":
            raise RuntimeError("The replay changed its saved toggle")


if __name__ == "__main__":
    main()
