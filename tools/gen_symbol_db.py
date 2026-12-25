#!/usr/bin/env python3
"""Generate the raw-tier symbol and type registry of the game from a Decomp checkout.

Usage: tools/gen_symbol_db.py --decomp DIR --output FILE

Reads every image table in ``config/symbols`` (name, guest address, size, type) and the shared
headers under ``include`` (struct layouts, prototypes) and writes one C source. The compiler
supplies each field offset and size with ``offsetof``/``sizeof``, so the table holds the native
layout the game code uses. Each function carries its signature class; a signature the raw tier
cannot call is listed with the reason. No native address is recorded. Coverage goes to stdout.
"""

from __future__ import annotations

import argparse
import re
import sys
import tomllib
from collections import Counter
from pathlib import Path

SCALARS = {
    "u8": "u8",
    "char": "u8",
    "unsigned char": "u8",
    "s8": "s8",
    "signed char": "s8",
    "u16": "u16",
    "unsigned short": "u16",
    "s16": "s16",
    "short": "s16",
    "u32": "u32",
    "unsigned int": "u32",
    "unsigned": "u32",
    "s32": "s32",
    "int": "s32",
    "void": "void",
}
SKIPPED_HEADERS = ("platform/", "match/", "hooks/")
STRUCT = re.compile(r"\b(?:typedef\s+)?(struct|union)\s*(\w*)\s*\{")
TYPEDEF_TAG = re.compile(r"\btypedef\s+(?:struct|union)\s+(\w+)\s+(\w+)\s*;")
TYPEDEF_FUNC = re.compile(r"\btypedef\s+[\w\s\*]+\(\s*\*\s*(\w+)\s*\)\s*\(")
TYPEDEF_ALIAS = re.compile(r"\btypedef\s+((?:unsigned\s+|signed\s+)?\w+)\s+(\w+)\s*;")
DECLARATOR = re.compile(r"(\**)\s*(\w+)\s*((?:\[[^\]]*\])*)$")


def c_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def split_top(text: str, sep: str) -> list[str]:
    """Split at ``sep`` outside braces, brackets and parentheses."""
    parts, depth, start = [], 0, 0
    for i, ch in enumerate(text):
        if ch in "{[(":
            depth += 1
        elif ch in "}])":
            depth -= 1
        elif ch == sep and depth == 0:
            parts.append(text[start:i])
            start = i + 1
    parts.append(text[start:])
    return [p.strip() for p in parts if p.strip()]


def fields(body: str) -> tuple[list[tuple[str, str]], int]:
    """Return the named fields ``(name, type)`` of a struct body and how many were skipped."""
    found, skipped = [], 0
    for stmt in split_top(body, ";"):
        if "{" in stmt or ":" in stmt:
            skipped += 1
            continue
        pointer = re.search(r"\(\s*\*\s*(\w+)\s*\)", stmt)
        if pointer:
            found.append((pointer[1], "callback"))
            continue
        decls = split_top(stmt, ",")
        base = DECLARATOR.search(decls[0])
        if base is None:
            skipped += 1
            continue
        kind = " ".join(decls[0][: base.start()].split())
        for decl in [decls[0][base.start() :], *decls[1:]]:
            m = DECLARATOR.search(decl)
            if m:
                found.append((m[2], kind + m[1] + m[3].replace(" ", "")))
    return found, skipped


class Headers:
    """Struct layouts, scalar aliases and callback typedefs of the shared headers."""

    def __init__(self, decomp: Path, cparse) -> None:
        self.layouts: dict[str, tuple[str, str]] = {}
        self.aliases = dict(SCALARS)
        self.callbacks: set[str] = set()
        tags: dict[str, tuple[str, str]] = {}
        for path in sorted((decomp / "include").rglob("*.h")):
            rel = path.relative_to(decomp / "include").as_posix()
            if rel.startswith(SKIPPED_HEADERS):
                continue
            text = cparse.strip_comments(cparse.drop_dead(path.read_text(encoding="utf-8")))
            for m in STRUCT.finditer(text):
                end = cparse.matching_brace(text, m.end() - 1)
                if m[2]:
                    tags[m[2]] = (rel, text[m.end() : end])
                name = re.match(r"\s*(\w+)\s*;", text[end + 1 :])
                if m[0].startswith("typedef") and name:
                    self.layouts[name[1]] = (rel, text[m.end() : end])
            for tag, name in TYPEDEF_TAG.findall(text):
                if tag in tags:
                    self.layouts.setdefault(name, tags[tag])
            self.callbacks.update(TYPEDEF_FUNC.findall(text))
            for kind, name in TYPEDEF_ALIAS.findall(text):
                if kind in self.aliases:
                    self.aliases.setdefault(name, self.aliases[kind])

    def param(self, ctype: str) -> str | None:
        """Return the raw scalar class of a parameter or return type, or None."""
        ctype = re.sub(r"\b(const|volatile|struct|union|enum)\b", "", ctype).strip()
        if "(*)" in ctype or ctype in self.callbacks:
            return None
        if ctype.endswith("*") or ctype.endswith("]"):
            return "ptr"
        return self.aliases.get(" ".join(ctype.split()))


def signature(name: str, tree, headers: Headers) -> tuple[str, str]:
    """Return ``(class, text)``: SUPPORTED with ``ret(args)``, or the reason it is not."""
    decls = tree.kind(name, "def") or tree.kind(name, "proto")
    shapes = {(d.ret, tuple(t for t, _ in d.params), d.unspecified) for d in decls}
    if len(shapes) > 1:
        return "AMBIGUOUS", ""
    if not shapes or next(iter(shapes))[2]:
        return "NO_PROTOTYPE", ""
    ret, params, _ = shapes.pop()
    if "..." in params:
        return "VARIADIC", ""
    parts = [ret, *params]
    if any(re.sub(r"\b(const|struct|union)\b", "", p).strip() in headers.layouts for p in parts):
        return "AGGREGATE", ""
    classes = [headers.param(p) for p in parts]
    if any(c is None for c in classes) or "void" in classes[1:]:
        return "UNSUPPORTED_TYPE", ""
    return "SUPPORTED", f"{classes[0]}({','.join(classes[1:])})"


def generate(decomp: Path) -> tuple[str, Counter]:
    sys.path.insert(0, str(decomp / "tools"))
    from harness import cparse

    headers = Headers(decomp, cparse)
    sources = sorted(decomp.glob("src/**/*.c")) + sorted(decomp.glob("include/**/*.h"))
    texts = {
        p.relative_to(decomp).as_posix(): p.read_text(encoding="utf-8", errors="replace")
        for p in sources
        if "platform/psx/psyq" not in p.as_posix()
    }
    tree = cparse.Tree(texts)
    rows = []
    for table in sorted((decomp / "config" / "symbols").glob("*.toml")):
        for image, symbols in tomllib.loads(table.read_text(encoding="utf-8")).items():
            for name, row in symbols.items():
                rows.append((name, image, row))
    rows.sort(key=lambda r: (r[0], r[1]))

    used = sorted(
        {re.sub(r"[\s\*]|\[.*", "", r.get("type") or "") for _, _, r in rows} & set(headers.layouts)
    )
    layout_index = {name: i for i, name in enumerate(used)}
    stats: Counter = Counter()
    out = ["/* Generated by tools/gen_symbol_db.py; do not edit. */", "#include <stddef.h>"]
    out += [f'#include "{h}"' for h in sorted({headers.layouts[t][0] for t in used})]
    out += ['#include "game/dev/symbol_db.h"', "", "const SymbolDbField g_SymbolDbFields[] = {"]
    types, first = [], 0
    for name in used:
        found, skipped = fields(headers.layouts[name][1])
        stats["layout fields"] += len(found)
        stats["layout fields skipped"] += skipped
        for field, ftype in found:
            out.append(
                f"    {{{c_string(field)}, {c_string(ftype)}, (uint32_t)offsetof({name}, {field}),"
                f" (uint32_t)sizeof((({name}*)0)->{field})}},"
            )
        types.append(
            f"    {{{c_string(name)}, (uint32_t)sizeof({name}), {first}u, {len(found)}u}},"
        )
        first += len(found)
    out += [
        "};",
        "const SymbolDbType g_SymbolDbTypes[] = {",
        *types,
        "};",
        "",
        "const SymbolDbEntry g_SymbolDbEntries[] = {",
    ]
    for name, image, row in rows:
        ctype = row.get("type") or ""
        base = re.sub(r"[\s\*]|\[.*", "", ctype)
        layout = layout_index.get(base, -1) if "*" not in ctype else -1
        if ctype == "func":
            sig, text = signature(name, tree, headers)
            stats[f"func {sig}"] += 1
            kind = "SYMBOL_DB_FUNC"
        else:
            sig, text, kind = "NONE", "", "SYMBOL_DB_DATA"
            stats["data with layout" if layout >= 0 else "data without layout"] += 1
        out.append(
            f"    {{{c_string(name)}, {c_string(image)}, {c_string('' if ctype == 'func' else ctype)},"
            f" {c_string(text)}, 0x{row['addr']:08X}u, 0x{row.get('size', 0):X}u, {kind},"
            f" SYMBOL_DB_SIG_{sig}, {layout}}},"
        )
    out += [
        "};",
        "const size_t g_SymbolDbEntryCount = sizeof(g_SymbolDbEntries) / sizeof(g_SymbolDbEntries[0]);",
        "const size_t g_SymbolDbTypeCount = sizeof(g_SymbolDbTypes) / sizeof(g_SymbolDbTypes[0]);",
        "",
    ]
    stats["layouts"] = len(used)
    return "\n".join(out), stats


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--decomp", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    text, stats = generate(args.decomp.resolve())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text(encoding="utf-8") != text:
        args.output.write_text(text, encoding="utf-8")
    for key in sorted(stats):
        print(f"symbol_db: {key}: {stats[key]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
