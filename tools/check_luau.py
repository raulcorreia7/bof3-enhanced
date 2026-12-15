#!/usr/bin/env python3
"""Luau quality gate wrapping luau-lsp, luau-analyze, selene, and stylua.

Enforces the repository contract that those tools do not check on their own:
`--!strict` on line 1, no `any`, explicit parameter/return types, no anonymous
inline `{ ... }` table types, and `bof3.d.luau` parity with `docs/`.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

STRIP_RE = re.compile(
    r"--\[(?P<eq>=*)\[.*?\]\1\]|--[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'|`(?:\\.|[^`\\])*`|\[(?P<seq>=*)\[.*?\]\2\]",
    re.DOTALL,
)
ANY_RE = re.compile(r"\bany\b")
FUNC_RE = re.compile(r"\bfunction\b(?:\s+([A-Za-z_][\w.:]*))?(?:\s*<[^>]*>)?\s*\(")
DECL_TYPE_RE = re.compile(r"(?:^|;)\s*(declare|local|for)\b([^\n=]*?):", re.MULTILINE)
TYPE_ALIAS_RE = re.compile(r"(?:^|[;\n])\s*(?:export\s+)?type\s+([A-Za-z_]\w*)(?:\s*<[^>]*>)?\s*=")
CAST_RE = re.compile(r"::\s*\{")
ANALYZE_LINE_RE = re.compile(r"^(.+?)\((\d+),(\d+)\)(.*)$")


def strip_literals(text: str) -> str:
    """Blank out comments and string literals while preserving line numbers."""
    return STRIP_RE.sub(lambda m: "\n" * m.group(0).count("\n") or " ", text)


def line_of(text: str, index: int) -> int:
    return text.count("\n", 0, index) + 1


def match_pair(text: str, start: int, opener: str, closer: str) -> int:
    depth = 0
    for idx in range(start, len(text)):
        ch = text[idx]
        if ch == opener:
            depth += 1
        elif ch == closer:
            depth -= 1
            if depth == 0:
                return idx
    return -1


def check_functions(code: str, path: Path, errors: list[str]) -> None:
    """Require explicit types on every parameter (except method `self`) and return value."""
    for match in FUNC_RE.finditer(code):
        if code[: match.start()].rstrip().endswith("=="):
            continue
        is_method = bool(match.group(1) and ":" in match.group(1))
        close = match_pair(code, match.end() - 1, "(", ")")
        if close == -1:
            continue
        raw_params = code[match.end() : close]
        params: list[str] = []
        depth = 0
        start = 0
        for idx, ch in enumerate(raw_params):
            depth += (ch in "(<{[") - (ch in ")>}]")
            if depth == 0 and ch == ",":
                params.append(raw_params[start:idx].strip())
                start = idx + 1
        if raw_params[start:].strip():
            params.append(raw_params[start:].strip())
        for idx, param in enumerate(params):
            if is_method and idx == 0 and param == "self":
                continue
            if ":" not in param:
                errors.append(f"{path}:{line_of(code, match.end())}: untyped parameter `{param}`")
            elif "{" in param.split(":", 1)[1]:
                errors.append(
                    f"{path}:{line_of(code, match.end())}: anonymous table type in parameter `{param}`"
                )
        tail = code[close + 1 :].lstrip()
        if not tail.startswith(":"):
            errors.append(f"{path}:{line_of(code, close)}: missing return type annotation")
        elif "{" in tail.splitlines()[0].split("=", 1)[0]:
            errors.append(f"{path}:{line_of(code, close)}: anonymous table type in return type")


def check_type_aliases(code: str, path: Path, errors: list[str]) -> None:
    """Allow a single top-level table body per named `type` alias; reject nested `{ ... }`."""
    for match in TYPE_ALIAS_RE.finditer(code):
        name = match.group(1)
        idx = match.end()
        brace = paren = angle = 0
        while idx < len(code):
            ch = code[idx]
            if ch in "(<{":
                if ch == "{":
                    brace += 1
                    if brace >= 2 or paren > 0 or angle > 0:
                        errors.append(
                            f"{path}:{line_of(code, idx)}: anonymous table type inside `type {name}`"
                        )
                elif ch == "(":
                    paren += 1
                else:
                    angle += 1
            elif ch == "}":
                brace -= 1
            elif ch == ")":
                paren -= 1
            elif ch == ">":
                angle -= 1
            elif ch == "\n" and brace == 0 and paren == 0 and angle == 0:
                nxt = code[idx + 1 :].lstrip()
                if not nxt.startswith(("|", "&", "->")):
                    break
            idx += 1


def check_policy(path: Path) -> list[str]:
    """Check strict-mode header, `any` prohibition, and named-type annotations for one file."""
    text = path.read_text(encoding="utf-8")
    errors: list[str] = []
    if not path.name.endswith(".d.luau") and (not text or text.splitlines()[0] != "--!strict"):
        errors.append(f"{path}:1: file must start with `--!strict`")
    code = strip_literals(text)
    for m in ANY_RE.finditer(code):
        errors.append(f"{path}:{line_of(code, m.start())}: forbidden `any` type")
    for m in CAST_RE.finditer(code):
        errors.append(f"{path}:{line_of(code, m.start())}: anonymous table type in `::` cast")
    for m in DECL_TYPE_RE.finditer(code):
        if m.group(1) == "local" and m.group(2).lstrip().startswith("function"):
            continue
        rest = code[m.end() :].splitlines()[0].split("=", 1)[0].split(" in ", 1)[0]
        if "{" in rest:
            errors.append(
                f"{path}:{line_of(code, m.start())}: anonymous table type in `{m.group(1)}`"
            )
    check_functions(code, path, errors)
    check_type_aliases(code, path, errors)
    return errors


def build_prelude(defs_path: Path) -> str:
    """Translate `bof3.d.luau` declarations into a strict prelude for `luau-analyze`."""
    lines = ["--!strict"]
    declared: list[str] = []
    for line in defs_path.read_text(encoding="utf-8").splitlines():
        if line.startswith("export type "):
            lines.append(line.removeprefix("export "))
        elif m := re.match(r"^declare function ([A-Za-z_]\w*)(\(.*\)):\s*(.+)$", line):
            fn_type = f"{m.group(2)} -> {m.group(3)}"
            lines.append(f"local {m.group(1)}: {fn_type} = (nil :: unknown) :: {fn_type}")
            declared.append(m.group(1))
        elif m := re.match(r"^declare ([A-Za-z_]\w*):\s*(.+)$", line):
            lines.append(f"local {m.group(1)}: {m.group(2)} = (nil :: unknown) :: {m.group(2)}")
            declared.append(m.group(1))
        else:
            lines.append(line)
    if declared:
        lines.append("local _: unknown = " + " or ".join(declared))
    return "\n".join(lines) + "\n"


def which(name: str) -> str | None:
    local_bin = str(Path.home() / ".local" / "bin")
    path_env = os.environ.get("PATH", "")
    return shutil.which(name, path=f"{local_bin}{os.pathsep}{path_env}" if path_env else local_bin)


def run_cmd(label: str, cmd: list[str], cwd: Path) -> list[str]:
    proc = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, check=False)
    if proc.returncode == 0:
        return []
    return [f"{label} failed (exit {proc.returncode}):\n{(proc.stdout + proc.stderr).strip()}"]


def run_luau_analyze(tool: str, defs: Path | None, scripts: list[Path], root: Path) -> list[str]:
    """Run `luau-analyze --mode=strict` against temporary wrappers carrying the `.d.luau` prelude."""
    prelude = build_prelude(defs) if defs is not None else "--!strict\n"
    offset_base = prelude.count("\n")
    with tempfile.TemporaryDirectory(prefix="bof3-luau-") as tmp:
        tmp_files: list[Path] = []
        origins: dict[str, tuple[Path, int]] = {}
        for idx, script in enumerate(scripts):
            src = script.read_text(encoding="utf-8").splitlines()
            offset = offset_base - 1 if src[:1] == ["--!strict"] else offset_base
            body = src[1:] if src[:1] == ["--!strict"] else src
            wrapped = Path(tmp) / f"m{idx}_{script.name}"
            wrapped.write_text(prelude + "\n".join(body) + "\n", encoding="utf-8")
            tmp_files.append(wrapped)
            origins[str(wrapped)] = (script, offset)
        proc = subprocess.run(
            [tool, "--mode=strict", *(str(p) for p in tmp_files)],
            cwd=root,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode == 0:
            return []
        out: list[str] = []
        for entry in (proc.stdout + proc.stderr).strip().splitlines():
            m = ANALYZE_LINE_RE.match(entry)
            if m and m.group(1) in origins:
                orig, off = origins[m.group(1)]
                out.append(f"{orig}:{max(1, int(m.group(2)) - off)}:{m.group(3)}{m.group(4)}")
            else:
                out.append(entry)
        return [f"luau-analyze failed (exit {proc.returncode}):\n" + "\n".join(out)]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="*")
    parser.add_argument("--defs", type=Path, default=None)
    parser.add_argument("--allow-missing-tools", action="store_true")
    args = parser.parse_args(argv)

    root = Path(__file__).resolve().parent.parent
    sdk_defs = root / "sdk" / "luau" / "bof3.d.luau"
    types_defs = root / "types" / "bof3.d.luau"
    defs = args.defs or (
        sdk_defs if sdk_defs.is_file() else types_defs if types_defs.is_file() else None
    )

    errors: list[str] = []
    docs_defs = root / "docs" / "bof3-mod-api.d.luau"
    if (
        sdk_defs.is_file()
        and docs_defs.is_file()
        and docs_defs.read_bytes() != sdk_defs.read_bytes()
    ):
        errors.append("docs/bof3-mod-api.d.luau is out of sync with sdk/luau/bof3.d.luau")

    files: list[Path] = []
    for item in args.paths:
        p = Path(item) if Path(item).is_absolute() else root / item
        files.extend(sorted(p.rglob("*.luau")) if p.is_dir() else [p] if p.is_file() else [])
    if not args.paths:
        if sdk_defs.is_file():
            files.extend(sorted((root / "sdk" / "luau").rglob("*.luau")))
        if types_defs.is_file():
            files.append(types_defs)
        if (root / "packs").is_dir():
            files.extend(sorted((root / "packs").rglob("*.luau")))
    files = list(dict.fromkeys(files))
    scripts = [p for p in files if not p.name.endswith(".d.luau")]
    if not files:
        print("check_luau: no .luau files found", file=sys.stderr)
        return 1

    for path in files:
        errors.extend(check_policy(path))

    str_scripts = [str(p) for p in scripts]
    lsp_cmd = [
        "analyze",
        "--platform=standard",
        *([f"--defs={defs}"] if defs else []),
        *str_scripts,
    ]
    stylua_cfg = (
        ["--config-path", str(root / "stylua.toml")] if (root / "stylua.toml").is_file() else []
    )
    tools = [
        ("luau-lsp", lambda t: run_cmd("luau-lsp", [t, *lsp_cmd], root)),
        ("luau-analyze", lambda t: run_luau_analyze(t, defs, scripts, root)),
        ("selene", lambda t: run_cmd("selene", [t, *str_scripts], root)),
        ("stylua", lambda t: run_cmd("stylua", [t, "--check", *stylua_cfg, *str_scripts], root)),
    ]
    if scripts:
        for name, invoke in tools:
            binary = which(name)
            if binary is not None:
                errors.extend(invoke(binary))
            elif not args.allow_missing_tools:
                errors.append(f"required tool not found in PATH or ~/.local/bin: {name}")

    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"check_luau: OK ({len(files)} file(s), {len(scripts)} script(s))")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
