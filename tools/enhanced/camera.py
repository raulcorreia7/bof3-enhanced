"""Emit a JSON inventory of explicit camera operations at a Decomp revision.

Run python3 tools/enhanced/camera.py [DECOMP] [--rev COMMIT]. Sites are in
source order per file. A route is an entry point for tracing, never evidence
that the site ran. SDK bodies, generated assembly and indirect writes are
outside this census. Null routes mark coverage gaps. Null projection fields
mean no explicit setter.
"""

import argparse
import json
import re
import subprocess
from dataclasses import asdict, dataclass
from pathlib import Path

DECOMP = Path(__file__).resolve().parents[2] / "third_party/bof3-decomp"

# Match statements rather than declarations or comments mentioning a call.
_STATEMENTS = (
    r"SetGeom(Offset|Screen)|Set(Rot|Trans)Matrix|PushMatrix|PopMatrix|gte_[[:alnum:]_]+|"
    r"Area_InitMapRenderer|Camera_Update|SetDefDrawEnv|SetDrawArea|PutDrawEnv|DrawOTag|"
    r"Area_AddActor|Area_AddGridActor|DECOMP_WS_[[:alnum:]_]+|"
    r"Actor_Create|Actor_ClearAll|Game_SpawnParty|Area_RunSetupStream|Area_QueueBattleActors|"
    r"Battle_Update(Effects|PartyActors|EnemyActors)|Area_DrawObjectSprite|"
    r"Party_RunFrame|Area_QueuePartyDraw|Area_QueueActors|Actor_DispatchAll|"
    r"Area_SceneDraw|Area_DrawGridActors|Area_DrawActors|SYS_LinkOT|HOOK_FRAME_BOUNDARY"
)
_PATTERN = (
    rf"^[[:space:]]*({_STATEMENTS})[[:space:]]*\("
    r"|^[[:space:]]*([^=]+=[[:space:]]*)?RotTrans(Pers[34]?)?\("
    r"|(^|[^[:alnum:]_])(ctc2|mtc2|lwc2|cop2)([^[:alnum:]_]|$)"
    r"|^[[:space:]]*if \(g_GameArea\.request_flags & AREA_LOAD_FLAG_WORLD_MAP\)"
)

_ROUTES = {
    "SYS_InitHardware": "boot / SYS_InitRuntime or SYS_StartLogo",
    "SYS_Main": "boot / submit current buffer, toggle, build and link next buffer",
    "Area_RunSetupRecord": "area setup / actor opcode allocates a spawned slot",
    "Area_DrawGridActors": "field or battle / merge actors and cells by key and depth",
    "Game_EnterArea": "area load / clear spawned slots, spawn party, reset view, run setup",
    "Area_InitMapRenderer": "area load / reset before world map and fishing branches",
    "Area_AddGridActor": "field / bit 0x80 bypasses grid projection via Area_AddActor",
    "Area_DrawObjectSprite": "sprite / bit 0x08 queues a temporary clip and restores draw.clip",
    "Scene_GlowStart": "scenario 15 / glow temporary clip and restore",
    "Area_RunFrame": "field / Game_UpdateField",
    "Area_RunScenarioFrame": "field / scenario",
    "Area_RunLoadingFrame": "field / loading",
    "Game_RunSceneFrame": "scene / party before camera",
    "Game_RunFieldFrame": "field / camera before queues",
    "Game_FishingEnd": "fishing / exit",
    "Fishing_RunFrame": "area030/04 / fishing",
    "Fishing_RunSceneFrame": "area030/04 / fishing scene",
    "Scene_EndingSaveSnapshot": "scenario 17 / ending",
    "Game_ProjectWorldPoint": "world point / scales by 1000 independently of H",
    "Battle_Update": "battle / step 5, inherits projection",
    "Camera_Update": "field or battle / area 189 delegates before rebuilding the view",
    "Area_DesertMapLeaderStart": "area189/13 / party slot 0 mode 13 step 0 before Camera_Update",
    "Area_SceneDraw": "field / draw actor queues, then clear counts",
}


@dataclass(frozen=True)
class Site:
    """One explicit operation, identified by image source and line even for shared addresses."""

    source: str
    line: int
    owner: str | None
    operation: str
    route: str | None
    offset: tuple[int, int] | None = None
    distance: int | None = None


def _route(source: str, owner: str | None, operation: str) -> str | None:
    if operation == "AREA_LOAD_FLAG_WORLD_MAP":
        if "/area/map/" in source:
            return "world map / map reset, ring inset or tile columns"
        return None
    if "/area189/13/" in source and owner == "func_801F2C04":
        return "area189/13 / Camera_Update wrapped view"
    if "/area060/13/" in source:
        if owner == "func_801F2C48":
            return "area060/13 / spawned type 24 mode 21 step 0 after party queue"
        if owner == "func_801F2C90":
            return "area060/13 / spawned type 24 mode 21 step 1 backdrop"
    return _ROUTES.get(owner) if owner else None


def _site(
    source: str, line: int, owner: str | None, statement: str, halves: dict[str, int]
) -> Site:
    code = re.sub(r"/\*.*?\*/", "", statement).strip()
    # Only a transform result can have an assignment on the left. Macro
    # arguments can contain comparisons, including == in the bridge pass.
    transform = re.search(r"\b(RotTrans(?:Pers[34]?)?)\(", code)
    operation = transform[1] if transform else code.split("(")[0].split()[0]
    if operation == "if":
        operation = "AREA_LOAD_FLAG_WORLD_MAP"
    offset = distance = None
    if operation in ("SetGeomOffset", "SetGeomScreen"):
        args = code.split("(", 1)[1].split(")", 1)[0].split(",")
        values = [halves[a] if a in halves else int(a, 0) for a in map(str.strip, args)]
        if operation == "SetGeomOffset":
            x, y = values
            offset = x, y
        else:
            (distance,) = values
    return Site(source, line, owner, operation, _route(source, owner, operation), offset, distance)


def _git(root: Path, *args: str) -> str:
    return subprocess.check_output(["git", "-C", root, *args], text=True)


def inventory(root: Path, revision: str = "HEAD") -> tuple[str, list[Site]]:
    """Read tracked sources, including engine/state even when ignored locally."""
    # Resolve a single object before peeling annotated tags. Keep caret syntax
    # out of the Windows/MSYS process boundary.
    obj = _git(root, "rev-parse", "--verify", "--end-of-options", revision).strip()
    commit = _git(root, "log", "-1", "--format=%H", obj, "--").strip()
    if not commit:
        raise ValueError(f"expected a commit for {revision}")
    header = _git(root, "show", f"{commit}:include/gfx/prim.h")
    halves = {}
    for axis in ("WIDTH", "HEIGHT"):
        size = re.search(rf"^#define\s+SCREEN_{axis}\s+(\d+)$", header, re.M)
        half = rf"^#define\s+SCREEN_HALF_{axis}\s+\(SCREEN_{axis} / 2\)$"
        if not size or not re.search(half, header, re.M):
            raise ValueError(f"unrecognized screen dimension: {axis}")
        halves[f"SCREEN_HALF_{axis}"] = int(size[1]) // 2

    rows = _git(
        root,
        "grep",
        "--no-color",
        "--threads=4",
        "-npE",
        _PATTERN,
        commit,
        "--",
        "src",
        "asm",
        "include",
        ":!include/psyq/**",
        ":!include/platform/psx/psyq/**",
    )
    sites = []
    owners = {}
    for row in rows.splitlines():
        # git grep -p separates function context with '=' and hits with ':'.
        match = re.fullmatch(r"[^:]+:([^:=]+)([:=])(\d+)\2(.*)", row)
        if not match:
            raise ValueError(f"unexpected grep output: {row}")
        source, separator, number, statement = match.groups()
        if separator == "=":
            name = re.search(r"(\w+)\s*[(:]", statement)
            owners[source] = name[1] if name else None
            continue
        sites.append(_site(source, int(number), owners.get(source), statement, halves))
    return commit, sites


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("decomp", type=Path, nargs="?", default=DECOMP)
    parser.add_argument("--rev", default="HEAD")
    args = parser.parse_args()
    commit, sites = inventory(args.decomp, args.rev)
    print(
        json.dumps(
            {"version": 1, "revision": commit, "sites": [asdict(s) for s in sites]}, indent=2
        )
    )


if __name__ == "__main__":
    main()
