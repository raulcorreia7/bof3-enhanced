#!/usr/bin/env python3
"""Compare whole VRAM and optional RGB captures across display-enabled VBlanks."""

import argparse
import json
import re
import struct
import zlib
from collections import Counter
from pathlib import Path
from typing import TextIO

if __package__:
    from .media import PngImage, parse_png
else:
    from media import PngImage, parse_png

HEADER = "vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay"
HASH = re.compile(r"[0-9a-f]{16}")


class CaptureCadence:
    """Compare only adjacent captured VBlanks listed in one run report."""

    def __init__(self, folder: Path):
        report = json.loads((folder / "report.json").read_text(encoding="utf-8"))
        try:
            self.end = report["vblanks"]
            ticks = [shot["vblank"] for shot in report["artifacts"]["shots"]]
        except (KeyError, TypeError) as error:
            raise ValueError("expected an Enhanced run report with shots") from error
        if (
            type(self.end) is not int
            or not ticks
            or any(type(t) is not int or not 0 < t <= self.end for t in ticks)
        ):
            raise ValueError("expected captured VBlanks within the reported run")
        self.folder = folder
        self.pending = set(ticks)
        self.previous: PngImage | None = None
        self.last_change: int | None = None
        self.intervals: Counter[int] = Counter()
        self.windows: list[dict[str, int]] = []
        self.captures = 0
        self.same_vram_changes = self.different_vram_repeats = 0

    def observe(self, tick: int, enabled: bool, vram_equal: bool | None) -> None:
        if tick not in self.pending or not enabled:
            self.pending.discard(tick)
            self.previous = self.last_change = None
            return
        self.pending.remove(tick)
        current = parse_png(self.folder / f"shot-{tick}.png")
        self.captures += 1
        previous = self.previous
        self.previous = current
        if previous is None or (previous.width, previous.height) != (current.width, current.height):
            self.last_change = None
            self.windows.append({"first": tick, "last": tick, "changed": 0, "repeated": 0})
            return
        window = self.windows[-1]
        window["last"] = tick
        if previous.pixels == current.pixels:
            window["repeated"] += 1
            self.different_vram_repeats += vram_equal is False
        else:
            window["changed"] += 1
            self.same_vram_changes += vram_equal is True
            if self.last_change is not None:
                self.intervals[tick - self.last_change] += 1
            self.last_change = tick

    def result(self, end: int | None) -> dict[str, object]:
        if end != self.end or self.pending:
            raise ValueError("digest log and captured VBlanks disagree")
        return {
            "enabled_captures": self.captures,
            "windows": self.windows,
            "repeated_rgb_intervals": sum(w["repeated"] for w in self.windows),
            "changed_rgb_intervals": sum(w["changed"] for w in self.windows),
            "repeated_rgb_with_changed_vram": self.different_vram_repeats,
            "changed_rgb_with_equal_vram": self.same_vram_changes,
            "vblanks_between_rgb_changes": dict(sorted(self.intervals.items())),
        }


def analyze(stream: TextIO, shots: Path | None = None) -> dict[str, object]:
    # The lockstep reader also accepts legacy rows with no display bit.
    if stream.readline().rstrip("\r\n") != HEADER:
        raise ValueError("expected the seven-column --digest-log header with display")

    captures = CaptureCadence(shots) if shots is not None else None
    previous_vblank = previous_hash = None
    rows = off = unavailable = discontinuities = 0
    equal = changed = streak = longest = 0
    for line, raw in enumerate(stream, 2):
        fields = raw.rstrip("\r\n").split("\t")
        if (
            len(fields) != 7
            or not re.fullmatch(r"[0-9]{1,20}", fields[0])
            or not all(HASH.fullmatch(value) for value in fields[1:6])
            or fields[6] not in ("0", "1")
        ):
            raise ValueError(f"line {line}: invalid --digest-log row")

        vblank = int(fields[0])
        if vblank >= 1 << 64:
            raise ValueError(f"line {line}: VBlank exceeds unsigned 64-bit range")
        rows += 1
        if previous_vblank is not None and vblank != previous_vblank + 1:
            if captures is not None:
                raise ValueError("capture comparison requires uninterrupted VBlanks")
            discontinuities += 1
            previous_hash = None
        previous_vblank = vblank

        enabled = fields[6] == "1"
        # A failed canonical VRAM readback produces a zero digest.
        valid = fields[3] != "0000000000000000"
        off += not enabled
        unavailable += not valid
        current_hash = fields[3] if enabled and valid else None
        if captures is not None:
            comparable = previous_hash is not None and current_hash is not None
            captures.observe(vblank, enabled, current_hash == previous_hash if comparable else None)
        if previous_hash is not None and current_hash == previous_hash:
            equal += 1
            streak += 1
            longest = max(longest, streak)
        else:
            changed += previous_hash is not None and current_hash is not None
            streak = 0
        previous_hash = current_hash

    if not rows:
        raise ValueError("no VBlank samples")
    result: dict[str, object] = {
        "rows": rows,
        "display_off_rows": off,
        "unavailable_vram_rows": unavailable,
        "vblank_discontinuities": discontinuities,
        "equal_vram_intervals": equal,
        "changed_vram_intervals": changed,
        "longest_equal_vram_intervals": longest,
        "repeated_displays": None,
        "frame_submissions": None,
        "ordering_table_submissions": None,
        "changed_poses": None,
        "host_presents": None,
    }
    if captures is not None:
        result["captures"] = captures.result(previous_vblank)
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("digest_log", type=Path)
    parser.add_argument("--shots", type=Path, help="directory with report.json and shot-N.png")
    args = parser.parse_args()
    try:
        with args.digest_log.open(encoding="utf-8") as stream:
            result = analyze(stream, args.shots)
    except (OSError, ValueError, struct.error, zlib.error) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
