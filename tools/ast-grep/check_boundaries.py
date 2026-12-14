"""Compare direct Port header and vocabulary references with the reviewed baseline."""

import difflib
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

HERE = Path("tools/ast-grep/boundaries")
ARCH = Path("arch_rules.txt").read_text()
LAYERS = [(n, p) for n, ps in re.findall(r"^layer +(\w+) += (.+)$", ARCH, re.M) for p in ps.split()]
DENIED = set(re.findall(r"^deny (\w+) -> (\w+)$", ARCH, re.M))
PATHS = re.findall(r"^deny path (\S+) -> (\S+)$", ARCH, re.M)
DECOMP = re.compile(
    r"^(area|audio|battle|common|gfx|hooks|match|menu|msg|scenario|slus)/"
    r"|^(common|game|types)\.h$"
    r"|^sys/(actor|cd|cd_format|dispatch|emi|exe|intr|loader_tail|lz77|math|scene|sched|scratchpad|str|task)\.h$"
)


MOD_API_OLD = re.compile(
    r"\bmod_host\.h\b|\bmodding::(?!v1\b)|\b(?:ModApiV|MOD_API_V|mod_api_v)[02-9]\b"
    r"|\bmodding::v[02-9]\b|plugin[.-]luau|victory-luau|--victory-script|\"--plugin\""
    r"|\bkRawCapability\b|\braw_consent\b"
)


def second_mod_api() -> list[str]:
    """Every mod API surface lives in src/features/mods/v1 and src/api/mod/mod_api_v1.h."""
    paths = subprocess.check_output(["git", "ls-files", "src", "docs", "tools"], text=True).split()
    found = [
        f"{path}: outside src/features/mods/v1"
        for path in paths
        if path.startswith("src/modding/")
        or re.match(r"^src/features/mods/(?:v[02-9]/|(?:manifest|runtime|vm)\.)", path)
    ]
    for path in paths:
        if path == "tools/ast-grep/check_boundaries.py" or not Path(path).is_file():
            continue
        text = Path(path).read_text(errors="ignore")
        found += [
            f"{path}:{text.count(chr(10), 0, m.start()) + 1}: {m.group(0)}"
            for m in MOD_API_OLD.finditer(text)
        ]
    return found


def layer(path: str) -> str:
    return next((name for name, prefix in LAYERS if path.startswith(prefix)), "")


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


if __name__ == "__main__":
    if old := second_mod_api():
        sys.stderr.write("\n".join(old) + "\n")
        sys.exit("Keep one mod API (modding::v1, mod_api_v1.h); remove the older surface.")
    baseline = HERE / "baseline.txt"
    expected = baseline.read_text().splitlines(keepends=True)
    actual = current()
    if expected != actual:
        sys.stderr.writelines(difflib.unified_diff(expected, actual, str(baseline), "src"))
        sys.exit("Remove new boundary violations and drop resolved entries from the baseline.")

    # Compare against the committed list locally and the first parent of the merge in PR builds.
    revision = sys.argv[1] if len(sys.argv) > 1 else "HEAD"
    if subprocess.check_output(["git", "ls-tree", revision, "--", baseline]):
        previous = subprocess.check_output(["git", "show", f"{revision}:{baseline}"], text=True)
        if added := references(actual, {}) - references(
            previous.splitlines(), renamed_paths(revision)
        ):
            sys.exit(f"Boundary baseline grew since {revision}: {dict(added)}")
