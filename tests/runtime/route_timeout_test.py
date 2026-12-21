"""An unmet route deadline must outrank a later successful frame limit."""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def check_run(engine: Path, disc: Path, statement: str, *, expires: bool) -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        route = root / "input.txt"
        route.write_text(
            f"{statement} image emi/world00/area029/13 timeout {8 if expires else 500}\n",
            encoding="utf-8",
        )
        run = subprocess.run(
            [
                str(engine),
                str(disc),
                "--vanilla",
                "--headless",
                "--input",
                str(route),
                "--frames",
                "36",
                "--out",
                "run",
            ],
            cwd=root,
            env={
                **os.environ,
                "XDG_CONFIG_HOME": folder,
                "XDG_CACHE_HOME": folder,
                "XDG_DATA_HOME": folder,
                "BOF3_SAVE_DIR": folder,
            },
            timeout=30,
        )
        report = json.loads((root / "run/report.json").read_text(encoding="utf-8"))
        status = 2 if expires else 0
        reason = "input route timed out" if expires else "frames reached"
        if (run.returncode, report["status"], report["reason"]) != (status, status, reason):
            raise RuntimeError(
                f"{statement} returned {run.returncode}, report "
                f"{report['status']} {report['reason']!r}, expected {status} {reason!r}"
            )
        if expires:
            if report["vblanks"] >= 36:
                raise RuntimeError("The failed route continued to the frame limit")
            if not any("route failed at line 1" in line for line in report["log_tail"]):
                raise RuntimeError("Missing route line in the diagnostic report")
        elif report["vblanks"] != 36:
            raise RuntimeError("Short capture stopped before the frame limit")


def main() -> None:
    if not os.environ.get("BOF3_DISC"):
        sys.exit(77)
    engine = Path(sys.argv[1]).resolve()
    disc = Path(os.environ["BOF3_DISC"]).resolve()
    for statement in ("wait", "walk down right until", "press cross every 12 until"):
        check_run(engine, disc, statement, expires=True)
    check_run(engine, disc, "wait", expires=False)


if __name__ == "__main__":
    main()
