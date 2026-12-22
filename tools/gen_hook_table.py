"""Generate the mod hook descriptor table from the decomp hook table (config/hooks.toml)."""

import argparse
import sys
import tomllib
from pathlib import Path

ARG_TYPES = (
    "int",
    "bool",
    "source",
    "stat",
    "battler",
    "character",
    "category",
    "item",
    "ability",
    "element",
    "enemy_type",
    "master",
    "area",
    "flag",
    "flags",
    "opcode",
    "track",
)
HOOK_KINDS = {"value": "MOD_HOOK_VALUE", "event": "MOD_HOOK_EVENT"}
EXTRA_KINDS = {
    "fix": "MOD_HOOK_FIX",
    "feature": "MOD_HOOK_FEATURE",
    "func": "MOD_HOOK_FUNC",
}
KINDS = HOOK_KINDS | EXTRA_KINDS
PUBLIC_TIERS = {"stable": "MOD_TIER_STABLE", "experimental": "MOD_TIER_EXPERIMENTAL"}
TIERS = PUBLIC_TIERS | {"internal": "MOD_TIER_INTERNAL"}
INTERNAL_REASONS = ("determinism", "host_only", "unproven")
APPLY = {"boot": "MOD_APPLY_BOOT", "area_load": "MOD_APPLY_AREA_LOAD"}
MAX_ARGS = 8


class TableError(ValueError):
    pass


def _validate_internal(row: dict) -> bool:
    if row.get("tier") != "internal":
        return False
    where = f"hook {row.get('name')}"
    if "api" in row:
        raise TableError(f"{where}: internal row cannot declare api")
    if "internal_reason" in row and row["internal_reason"] not in INTERNAL_REASONS:
        raise TableError(f"{where}: unknown internal_reason {row.get('internal_reason')!r}")
    return True


def _validate_hook(row: dict, allowed_kinds: dict[str, str]) -> dict:
    where = f"hook {row.get('name')}"
    if row.get("kind") not in allowed_kinds:
        raise TableError(f"{where}: api on kind {row.get('kind')!r}")
    if row.get("tier") not in PUBLIC_TIERS:
        raise TableError(f"{where}: tier must be stable or experimental")
    since = row.get("since")
    if not isinstance(since, int) or isinstance(since, bool):
        raise TableError(f"{where}: since is required")
    args = row.get("args", [])
    if len(args) > MAX_ARGS:
        raise TableError(f"{where}: more than {MAX_ARGS} args")
    for arg in args:
        if arg.get("type") not in ARG_TYPES:
            raise TableError(f"{where}: unknown arg type {arg.get('type')!r}")
    if row.get("cancel") and row["kind"] != "event":
        raise TableError(f"{where}: cancel on a {row['kind']} hook")
    if "range" in row and row["kind"] != "value":
        raise TableError(f"{where}: range on a {row['kind']} hook")
    if "range_max_arg" in row:
        if "range" not in row:
            raise TableError(f"{where}: range_max_arg needs range")
        if row["range_max_arg"] not in [a["name"] for a in args]:
            raise TableError(f"{where}: range_max_arg names no arg")
    return row


def _collect_kind(
    rows: list[dict], allowed_kinds: dict[str, str], *, skip_other: set[str]
) -> list[dict]:
    hooks = []
    for row in rows:
        if _validate_internal(row):
            continue
        if "api" not in row or row.get("kind") in skip_other:
            continue
        hooks.append(_validate_hook(row, allowed_kinds))
    ids = [h["id"] for h in hooks]
    if len(ids) != len(set(ids)):
        raise TableError("duplicate hook id")
    return sorted(hooks, key=lambda h: h["id"])


def descriptors(rows: list[dict]) -> list[dict]:
    return _collect_kind(
        rows, HOOK_KINDS, skip_other={"row", "base", "cap", "fix", "feature", "func"}
    )


def funcs(rows: list[dict]) -> list[dict]:
    return _collect_kind(
        rows,
        {"func": "MOD_HOOK_FUNC"},
        skip_other={"value", "event", "row", "base", "cap", "fix", "feature"},
    )


def fixes(rows: list[dict]) -> list[dict]:
    return _collect_kind(
        rows,
        {"fix": "MOD_HOOK_FIX"},
        skip_other={"value", "event", "row", "base", "cap", "func", "feature"},
    )


def features(rows: list[dict]) -> list[dict]:
    return _collect_kind(
        rows,
        {"feature": "MOD_HOOK_FEATURE"},
        skip_other={"value", "event", "row", "base", "cap", "func", "fix"},
    )


def tables(rows: list[dict]) -> list[dict]:
    found = []
    for row in rows:
        if _validate_internal(row):
            continue
        if row.get("kind") != "row" or "apply" not in row:
            continue
        where = f"row {row.get('name')}"
        if row["apply"] not in APPLY:
            raise TableError(f"{where}: apply must be boot or area_load")
        if not row.get("symbol") or not row.get("api"):
            raise TableError(f"{where}: an applied row needs symbol and api")
        found.append(row)
    return sorted(found, key=lambda r: r["id"])


def caps(rows: list[dict]) -> list[dict]:
    found = []
    for row in rows:
        if _validate_internal(row):
            continue
        if row.get("kind") != "cap":
            continue
        if not isinstance(row.get("key"), str) or not row["key"]:
            raise TableError(f"cap {row.get('name')}: key is required")
        default = row.get("default")
        if not isinstance(default, int) or isinstance(default, bool):
            raise TableError(f"cap {row.get('name')}: integer default is required")
        found.append(row)
    keys = [row["key"] for row in found]
    if len(keys) != len(set(keys)):
        raise TableError("duplicate cap key")
    return sorted(found, key=lambda row: row["id"])


def bases(rows: list[dict]) -> list[str]:
    found = []
    for row in rows:
        if _validate_internal(row):
            continue
        if row.get("kind") != "base":
            continue
        key = row.get("key")
        if not isinstance(key, str) or not key:
            raise TableError(f"base {row.get('name')}: key is required")
        found.append(key)
    if len(found) != len(set(found)):
        raise TableError("duplicate base key")
    return sorted(found)


def c_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def entry(hook: dict) -> str:
    args = hook.get("args", [])
    names = ", ".join(c_string(a["name"]) for a in args) or "nullptr"
    types = ", ".join(f"MOD_ARG_{a['type'].upper()}" for a in args) or "0"
    low, high = hook.get("range", (0, 0))
    names_only = [a["name"] for a in args]
    max_arg = (
        names_only.index(hook["range_max_arg"]) if "range_max_arg" in hook else "MOD_HOOK_NO_ARG"
    )
    return (
        f"    ModHook{{{c_string(hook['api'])}, {{{names}}}, {low}, {high}, {hook['id']}, "
        f"{hook['since']}, {KINDS[hook['kind']]}, {TIERS[hook['tier']]}, "
        f"{int(bool(hook.get('cancel')))}, {int('range' in hook)}, {len(args)}, {max_arg}, {{{types}}}}},"
    )


def table_entry(row: dict) -> str:
    return f"    ModTable{{{c_string(row['api'])}, {c_string(row['symbol'])}, {row['id']}, {APPLY[row['apply']]}}},"


def cap_entry(row: dict) -> str:
    return f"    ModCap{{{c_string(row['key'])}, {row['default']}}},"


def _array_lines(elem_type: str, name: str, items: list[str]) -> list[str]:
    if not items:
        return [f"inline constexpr std::array<{elem_type}, 0> {name}{{}};"]
    return [
        f"inline constexpr std::array<{elem_type}, {len(items)}> {name}{{{{",
        *items,
        "}};",
    ]


def _index_line(name: str, items: list[dict]) -> str:
    top = max((h["id"] for h in items), default=-1)
    index = [-1] * (top + 1)
    for position, hook in enumerate(items):
        index[hook["id"]] = position
    if not index:
        return f"inline constexpr std::array<std::int16_t, 0> {name}{{}};"
    return (
        f"inline constexpr std::array<std::int16_t, {len(index)}> {name}{{{{"
        + ", ".join(str(i) for i in index)
        + "}};"
    )


def render(
    hooks: list[dict],
    applied: list[dict] = (),
    func_hooks: list[dict] = (),
    fix_hooks: list[dict] = (),
    feature_hooks: list[dict] = (),
    cap_rows: list[dict] = (),
    base_keys: list[str] = (),
) -> str:
    lines = [
        "#pragma once",
        "",
        '#include "mod/mod_api.h"',
        "",
        "#include <array>",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace bof3",
        "{",
        "struct ModCap",
        "{",
        "    const char* key;",
        "    std::int64_t default_value;",
        "};",
        "",
        *_array_lines("ModHook", "kModHooks", [entry(h) for h in hooks]),
        _index_line("kModHookIndex", hooks),
        *_array_lines("ModTable", "kModTables", [table_entry(r) for r in applied]),
        *_array_lines("ModHook", "kModFuncs", [entry(h) for h in func_hooks]),
        _index_line("kModFuncIndex", func_hooks),
        *_array_lines("ModHook", "kModFixes", [entry(h) for h in fix_hooks]),
        *_array_lines("ModHook", "kModFeatures", [entry(h) for h in feature_hooks]),
        *_array_lines("ModCap", "kModCaps", [cap_entry(c) for c in cap_rows]),
        *_array_lines(
            "std::string_view", "kModBaseKeys", [f"    {c_string(k)}," for k in base_keys]
        ),
        "}",
        "",
    ]
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--empty",
        action="store_true",
        help="emit an empty hook table when building Classic against Decomp main without hooks.toml",
    )
    parser.add_argument("hooks", type=Path, nargs="?", help="config/hooks.toml of the decomp")
    parser.add_argument("output", type=Path, help="generated header")
    options = parser.parse_args(argv)
    if options.empty:
        if options.hooks is not None:
            parser.error("cannot pass both --empty and a hooks.toml path")
        text = render([], [], [], [], [], [])
    else:
        if options.hooks is None:
            parser.error("hooks path is required unless --empty is passed")
        try:
            table = tomllib.loads(options.hooks.read_text(encoding="utf-8"))
            rows = table.get("hook", [])
            text = render(
                descriptors(rows),
                tables(rows),
                funcs(rows),
                fixes(rows),
                features(rows),
                caps(rows),
                bases(rows),
            )
        except (TableError, tomllib.TOMLDecodeError) as error:
            print(f"{options.hooks}: {error}", file=sys.stderr)
            return 1
    options.output.parent.mkdir(parents=True, exist_ok=True)
    if not options.output.exists() or options.output.read_text(encoding="utf-8") != text:
        options.output.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
