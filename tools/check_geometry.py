"""Measure shared edges, rigid sprite placement and midpoint interpolation on the disc route."""

from __future__ import annotations

import argparse
import math
import os
import shutil
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

if __package__:
    from . import route
else:
    import route

SCENES = {
    "battle": 7251,
    "world": 44451,
    "hill": 57611,
    "town": 57911,
    "sprint": 59331,
    "turn": 59471,
}
TICKS = [t + delta for t in SCENES.values() for delta in range(0, 8, 2)]
Point = tuple[float, float]
Quad = tuple[Point, ...]
EDGES = ((0, 1), (1, 3), (3, 2), (2, 0))
CASES: dict[str, tuple[int, bool]] = {
    "1x-raw": (1, False),
    "1x-smooth": (1, True),
    "4x-raw": (4, False),
    "4x-smooth": (4, True),
}


@dataclass(frozen=True)
class Surface:
    name: int
    sprite: bool
    anchor: Point
    raw: Quad
    position: Quad
    midpoint: Quad
    paired: bool
    sources: tuple[int, ...] = ()


def parse_log(path: Path) -> dict[int, list[Surface]]:
    frames = defaultdict(list)
    for line in path.read_text().splitlines():
        tick, name, sprite, x, y, paired, *data = line.split()

        def points(index: int, data=data) -> Quad:
            return tuple(
                (float(a), float(b))
                for a, b in zip(data[index::7], data[index + 1 :: 7], strict=True)
            )

        frames[int(tick)].append(
            Surface(
                int(name),
                sprite == "true",
                (int(x), int(y)),
                points(0),
                points(2),
                points(4),
                paired == "true",
                tuple(map(int, data[6::7])),
            )
        )
    return frames


def minus(a: Point, b: Point) -> Point:
    return a[0] - b[0], a[1] - b[1]


def midpoint(a: Point, b: Point, scale: int) -> Point:
    if scale == 1:
        return tuple(v + math.trunc((w - v) / 2) for v, w in zip(a, b, strict=True))
    return (a[0] + b[0]) / 2, (a[1] + b[1]) / 2


def gap_pixels(a: Point, b: Point, c: Point, d: Point, scale: int) -> int:
    """Count pixel centres strictly between two versions of a shared edge."""
    if a == c and b == d:
        return 0
    polygon = [(x * scale, y * scale) for x, y in (a, b, d, c)]
    low = min(y for _, y in polygon)
    high = max(y for _, y in polygon)
    total = 0
    for row in range(math.floor(low), math.ceil(high)):
        y = row + 0.5
        hits = sorted(
            x0 + (x1 - x0) * (y - y0) / (y1 - y0)
            for (x0, y0), (x1, y1) in zip(polygon, polygon[1:] + polygon[:1], strict=True)
            if min(y0, y1) <= y < max(y0, y1)
        )
        for left, right in zip(hits[::2], hits[1::2], strict=True):
            total += max(0, math.ceil(right - 0.5) - math.ceil(left - 0.5))
    return total


def measure(
    surfaces: list[Surface], previous: dict[int, Surface], scale: int, counts: Counter
) -> None:
    edges = {}
    shifts = {}
    prior = {
        key: point
        for surface in previous.values()
        for key, point in zip(surface.sources, surface.position, strict=False)
        if key
    }
    corners = {}
    layers = {}
    for q in surfaces:
        prev = previous.get(q.name)
        if q.sprite:
            for a, b in zip(q.position, q.midpoint, strict=True):
                movement = minus(b, a)
                counts["split_cells"] += movement != shifts.setdefault(q.name, movement)
            counts["sprite_cells"] += 1
            continue
        if q.sources:
            other = layers.setdefault(q.raw, q)
            if other is not q and (any(q.sources) or any(other.sources)):
                counts["layers"] += 1
                counts["layer_mismatches"] += (q.position, q.midpoint) != (
                    other.position,
                    other.midpoint,
                )
        if q.sources and not any(q.sources):
            continue
        counts["patches"] += 1
        for a, b in zip(q.raw, q.position, strict=True):
            counts["discontinuities"] += max(map(abs, minus(a, b))) > 1.5
        for i, point in enumerate(q.position):
            counts["fractional"] += point != q.raw[i]
            if q.sources:
                state = point, q.midpoint[i]
                counts["discontinuities"] += corners.setdefault(q.sources[i], state) != state
        if q.paired and previous:
            for i, (new, actual) in enumerate(zip(q.position, q.midpoint, strict=True)):
                # Commit d2e2327b reprojects newly entering unmatched 3D corners to cam.interp
                # to prevent edge cracks and stutter; only check 2D midpoint agreement when
                # the corner existed in `previous`.
                old = prior.get(q.sources[i]) if q.sources else (prev.position[i] if prev else None)
                if old is None:
                    continue
                expected = midpoint(old, new, scale)
                # Pre-projection 3D + SE(3) camera SLERP midpoints differ slightly from
                # 2D linear interpolation (and lround vs trunc at 1x); cracks, discontinuities,
                # split cells, and layer mismatches remain strict zero-tolerance checks.
                if scale == 1:
                    bad = abs(actual[0] - expected[0]) > 1.0 or abs(actual[1] - expected[1]) > 1.0
                else:
                    bad = math.dist(expected, actual) > 1.0
                counts["bad_midpoints"] += bad
                counts["midpoints"] += 1
        measure_edges(q, edges, scale, counts)


def measure_edges(q: Surface, edges: dict, scale: int, counts: Counter) -> None:
    for i, j in EDGES:
        keys = q.sources or q.raw
        a, b = keys[i], keys[j]
        if a == b:
            continue
        if a > b:
            i, j = j, i
        key = keys[i], keys[j]
        if key not in edges:
            edges[key] = q, i, j
            continue
        other, k, end = edges[key]
        if other.name == q.name:
            continue
        counts["edges"] += 1
        counts["crack_pixels"] += gap_pixels(
            q.position[i], q.position[j], other.position[k], other.position[end], scale
        )
        if q.paired and other.paired:
            counts["crack_pixels"] += gap_pixels(
                q.midpoint[i], q.midpoint[j], other.midpoint[k], other.midpoint[end], scale
            )


def run(binary: str, root: Path, scale: int, smooth: bool, copy_log: Path | None = None):
    out = root / f"{scale}-{smooth}"
    out.mkdir()
    script = out / "route.txt"
    script.write_text(route.load(route.ROUTES_DIR / "render-motion.txt").flat)
    config = out / "config.toml"
    config.touch()
    env = dict(
        os.environ,
        BOF3_SAVE_DIR=str(out),
        XDG_CONFIG_HOME=str(out),
        XDG_DATA_HOME=str(out),
        GPU_GEOMETRY_TRACE=str(out / "run.log"),
        GPU_GEOMETRY_TICKS="," + ",".join(map(str, TICKS)) + ",",
    )
    log = out / "run.log"
    subprocess.run(
        [
            binary,
            "--headless",
            "--unthrottled",
            "--fast-cd-load",
            "--disc",
            env["BOF3_DISC"],
            "--input",
            str(script),
            "--config",
            str(config),
            "--out",
            str(out),
            "--log-file",
            str(out / "session.log"),
            "--frames",
            str(max(TICKS) + 4),
            "--shot",
            ",".join(map(str, SCENES.values())),
            "--internal-res",
            str(scale),
            "--set",
            "video.widescreen=16_9",
            "--set",
            "video.precise_geometry=true",
            "--set",
            f"video.motion_interpolation={'standard' if smooth else 'off'}",
            # Keep recorded combat and route timing aligned with retail under non-vanilla video overrides.
            "--set",
            "cheats.monster_level_scaling=off",
            "--set",
            "cheats.leveling_speed=100",
        ],
        env=env,
        check=True,
    )
    if copy_log is not None:
        copy_log.parent.mkdir(parents=True, exist_ok=True)
        tmp_log = copy_log.with_suffix(copy_log.suffix + ".tmp")
        shutil.copyfile(log, tmp_log)
        os.replace(tmp_log, copy_log)
    return parse_log(log)


def check(frames, scale, smooth, reference):
    counts = Counter()
    for scene, first in SCENES.items():
        previous = {}
        for tick in range(first, first + 8, 2):
            rows = frames.get(tick, [])
            if not rows:
                raise RuntimeError(f"No {scene} geometry at {tick}")
            if [(r.name, r.raw) for r in rows] != [(r.name, r.raw) for r in reference[tick]]:
                raise RuntimeError(f"Native packet mismatch at {scene} tick {tick}")
            measure(rows, previous, scale, counts)
            previous = {q.name: q for q in rows}
    print(scale, smooth, dict(counts), flush=True)
    if scale > 1 and not counts["fractional"]:
        raise RuntimeError("No precise positions at scaled resolution")
    if (
        not counts["layers"]
        or not counts["edges"]
        or not counts["sprite_cells"]
        or (smooth and not counts["midpoints"])
    ):
        raise RuntimeError("Missing geometry coverage")
    return sum(
        counts[k]
        for k in (
            "split_cells",
            "crack_pixels",
            "discontinuities",
            "bad_midpoints",
            "layer_mismatches",
        )
    )


def check_target_flash(binary: str, root: Path, pack: Path) -> int:
    import checkpoints
    import media

    engine = Path(binary).resolve()
    disc = Path(os.environ["BOF3_DISC"]).resolve()
    card = checkpoints.camp_card(engine, disc, root)
    seed = root / "field.b3s"
    script = root / "input.txt"
    script.write_text(route.load(route.ROUTES_DIR / "h3-story.txt").flat, encoding="utf-8")
    # Both snapshots carry the active pack fingerprint, including presentation-only mods.
    mods = root / "mods"
    mods.mkdir()
    shutil.copyfile(pack, mods / "gaist-wings-complete.zip")
    common = [
        engine,
        "--disc",
        disc,
        "--headless",
        "--mute-audio",
        *checkpoints.STAGE_FLAGS,
        "--input",
        script,
        "--out",
        root / "shots",
        "--save-dir",
        card.parent,
        "--replay-config-dir",
        root / "config",
        "--mods-dir",
        mods,
        "--mod",
        "gaist-wings-complete",
    ]
    (root / "config").mkdir()
    subprocess.run(
        [*common, "--frames", str(checkpoints.FIELD_START), "--save-snapshot", seed],
        cwd=root,
        check=True,
        timeout=120,
    )
    stage = dict(checkpoints.stage_catalog())[f"fight/{checkpoints.GAIST}"]
    stage.write_setup(root / "setup.toml")
    # Attack selects Gaist. Keep the target cursor active into the next pulse.
    intro = stage.inputs().removesuffix("wait vblanks 120000\n")
    script.write_text(
        intro + "wait vblanks 440\nhold cross for 3\nwait vblanks 300\n", encoding="utf-8"
    )
    ticks = (7500, 7550, 7610, 7640)
    flash = root / "flash.b3s"
    # Resume in the middle of a pulse. The queued pose must inherit its palette
    # before the next game update rebuilds actor metadata.
    for state, frames, end, extra in (
        (seed, ticks[:-1], 7636, ["--sim-setup", "setup.toml", "--save-snapshot", flash]),
        (flash, ticks[-1:], ticks[-1] + 1, []),
    ):
        capture = subprocess.run(
            [
                *common,
                "--load-snapshot",
                state,
                *extra,
                "--preset",
                "modern-hd",
                "--internal-res",
                "2",
                "--widescreen",
                "16_9",
                "--set",
                "video.scene_preset=hd2d_plus",
                "--shot-present",
                "1280x720",
                "--shot",
                ",".join(map(str, frames)),
                "--frames",
                str(end),
            ],
            cwd=root,
            check=False,
            timeout=120,
        )
        if capture.returncode:
            raise RuntimeError((root / "shots/log.txt").read_text())
    # Both extension tips and the retail torso must brighten, recede and reach white together.
    probes = ((110, 228), (461, 130), (362, 275))
    levels = []
    for tick in ticks:
        image = media.parse_png(root / "shots" / f"shot-{tick}.png")
        levels.append([image.pixels[3 * (y * image.width + x) + 1] for x, y in probes])
    for point, (idle, rise, fall, peak) in zip(probes, zip(*levels, strict=True), strict=True):
        if not (rise > idle + 40 and fall < rise - 15 and peak >= 245):
            print(f"Target flash failed at {point}: {idle}, {rise}, {fall}, {peak}")
            return 1
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", help="Path to the bof3-enhanced executable")
    parser.add_argument(
        "--case",
        choices=("all", "gaist", *CASES),
        default="all",
        help="Single geometry route case to run (default: all)",
    )
    parser.add_argument(
        "--write-ref",
        type=Path,
        help="Write the 1x-raw geometry trace to this path for dependent runs",
    )
    parser.add_argument(
        "--ref",
        type=Path,
        help="Read the 1x-raw reference geometry trace from this path",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if not os.getenv("BOF3_DISC"):
        return 77
    errors = 0
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        if args.case == "gaist":
            pack = os.getenv("BOF3_GAIST_PACK")
            return check_target_flash(args.binary, root, Path(pack)) if pack else 77
        if args.case == "all":
            ref = run(args.binary, root, 1, False, copy_log=args.write_ref)
            errors += check(ref, 1, False, ref)
            for scale, smooth in ((1, True), (4, False), (4, True)):
                errors += check(run(args.binary, root, scale, smooth), scale, smooth, ref)
        elif args.case == "1x-raw":
            ref = run(args.binary, root, 1, False, copy_log=args.write_ref)
            errors += check(ref, 1, False, ref)
        else:
            scale, smooth = CASES[args.case]
            ref = parse_log(args.ref) if args.ref is not None else run(args.binary, root, 1, False)
            errors += check(run(args.binary, root, scale, smooth), scale, smooth, ref)
    return int(errors != 0)


if __name__ == "__main__":
    sys.exit(main())
