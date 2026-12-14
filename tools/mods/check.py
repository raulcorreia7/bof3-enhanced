"""Check loose Enhanced authoring projects offline. Never load or execute mod code."""

import argparse
import re
import sys
import tomllib
from graphlib import CycleError, TopologicalSorter
from pathlib import Path

FORMATS = {"texture": (".png",), "brightmap": (".png",), "model": (".glb", ".gltf")}
FIELDS = {
    "id",
    "version",
    "edition",
    "api",
    "schema",
    "dependencies",
    "capabilities",
    "overrides",
    "scripts",
}
LIMIT = 256 * 1024


def identifier(value: object) -> str:
    if not isinstance(value, str) or not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", value):
        raise ValueError(f"invalid identifier {value!r}")
    return value


def names(data: dict, key: str) -> set[str]:
    items = data.get(key)
    if not isinstance(items, list):
        raise ValueError(f"{key} must be an array")
    result = {identifier(item) for item in items}
    if len(result) != len(items):
        raise ValueError(f"duplicate entry in {key}")
    return result


def source(root: Path, name: str) -> Path:
    path = root
    for part in name.split("/"):
        if part in ("", ".", "..") or any(c in part for c in "\\:\0"):
            raise ValueError(f"unsafe path {name!r}")
        path /= part
        if path.is_symlink():
            raise ValueError(f"symlink in {name!r}")
    if not path.is_file() or not path.stat().st_size:
        raise ValueError(f"missing or empty file {name!r}")
    return path


def check_references(root: Path, data: dict, capabilities: set[str]) -> None:
    overrides = data.get("overrides", [])
    scripts = data.get("scripts", [])
    if not isinstance(overrides, list) or not isinstance(scripts, list):
        raise ValueError("overrides and scripts must be arrays")
    targets = set()
    paths = set()
    for entry in overrides:
        if not isinstance(entry, dict) or entry.keys() != {"kind", "target", "path"}:
            raise ValueError("each override requires kind, target and path")
        kind = identifier(entry["kind"])
        target = identifier(entry["target"])
        if kind not in FORMATS or kind not in capabilities:
            raise ValueError(f"unsupported or undeclared override capability {kind}")
        if (kind, target) in targets:
            raise ValueError(f"duplicate {kind} target {target}")
        targets.add((kind, target))
        path = entry["path"]
        if (
            not isinstance(path, str)
            or not path.startswith("assets/")
            or not path.lower().endswith(FORMATS[kind])
        ):
            raise ValueError(f"invalid {kind} asset path {path!r}")
        if path.casefold() in paths:
            raise ValueError(f"duplicate asset path {path}")
        paths.add(path.casefold())
        source(root, path)

    for name in scripts:
        if "luau" not in capabilities:
            raise ValueError("scripts require the luau capability")
        if (
            not isinstance(name, str)
            or not name.startswith("scripts/")
            or not name.endswith(".luau")
        ):
            raise ValueError(f"invalid script path {name!r}")
        if name.casefold() in paths:
            raise ValueError(f"duplicate script path {name}")
        paths.add(name.casefold())
        with source(root, name).open("rb") as stream:
            if stream.readline(128) not in (b"--!strict", b"--!strict\n", b"--!strict\r\n"):
                raise ValueError(f"{name} must start with --!strict")


def project(root: Path) -> tuple[str, set[str]]:
    with source(root, "mod.toml").open("rb") as stream:
        raw = stream.read(LIMIT + 1)
    if len(raw) > LIMIT:
        raise ValueError("mod.toml exceeds 256 KiB")
    data = tomllib.loads(raw.decode("utf-8"))
    if extra := data.keys() - FIELDS:
        raise ValueError(f"unknown fields {sorted(extra)}")
    if "id" not in data:
        raise ValueError("missing mod id")
    mod_id = identifier(data["id"])
    version = data.get("version")
    if not isinstance(version, str) or not version.strip():
        raise ValueError("version must be a nonempty string")
    if data.get("edition") != "enhanced":
        raise ValueError("edition must be enhanced")
    for key in ("api", "schema"):
        if type(data.get(key)) is not int or data[key] != 1:
            raise ValueError(f"expected {key} = 1")
    capabilities = names(data, "capabilities")
    if unknown := capabilities - FORMATS.keys() - {"luau"}:
        raise ValueError(f"unknown capabilities {sorted(unknown)}")
    check_references(root, data, capabilities)
    return mod_id, names(data, "dependencies")


def check(roots: list[Path]) -> None:
    dependencies = {}
    for root in roots:
        try:
            mod_id, required = project(root)
        except (OSError, ValueError, RecursionError) as error:
            raise ValueError(f"{root}/mod.toml: {error}") from error
        if mod_id in dependencies:
            raise ValueError(f"duplicate mod id {mod_id}")
        dependencies[mod_id] = sorted(required)
    for mod_id, required in dependencies.items():
        if missing := set(required) - dependencies.keys():
            raise ValueError(f"{mod_id} missing dependencies {sorted(missing)}")
    try:
        TopologicalSorter(dependencies).prepare()
    except CycleError as error:
        raise ValueError(f"dependency cycle {' -> '.join(error.args[1])}") from error


def main(args: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projects", type=Path, nargs="+")
    try:
        check(parser.parse_args(args).projects)
    except ValueError as error:
        print(error, file=sys.stderr)
        return 1
    print("Enhanced authoring checks passed. Runtime compatibility unverified.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
