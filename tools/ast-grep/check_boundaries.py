"""Compare direct Port header and vocabulary references with the reviewed baseline."""

import difflib
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = ROOT / "tools/ast-grep/boundaries"
ARCH = (ROOT / "arch_rules.txt").read_text()
LAYERS = [(n, p) for n, ps in re.findall(r"^layer +(\w+) += (.+)$", ARCH, re.M) for p in ps.split()]
DENIED = set(re.findall(r"^deny (\w+) -> (\w+)$", ARCH, re.M))
PATHS = re.findall(r"^deny path (\S+) -> (\S+)$", ARCH, re.M)
DECOMP = re.compile(
    r"^(area|audio|battle|common|gfx|hooks|match|menu|msg|scenario|slus)/"
    r"|^(common|game|types)\.h$"
    r"|^sys/(actor|cd|cd_format|dispatch|emi|exe|intr|loader_tail|lz77|math|scene|sched|scratchpad|str|task)\.h$"
)


MOD_API_OLD = re.compile(
    r"\bmod_host\.h\b|\bmodding::v[0-9]+\b|\b(?:ModApiV|MOD_API_V|mod_api_v)[0-9]+\b"
    r"|plugin[.-]luau|victory-luau|--victory-script|\"--plugin\""
    r"|\bkRawCapability\b|\braw_consent\b"
)


def second_mod_api() -> list[str]:
    """Every mod API surface lives in src/features/mods/script and src/api/mod/mod_api.h."""
    paths = subprocess.check_output(["git", "ls-files", "src", "docs", "tools"], text=True).split()
    found = [
        f"{path}: outside src/features/mods/script"
        for path in paths
        if path.startswith("src/modding/")
        or re.match(r"^src/features/mods/(?:v[0-9]+/|(?:manifest|runtime|vm)\.)", path)
    ]
    for path in paths:
        if (
            path in {"tools/ast-grep/check_boundaries.py", "tools/tests/test_check_boundaries.py"}
            or not Path(path).is_file()
        ):
            continue
        text = Path(path).read_text(errors="ignore")
        found += [
            f"{path}:{text.count(chr(10), 0, m.start()) + 1}: {m.group(0)}"
            for m in MOD_API_OLD.finditer(text)
        ]
    return found


def layer(path: str) -> str:
    return next((name for name, prefix in LAYERS if path.startswith(prefix)), "")


SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"}
RULE_DIR = Path("tools/ast-grep/rules")


def unassigned_sources(paths: list[str], layers: list[tuple[str, str]] = LAYERS) -> list[str]:
    return [
        path
        for path in paths
        if Path(path).suffix in SOURCE_SUFFIXES
        and not next((name for name, prefix in layers if path.startswith(prefix)), "")
    ]


def current_source_paths(root: Path = ROOT) -> list[str]:
    output = subprocess.check_output(
        [
            "git",
            "-C",
            str(root),
            "ls-files",
            "--cached",
            "--others",
            "--exclude-standard",
            "--",
            "src",
        ],
        text=True,
    )
    return [path for path in output.splitlines() if (root / path).is_file()]


def _glob_directory(pattern: str) -> str:
    parts = pattern.split("/")
    static: list[str] = []
    for part in parts:
        if any(token in part for token in "*?[{"):
            break
        static.append(part)
    if len(static) == len(parts):
        return "/".join(parts)
    return "/".join(static) or "."


def _rule_patterns(rule_file: Path) -> list[tuple[int, str, str]]:
    patterns: list[tuple[int, str, str]] = []
    section = ""
    for number, line in enumerate(rule_file.read_text(encoding="utf-8").splitlines(), 1):
        if re.match(r"^(files|ignores):\s*$", line):
            section = line.split(":", 1)[0]
            continue
        if re.match(r"^[A-Za-z_][A-Za-z0-9_-]*:", line):
            section = ""
            continue
        if section and (match := re.match(r"^\s+-\s+[\"']([^\"']+)[\"']\s*$", line)):
            patterns.append((number, section, match.group(1)))
    return patterns


def missing_rule_globs(root: Path = ROOT) -> list[str]:
    missing: list[str] = []
    for rule_file in sorted((root / RULE_DIR).glob("*.yml")):
        for number, section, pattern in _rule_patterns(rule_file):
            directory = _glob_directory(pattern)
            if not (root / directory).exists():
                missing.append(f"{rule_file.relative_to(root)}:{number} {section}: {pattern}")
    return missing


def structure_errors(root: Path = ROOT) -> list[str]:
    errors = [
        f"{path}: unassigned source (add it to arch_rules.txt)"
        for path in unassigned_sources(current_source_paths(root))
    ]
    errors.extend(f"{item}: rule path does not exist" for item in missing_rule_globs(root))
    return errors


def forbidden(source: str, name: str) -> bool:
    owner = layer(source)
    if not name.startswith(('"', "<")):
        return (owner, name) in DENIED

    header = re.sub(r"^(\.\.?/)*(src/)?", "", name[1:-1])
    # Decomp headers share Port directory names such as game/ and engine/.
    top = header.partition("/")[0]
    if DECOMP.match(header) or (
        top in ("engine", "game")
        and not Path("src", header).exists()
        and header != "game/disc_catalog.h"
    ):
        return owner != "game"
    if header.startswith("sys/"):
        return owner not in ("platform", "psyq")
    target = (
        header
        if header.startswith("third_party/")
        else next(
            (p for p in ("src/" + header, "src/api/" + header) if Path(p).exists()), "src/" + header
        )
    )
    return (owner, layer(target)) in DENIED or any(
        re.search(left, source) and re.search(right, target) for left, right in PATHS
    )


def current() -> list[str]:
    output = subprocess.check_output(
        ["ast-grep", "scan", "-c", HERE / "sgconfig.yml", "--json=compact", "src"]
    )
    counts = defaultdict(Counter)
    for match in json.loads(output):
        source, rule, name = match["file"], match["ruleId"], match["text"]
        if rule != "boundary" or forbidden(source, name):
            counts[source, rule][name] += 1

    lines = []
    for (source, rule), names in sorted(counts.items()):
        entries = [f"{name}*{n}" if n > 1 else name for name, n in sorted(names.items())]
        lines.append(f"{source} {rule} {' '.join(entries)}\n")
    return lines


def renamed_paths(revision: str) -> dict[str, str]:
    diff = subprocess.check_output(
        [
            "git",
            "diff",
            "--name-status",
            "--find-renames",
            "--diff-filter=R",
            revision,
            "--",
            "src",
        ],
        text=True,
    )
    paths = {}
    for line in diff.splitlines():
        _, before, after = line.split("\t")
        paths[before] = after
        paths[f'"{before.removeprefix("src/")}"'] = f'"{after.removeprefix("src/")}"'
    return paths


def references(lines: list[str], paths: dict[str, str]) -> Counter:
    result = Counter()
    for line in lines:
        source, rule, *entries = line.split()
        for entry in entries:
            name, _, count = entry.partition("*")
            result[paths.get(source, source), rule, paths.get(name, name)] += int(count or 1)
    return result


def main(argv: list[str] | None = None) -> int:
    args = list(sys.argv[1:] if argv is None else argv)
    layers = "--layers" in args
    rules = "--rules" in args
    structure = "--structure" in args
    if structure or layers or rules:
        if structure:
            errors = structure_errors()
        else:
            errors = []
            if layers:
                errors.extend(
                    f"{path}: unassigned source (add it to arch_rules.txt)"
                    for path in unassigned_sources(current_source_paths())
                )
            if rules:
                errors.extend(f"{item}: rule path does not exist" for item in missing_rule_globs())
        if errors:
            sys.stderr.write("\n".join(errors) + "\n")
            return 1
        if not any(arg not in ("--structure", "--layers", "--rules") for arg in args):
            return 0
    positional = [arg for arg in args if arg not in ("--structure", "--layers", "--rules")]
    if old := second_mod_api():
        sys.stderr.write("\n".join(old) + "\n")
        return 1
    baseline = HERE / "baseline.txt"
    baseline_rel = baseline.relative_to(ROOT)
    expected = baseline.read_text().splitlines(keepends=True)
    actual = current()
    if expected != actual:
        sys.stderr.writelines(difflib.unified_diff(expected, actual, str(baseline), "src"))
        return 1

    # Compare against the committed list locally and the first parent of the merge in PR builds.
    revision = positional[0] if positional else "HEAD"
    if subprocess.check_output(["git", "ls-tree", revision, "--", baseline_rel]):
        previous = subprocess.check_output(
            ["git", "show", f"{revision}:{baseline_rel.as_posix()}"], text=True
        )
        if added := references(actual, {}) - references(
            previous.splitlines(), renamed_paths(revision)
        ):
            sys.stderr.write(f"Boundary baseline grew since {revision}: {dict(added)}\n")
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
