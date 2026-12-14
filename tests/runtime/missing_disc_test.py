"""An unavailable disc must leave an actionable report before the process exits."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        run = subprocess.run(
            [
                sys.argv[1],
                "missing.cue",
                "--vanilla",
                "--headless",
                "--frames",
                "1",
                "--out",
                "run",
            ],
            cwd=root,
            timeout=30,
        )
        if run.returncode != 2:
            raise RuntimeError(f"Expected usage error, got {run.returncode}")
        report = json.loads((root / "run/report.json").read_text(encoding="utf-8"))
        if (
            report["status"] != 2
            or report["vblanks"] != 0
            or report["reason"] != "disc unavailable"
        ):
            raise RuntimeError("Expected disc failure before the first VBlank")
        if not any("missing.cue" in line for line in report["log_tail"]):
            raise RuntimeError("Missing disc path in diagnostic report")


if __name__ == "__main__":
    main()
