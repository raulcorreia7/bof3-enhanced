"""Verify original NTSC-U media for Classic before starting an optional external timer."""

import argparse
import hashlib
import json
import subprocess
from pathlib import Path

# This eligibility pin is independent of the native game submodule.
DECOMP_COMMIT = "626a49ec7e83ae8e90ca8115c3b9ad3be14ce544"
SERIAL = "SLUS-00422"
ARTIFACTS = {
    "Breath of Fire III (USA).cue": (218, "046ea122a7720d758492ddc2545eb9e78d788461"),
    "Breath of Fire III (USA) (Track 1).bin": (
        442938048,
        "5745d9dde965ed0ec673ba071deb762355fa3e1a",
    ),
    "Breath of Fire III (USA) (Track 2).bin": (
        37396800,
        "d9f92af296360772e62caa4cb276de3fa74f5538",
    ),
}


def verify_artifacts(directory, expected=ARTIFACTS):
    """Hash the cue and both complete tracks on every invocation."""
    observed = {}
    for name, (size, sha1) in expected.items():
        path = directory / name
        if not path.is_file() or path.stat().st_size != size:
            raise ValueError(f"Missing or wrong-sized retail artifact: {name}")
        with path.open("rb") as stream:
            actual = hashlib.file_digest(stream, "sha1").hexdigest()
        if actual != sha1:
            raise ValueError(f"Non-matching retail artifact: {name}")
        observed[name] = actual
    return observed


def git_output(source, *args):
    return subprocess.check_output(["git", "-C", str(source), *args], text=True).strip()


def verify_checkout(source):
    revision = git_output(source, "rev-parse", "HEAD")
    if revision != DECOMP_COMMIT:
        raise ValueError(
            f"{source} is at {revision}. Use --decomp or -DBOF3_SPEEDRUN_DECOMP_DIR "
            f"with a clean checkout of {DECOMP_COMMIT}."
        )
    if git_output(
        source, "status", "--porcelain", "--untracked-files=normal", "--ignore-submodules=none"
    ):
        raise ValueError("Strict verification requires a clean Decomp checkout.")


def build_matching(source):
    verify_checkout(source)
    build = source / "build" / "classic-verify"
    subprocess.run(["cmake", "-S", source, "-B", build, "-G", "Ninja"], check=True)
    subprocess.run(["cmake", "--build", build, "--target", "check"], check=True)
    hashes = (build / "images.sha1").read_text().splitlines()
    if len(hashes) != 428:
        raise ValueError("Expected 428 verified retail code images")
    subprocess.run(["cmake", "--build", build, "--target", "disc"], check=True)
    verify_checkout(source)
    return source / "build" / "disc-rebuild" / "disc"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--decomp", help="Build and check the approved Decomp checkout")
    source.add_argument("--disc-dir", type=Path, help="Verify an existing retail CUE/BIN set")
    parser.add_argument("--timer", type=Path, help="Optional external manual timer executable")
    args = parser.parse_args(argv)
    if args.decomp == "":
        parser.error(f"Set BOF3_SPEEDRUN_DECOMP_DIR to a clean checkout of {DECOMP_COMMIT}.")
    try:
        if args.decomp:
            directory = build_matching(Path(args.decomp).resolve())
        else:
            directory = args.disc_dir.resolve()
        observed = verify_artifacts(directory)
        print(json.dumps({"serial": SERIAL, "retail_media": True, "sha1": observed}, indent=2))
        if args.timer:
            subprocess.Popen([str(args.timer.resolve(strict=True))])
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Classic media verification failed: {error}\n")


if __name__ == "__main__":
    main()
