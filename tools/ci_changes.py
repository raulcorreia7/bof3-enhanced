"""Read both sides of PR renames without quoting or trimming filenames."""

import os
import re
import subprocess

PROSE_PATHS = {
    "AGENTS.md",
    "CHANGELOG.md",
    "CONTRIBUTING.md",
    "llms.txt",
    "docs/README.md",
    "docs/architecture.md",
    "docs/benchmarking.md",
    "docs/building.md",
    "docs/ci.md",
    "docs/coding-style.md",
    "docs/deploy.md",
    "docs/dev-room.md",
    "docs/hook-abi.md",
    "docs/localization.md",
    "docs/mod-api.md",
    "docs/motion-smoothing-architecture.md",
    "docs/observe.md",
    "docs/overlay-components.md",
    "docs/packs.md",
    "docs/pgxp-spike.md",
    "docs/play.md",
    "docs/porting.md",
    "docs/qol.md",
    "docs/releasing.md",
    "docs/retroachievements.md",
    "docs/routes.md",
    "docs/settings.md",
    "docs/testing.md",
    "docs/tiers.md",
    "docs/timing.md",
    "docs/updates.md",
    "docs/verifying.md",
    "docs/virtual-disc.md",
}


def changed_paths() -> list[str]:
    paths = subprocess.check_output(
        [
            "git",
            "diff",
            "--no-renames",
            "--ignore-submodules=none",
            "--name-only",
            "-z",
            "HEAD^1",
            "HEAD",
            "--",
        ]
    )
    return [os.fsdecode(path) for path in paths.split(b"\0") if path]


def docs_only(base: str, head: str, *, pull_request: bool = False) -> bool:
    if not re.fullmatch(r"[0-9a-f]{40}", base) or not re.fullmatch(r"[0-9a-f]{40}", head):
        return False
    try:
        checked_out = subprocess.check_output(
            ["git", "rev-parse", "--verify", "-q", "HEAD"], text=True
        ).strip()
        if pull_request:
            parents = [
                subprocess.check_output(
                    ["git", "rev-parse", "--verify", "-q", f"HEAD^{n}"], text=True
                ).strip()
                for n in (1, 2)
            ]
            if parents != [base, head]:
                return False
            target = "HEAD"
        else:
            if checked_out != head:
                return False
            ancestor = subprocess.run(
                ["git", "merge-base", "--is-ancestor", base, head], check=False
            )
            if ancestor.returncode:
                return False
            target = head
        changes = subprocess.check_output(
            [
                "git",
                "diff",
                "--name-status",
                "--no-renames",
                "--ignore-submodules=none",
                "-z",
                base,
                target,
                "--",
            ]
        )
    except (OSError, subprocess.SubprocessError):
        return False

    records = changes.split(b"\0")
    if len(records) < 3 or len(records) % 2 == 0 or records[-1]:
        return False
    return all(
        status == b"M" and os.fsdecode(path) in PROSE_PATHS
        for status, path in zip(records[:-1:2], records[1::2], strict=True)
    )
