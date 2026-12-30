"""Compare direct Port header and vocabulary references with the reviewed baseline."""

import difflib
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from functools import cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = ROOT / "tools/ast-grep/boundaries"
ARCH = (ROOT / "arch_rules.txt").read_text()
LAYERS = [(n, p) for n, ps in re.findall(r"^layer +(\w+) += (.+)$", ARCH, re.M) for p in ps.split()]
DENIED = set(re.findall(r"^deny (\w+) -> (\w+)$", ARCH, re.M))
PATHS = re.findall(r"^deny path (\S+) -> (\S+)$", ARCH, re.M)
COMPILED_PATHS = [(re.compile(left), re.compile(right)) for left, right in PATHS]
GENERATED_SCAN_SKIP = frozenset({"src/engine/platform/video/shaders/psx_spv.c"})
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


_MOD_API_HINTS = (
    "mod_host",
    "modding::v",
    "ModApiV",
    "MOD_API_V",
    "mod_api_v",
    "plugin",
    "victory-luau",
    "victory-script",
    "kRawCapability",
    "raw_consent",
)


def second_mod_api() -> list[str]:
    """Every mod API surface lives in src/engine/modding/script and src/sdk/mod/mod_api.h."""
    paths = subprocess.check_output(["git", "ls-files", "src", "docs", "tools"], text=True).split()
    found = [
        f"{path}: outside src/engine/modding/script"
        for path in paths
        if path.startswith("src/modding/")
        or re.match(r"^src/engine/modding/(?:v[0-9]+/|(?:manifest|runtime|vm)\.)", path)
    ]
    for path in paths:
        if (
            path in {"tools/ast-grep/check_boundaries.py", "tools/tests/test_check_boundaries.py"}
            or path in GENERATED_SCAN_SKIP
            or not Path(path).is_file()
        ):
            continue
        text = Path(path).read_text(errors="ignore")
        if not any(hint in text for hint in _MOD_API_HINTS):
            continue
        found += [
            f"{path}:{text.count(chr(10), 0, m.start()) + 1}: {m.group(0)}"
            for m in MOD_API_OLD.finditer(text)
        ]
    return found


FINE_LAYERS = frozenset(
    {
        "platform_api",
        "host_io",
        "video_sdl",
        "settings",
        "engine_core",
        "ui_toolkit",
        "features",
        "ui_screens",
        "app_session",
    }
)


def path_layers(path: str, layers: list[tuple[str, str]] = LAYERS) -> tuple[str, ...]:
    best_coarse = ""
    best_coarse_len = -1
    best_fine = ""
    best_fine_len = -1
    for name, prefix in layers:
        if not path.startswith(prefix):
            continue
        if name in FINE_LAYERS:
            if len(prefix) > best_fine_len:
                best_fine = name
                best_fine_len = len(prefix)
        elif len(prefix) > best_coarse_len:
            best_coarse = name
            best_coarse_len = len(prefix)
    result: list[str] = []
    if best_coarse:
        result.append(best_coarse)
    if best_fine:
        result.append(best_fine)
    return tuple(result)


def layer(path: str, layers: list[tuple[str, str]] = LAYERS) -> str:
    best_name = ""
    best_len = -1
    for name, prefix in layers:
        if path.startswith(prefix) and (
            len(prefix) > best_len or (len(prefix) == best_len and name in FINE_LAYERS)
        ):
            best_name = name
            best_len = len(prefix)
    return best_name


SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"}
RULE_DIR = Path("tools/ast-grep/rules")


def unassigned_sources(paths: list[str], layers: list[tuple[str, str]] = LAYERS) -> list[str]:
    return [
        path for path in paths if Path(path).suffix in SOURCE_SUFFIXES and not layer(path, layers)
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


CANONICAL_NAMESPACES = frozenset(
    {"core", "platform", "psx", "runtime", "scaling", "ui", "modding", "bof3"}
)
CANONICAL_PLATFORM_SUB = frozenset({"gfx", "audio", "input", "net", "media", "memory"})
CANONICAL_SUBNAMESPACES: dict[str, frozenset[str]] = {
    "core": frozenset(
        {
            "cache",
            "clock",
            "endian",
            "fs",
            "hash",
            "i18n",
            "jobs",
            "json",
            "math",
            "memory",
            "os",
            "rng",
            "string",
            "toml",
        }
    ),
    "platform": CANONICAL_PLATFORM_SUB,
    "runtime": frozenset({"data"}),
}
LEGACY_NAMESPACE_LIMITS: dict[str, int] = {}
GENERIC_LAYER_DIRS = (
    "src/engine/",
    "src/compat/psx/",
    "src/hosts/launcher/",
)
GENERIC_PREFIX_BASELINE: dict[str, int] = {}

_LEX_NOISE = re.compile(
    r"//[^\n]*"
    r"|/\*.*?\*/"
    r'|R"([A-Za-z0-9_]*)\(.*?\)\1"'
    r'|"(?:\\.|[^"\\])*"'
    r"|(?:\b0[xXbB])?[0-9][0-9a-fA-FA-Za-z_]*'(?:'?[0-9a-fA-FA-Za-z_])*"
    r"|'(?:\\.|[^'\\])'",
    re.DOTALL,
)
_LEX_NOISE_NO_QUOTE = re.compile(
    r"//[^\n]*"
    r"|/\*.*?\*/"
    r'|R"([A-Za-z0-9_]*)\(.*?\)\1"'
    r'|"(?:\\.|[^"\\])*"',
    re.DOTALL,
)
_NS_TOKEN = re.compile(
    r"\b(?:inline\s+)?namespace\s+([A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*)\s*\{"
    r"|\b(?:inline\s+)?namespace\s*\{"
    r"|\{|\}"
)
_PREFIX_TOKENS = ("Bof3", "BOF3_", "Enhanced", "ENHANCED_")
_PREFIX = r"(?:Bof3|BOF3_|Enhanced|ENHANCED_)[A-Za-z0-9_]*"
_PREFIX_TYPE_DECL = re.compile(
    rf"\b(?:namespace|class|struct|union|enum(?:\s+(?:class|struct))?|using)\s+({_PREFIX})\b"
    rf"|\btypedef\b[^;]*\b({_PREFIX})\s*;"
)
_PREFIX_FUNC_DECL = re.compile(
    r"^\s*(?:(?:inline|static|constexpr|consteval|virtual|explicit|extern|nodiscard|friend)\s+|\[\[[^\]]*\]\]\s*)*"
    rf"([A-Za-z_][A-Za-z0-9_:<>*&\s]*?)\s+({_PREFIX})\s*\(",
    re.MULTILINE,
)
_NON_TYPE_KEYWORDS = frozenset(
    {
        "return",
        "co_return",
        "sizeof",
        "alignof",
        "decltype",
        "typeid",
        "if",
        "while",
        "for",
        "switch",
        "case",
        "throw",
        "new",
        "delete",
        "else",
        "do",
    }
)


def _strip_comments_and_literals(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith(("//", "/*", 'R"')):
            return "\n" * token.count("\n") + " "
        if token.startswith('"'):
            return '""'
        if token.startswith("'"):
            return "''"
        return token.replace("'", "")

    pattern = _LEX_NOISE if "'" in text else _LEX_NOISE_NO_QUOTE
    return pattern.sub(replace, text)


def is_canonical_namespace(name: str) -> bool:
    parts = name.split("::")
    root = parts[0]
    if root not in CANONICAL_NAMESPACES:
        return False
    if len(parts) == 1:
        return True
    if parts[1] == "detail":
        return len(parts) == 2
    if parts[1] in CANONICAL_SUBNAMESPACES.get(root, ()):
        return len(parts) == 2 or (len(parts) == 3 and parts[2] == "detail")
    return False


def _raw_source(root: Path, rel: str, cache: dict[str, str] | None) -> str:
    if cache is not None and rel in cache:
        return cache[rel]
    raw = (root / rel).read_text(encoding="utf-8", errors="ignore")
    if cache is not None:
        cache[rel] = raw
    return raw


def _cleaned_source(
    root: Path,
    rel: str,
    cache: dict[str, str] | None,
    raw_cache: dict[str, str] | None = None,
) -> str:
    if cache is not None and rel in cache:
        return cache[rel]
    raw = _raw_source(root, rel, raw_cache)
    cleaned = _strip_comments_and_literals(raw)
    if cache is not None:
        cache[rel] = cleaned
    return cleaned


def _cleaned_if_contains(
    root: Path,
    rel: str,
    needles: tuple[str, ...],
    cleaned_cache: dict[str, str] | None,
    raw_cache: dict[str, str] | None,
) -> str | None:
    if cleaned_cache is None or rel not in cleaned_cache:
        raw = _raw_source(root, rel, raw_cache)
        if not any(tok in raw for tok in needles):
            return None
    cleaned = _cleaned_source(root, rel, cleaned_cache, raw_cache)
    return cleaned if any(tok in cleaned for tok in needles) else None


def namespace_ratchet_errors(
    root: Path = ROOT,
    paths: list[str] | None = None,
    limits: dict[str, int] | None = None,
    cleaned_cache: dict[str, str] | None = None,
    raw_cache: dict[str, str] | None = None,
) -> list[str]:
    source_paths = current_source_paths(root) if paths is None else paths
    allowed = LEGACY_NAMESPACE_LIMITS if limits is None else limits
    counts: Counter[str] = Counter()
    errors: list[str] = []

    for rel in source_paths:
        if rel in GENERATED_SCAN_SKIP or Path(rel).suffix not in SOURCE_SUFFIXES:
            continue
        cleaned = _cleaned_if_contains(root, rel, ("namespace",), cleaned_cache, raw_cache)
        if cleaned is None:
            continue
        depth = 0
        stack: list[tuple[int, str | None]] = []
        for match in _NS_TOKEN.finditer(cleaned):
            token = match.group(0)
            if token == "}":
                if stack and stack[-1][0] == depth:
                    stack.pop()
                depth -= 1
                continue
            if token == "{":
                depth += 1
                continue
            depth += 1
            ns_name = match.group(1)
            if ns_name is None:
                stack.append((depth, None))
                continue
            if any(parent is None for _, parent in stack):
                stack.append((depth, ns_name))
                continue
            parent_parts = [parent for _, parent in stack if parent is not None]
            full_name = "::".join([*parent_parts, ns_name]) if parent_parts else ns_name
            stack.append((depth, ns_name))
            if not is_canonical_namespace(full_name):
                counts[full_name] += 1
        if depth != 0 or stack:
            errors.append(f"{rel}: unbalanced braces during namespace scan (depth={depth})")

    for ns_name, count in sorted(counts.items()):
        if ns_name not in allowed:
            errors.append(
                f"new non-canonical namespace '{ns_name}' ({count}) - use one of the 7 canonical namespaces"
            )
        elif count > allowed[ns_name]:
            errors.append(
                f"legacy namespace '{ns_name}' grew: {count} > {allowed[ns_name]} (shrink-only)"
            )
    return errors


def generic_prefix_errors(
    root: Path = ROOT,
    paths: list[str] | None = None,
    baseline: dict[str, int] | None = None,
    cleaned_cache: dict[str, str] | None = None,
    raw_cache: dict[str, str] | None = None,
) -> list[str]:
    source_paths = current_source_paths(root) if paths is None else paths
    allowed = GENERIC_PREFIX_BASELINE if baseline is None else baseline
    errors: list[str] = []

    for rel in source_paths:
        if (
            rel in GENERATED_SCAN_SKIP
            or Path(rel).suffix not in SOURCE_SUFFIXES
            or not rel.startswith(GENERIC_LAYER_DIRS)
        ):
            continue
        cleaned = _cleaned_if_contains(root, rel, _PREFIX_TOKENS, cleaned_cache, raw_cache)
        if cleaned is None:
            continue
        code = "\n".join(
            "" if line.lstrip().startswith("#") else line for line in cleaned.splitlines()
        )
        hits: list[str] = []
        for match in _PREFIX_TYPE_DECL.finditer(code):
            symbol = match.group(1) or match.group(2)
            if symbol:
                hits.append(symbol)
        for match in _PREFIX_FUNC_DECL.finditer(code):
            prefix_text = match.group(1).strip()
            symbol = match.group(2)
            if "=" in prefix_text:
                continue
            last_word = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", prefix_text)
            if last_word and last_word[-1] in _NON_TYPE_KEYWORDS:
                continue
            hits.append(symbol)
        limit = allowed.get(rel, 0)
        if len(hits) > limit:
            sample = ", ".join(hits[:5])
            errors.append(
                f"{rel}: generic-layer game/edition prefix declarations ({len(hits)} > {limit}): {sample}"
            )
    return errors


HEADER_SUFFIXES = {".h", ".hh", ".hpp"}
DIRECTORY_NAMESPACES: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("src/sdk/hooks/", ("bof3",)),
    ("src/sdk/mod/", ("modding",)),
    ("src/sdk/runtime/", ("runtime",)),
    ("src/hosts/", ("runtime",)),
    ("src/engine/core/i18n/", ("core::i18n",)),
    ("src/engine/core/jobs/", ("core::jobs",)),
    ("src/engine/core/json/", ("core::json",)),
    ("src/engine/core/memory/cache_pool.h", ("core::cache",)),
    ("src/engine/core/memory/", ("core::memory",)),
    ("src/engine/platform/os/", ("core", "platform::memory")),
    ("src/engine/platform/linux/", ("platform", "core")),
    ("src/engine/platform/macos/", ("platform", "core")),
    ("src/engine/platform/posix/", ("platform", "core")),
    ("src/engine/platform/stub/", ("platform", "core")),
    ("src/engine/platform/wasm/", ("platform", "core")),
    ("src/engine/platform/win32/", ("platform", "core")),
    ("src/engine/core/", ("core",)),
    ("src/compat/psx/", ("psx",)),
    ("src/engine/data/", ("runtime::data",)),
    ("src/engine/media/", ("runtime", "platform::media")),
    ("src/engine/modding/", ("modding",)),
    ("src/engine/", ("runtime",)),
    ("src/games/bof3/", ("bof3",)),
    ("src/hosts/launcher/", ("runtime",)),
    (
        "src/engine/platform/api/",
        ("platform", "platform::gfx", "platform::audio", "platform::input", "platform::net"),
    ),
    ("src/engine/platform/audio/", ("platform::audio",)),
    ("src/engine/platform/input/", ("platform::input",)),
    ("src/engine/platform/net/", ("platform::net",)),
    ("src/engine/platform/video/mpeg1.", ("platform::media",)),
    ("src/engine/platform/video/sdl/ui2d.cpp", ("platform::gfx", "platform")),
    ("src/engine/platform/video/", ("platform::gfx",)),
    ("src/engine/platform/window/host.cpp", ("platform", "platform::gfx")),
    ("src/engine/platform/", ("platform",)),
    ("src/engine/runtime/", ("runtime",)),
    ("src/engine/scaling/", ("scaling",)),
    ("src/engine/ui/", ("ui",)),
    ("src/engine/updater/", ("runtime",)),
)
_FWD_DECL_STMT = re.compile(
    r"^(?:template\s*<[^>]*>\s*)?"
    r"(?:class|struct|union|enum(?:\s+(?:class|struct))?)\s+"
    r"[A-Za-z_][A-Za-z0-9_]*(?:\s*:\s*[A-Za-z0-9_:\s]+)?$"
)


def expected_directory_namespaces(path: str) -> tuple[str, ...]:
    best: tuple[str, ...] = ()
    best_len = -1
    for prefix, namespaces in DIRECTORY_NAMESPACES:
        if path.startswith(prefix) and len(prefix) > best_len:
            best = namespaces
            best_len = len(prefix)
    return best


def _namespace_matches_owner(full_name: str, allowed: tuple[str, ...]) -> bool:
    return any(full_name == owner or full_name.startswith(f"{owner}::") for owner in allowed)


def _is_forward_decl_only(body: str) -> bool:
    if "{" in body or "}" in body:
        return False
    code = "\n".join("" if line.lstrip().startswith("#") else line for line in body.splitlines())
    statements = [part.strip() for part in code.split(";") if part.strip()]
    if not statements:
        return True
    return all(_FWD_DECL_STMT.match(stmt) is not None for stmt in statements)


def _extract_namespace_blocks(cleaned: str) -> list[tuple[str, int, int, list[tuple[int, int]]]]:
    depth = 0
    stack: list[tuple[int, str | None, str | None, int, int, list[tuple[int, int]]]] = []
    blocks: list[tuple[str, int, int, list[tuple[int, int]]]] = []

    for match in _NS_TOKEN.finditer(cleaned):
        token = match.group(0)
        if token == "}":
            if stack and stack[-1][0] == depth:
                _, _, full_name, decl_start, open_end, child_spans = stack.pop()
                if full_name is not None:
                    blocks.append((full_name, open_end, match.start(), child_spans))
                if stack:
                    stack[-1][5].append((decl_start, match.end()))
            depth -= 1
            continue
        if token == "{":
            depth += 1
            continue
        depth += 1
        ns_name = match.group(1)
        if ns_name is None or any(entry[1] is None for entry in stack):
            stack.append((depth, None, None, match.start(), match.end(), []))
            continue
        parent_parts = [entry[1] for entry in stack if entry[1] is not None]
        full_name = "::".join([*parent_parts, ns_name]) if parent_parts else ns_name
        stack.append((depth, ns_name, full_name, match.start(), match.end(), []))
    return blocks


def _own_namespace_body(
    cleaned: str, start: int, end: int, child_spans: list[tuple[int, int]]
) -> str:
    own_parts: list[str] = []
    cursor = start
    for child_start, child_end in child_spans:
        if child_start > cursor:
            own_parts.append(cleaned[cursor:child_start])
        cursor = max(cursor, child_end)
    if cursor < end:
        own_parts.append(cleaned[cursor:end])
    return "".join(own_parts)


def directory_namespace_errors(
    root: Path = ROOT,
    paths: list[str] | None = None,
    cleaned_cache: dict[str, str] | None = None,
    raw_cache: dict[str, str] | None = None,
) -> list[str]:
    source_paths = current_source_paths(root) if paths is None else paths
    errors: list[str] = []

    for rel in source_paths:
        if rel in GENERATED_SCAN_SKIP:
            continue
        suffix = Path(rel).suffix
        allowed = expected_directory_namespaces(rel) if suffix in SOURCE_SUFFIXES else ()
        if not allowed:
            continue
        cleaned = _cleaned_if_contains(root, rel, ("namespace",), cleaned_cache, raw_cache)
        if cleaned is None:
            continue
        is_header = suffix in HEADER_SUFFIXES
        expected = " or ".join(allowed)
        for full_name, start, end, child_spans in _extract_namespace_blocks(cleaned):
            if _namespace_matches_owner(full_name, allowed):
                continue
            own_body = _own_namespace_body(cleaned, start, end, child_spans)
            if (child_spans and not own_body.strip()) or (
                is_header and _is_forward_decl_only(own_body)
            ):
                continue
            errors.append(
                f"{rel}: defines symbols in namespace '{full_name}' (expected {expected})"
            )
    return errors


_USING_NAMESPACE = re.compile(r"\busing\s+namespace\b")


def header_using_namespace_errors(
    root: Path = ROOT,
    paths: list[str] | None = None,
    cleaned_cache: dict[str, str] | None = None,
    raw_cache: dict[str, str] | None = None,
) -> list[str]:
    source_paths = current_source_paths(root) if paths is None else paths
    errors: list[str] = []
    for rel in source_paths:
        if Path(rel).suffix not in HEADER_SUFFIXES:
            continue
        cleaned = _cleaned_if_contains(root, rel, ("using",), cleaned_cache, raw_cache)
        if cleaned is None:
            continue
        for match in _USING_NAMESPACE.finditer(cleaned):
            line = cleaned.count("\n", 0, match.start()) + 1
            errors.append(f"{rel}:{line}: 'using namespace' is forbidden in headers")
    return errors


MAX_HEADER_LOC = 800
MAX_SOURCE_LOC = 2000
SIZE_RATCHET_SKIP = {"src/engine/platform/video/shaders/psx_spv.c"}
FILE_SIZE_BASELINE: dict[str, int] = {
    "src/compat/psx/psyq/libgpu.h": 821,
    "src/engine/platform/video/sdl/draw.cpp": 2862,
    "src/engine/platform/video/sdl/motion.cpp": 2092,
    "src/engine/platform/video/sdl/vram.cpp": 3075,
    "src/engine/platform/video/sdl/software_video.cpp": 2858,
}


def file_size_ratchet_errors(
    root: Path = ROOT,
    paths: list[str] | None = None,
    baseline: dict[str, int] | None = None,
    raw_cache: dict[str, str] | None = None,
) -> list[str]:
    source_paths = current_source_paths(root) if paths is None else paths
    allowed = FILE_SIZE_BASELINE if baseline is None else baseline
    errors: list[str] = []
    for rel in sorted(allowed):
        if not (root / rel).is_file():
            errors.append(f"{rel}: stale FILE_SIZE_BASELINE entry (file does not exist)")
            continue
        suffix = Path(rel).suffix
        budget = MAX_HEADER_LOC if suffix in HEADER_SUFFIXES else MAX_SOURCE_LOC
        loc = _raw_source(root, rel, raw_cache).count("\n")
        if loc <= budget:
            errors.append(
                f"{rel}: stale FILE_SIZE_BASELINE entry ({loc} <= {budget}, remove from baseline)"
            )
    for rel in source_paths:
        if rel in SIZE_RATCHET_SKIP:
            continue
        suffix = Path(rel).suffix
        if suffix not in SOURCE_SUFFIXES:
            continue
        budget = MAX_HEADER_LOC if suffix in HEADER_SUFFIXES else MAX_SOURCE_LOC
        limit = allowed.get(rel, budget)
        loc = _raw_source(root, rel, raw_cache).count("\n")
        if loc > limit:
            kind = "header" if suffix in HEADER_SUFFIXES else "source TU"
            errors.append(f"{rel}: {kind} exceeds shrink-only LOC budget ({loc} > {limit})")
    return errors


def structure_errors(root: Path = ROOT) -> list[str]:
    paths = current_source_paths(root)
    raw_cache: dict[str, str] = {}
    cleaned_cache: dict[str, str] = {}
    errors = [
        f"{path}: unassigned source (add it to arch_rules.txt)"
        for path in unassigned_sources(paths)
    ]
    errors.extend(f"{item}: rule path does not exist" for item in missing_rule_globs(root))
    errors.extend(
        namespace_ratchet_errors(root, paths, cleaned_cache=cleaned_cache, raw_cache=raw_cache)
    )
    errors.extend(
        directory_namespace_errors(root, paths, cleaned_cache=cleaned_cache, raw_cache=raw_cache)
    )
    errors.extend(
        generic_prefix_errors(root, paths, cleaned_cache=cleaned_cache, raw_cache=raw_cache)
    )
    errors.extend(
        header_using_namespace_errors(root, paths, cleaned_cache=cleaned_cache, raw_cache=raw_cache)
    )
    errors.extend(file_size_ratchet_errors(root, paths, raw_cache=raw_cache))
    return errors


@cache
def _path_exists(path: str) -> bool:
    return Path(path).exists()


def forbidden(source: str, name: str) -> bool:
    owners = path_layers(source)
    if not name.startswith(('"', "<")):
        if any(
            ns == name or ns.startswith(f"{name}::") for ns in expected_directory_namespaces(source)
        ):
            return False
        return any((owner, name) in DENIED for owner in owners)

    header = re.sub(r"^(\.\.?/)*(src/)?", "", name[1:-1])
    # Decomp headers share Port directory names such as game/ and engine/.
    top = header.partition("/")[0]
    if DECOMP.match(header) or (
        top in ("engine", "game")
        and not _path_exists("src/" + header)
        and header != "game/disc_catalog.h"
    ):
        return "game" not in owners
    if header.startswith("sys/"):
        return not any(owner in ("platform", "psyq") for owner in owners)
    target = (
        header
        if header.startswith("third_party/")
        else next(
            (p for p in ("src/" + header, "src/sdk/" + header) if _path_exists(p)), "src/" + header
        )
    )
    targets = path_layers(target)
    return any(
        (src_layer, dst_layer) in DENIED for src_layer in owners for dst_layer in targets
    ) or any(left.search(source) and right.search(target) for left, right in COMPILED_PATHS)


def current() -> list[str]:
    output = subprocess.check_output(
        [
            "ast-grep",
            "scan",
            "-c",
            HERE / "sgconfig.yml",
            "--globs",
            "!**/psx_spv.c",
            "--json=compact",
            "src",
        ]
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
    flags = {"--structure", "--layers", "--rules", "--all"}
    run_all = "--all" in args
    layers = "--layers" in args
    rules = "--rules" in args
    structure = "--structure" in args or run_all
    if run_all:
        with ThreadPoolExecutor(max_workers=3) as pool:
            f_struct = pool.submit(structure_errors)
            f_mod_api = pool.submit(second_mod_api)
            f_current = pool.submit(current)
            errors = f_struct.result()
            old = f_mod_api.result()
            actual = f_current.result()
        if errors:
            sys.stderr.write("\n".join(errors) + "\n")
            return 1
        if old:
            sys.stderr.write("\n".join(old) + "\n")
            return 1
    else:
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
                    errors.extend(
                        f"{item}: rule path does not exist" for item in missing_rule_globs()
                    )
            if errors:
                sys.stderr.write("\n".join(errors) + "\n")
                return 1
            if not any(arg not in flags for arg in args):
                return 0
        if old := second_mod_api():
            sys.stderr.write("\n".join(old) + "\n")
            return 1
        actual = current()
    positional = [arg for arg in args if arg not in flags]
    baseline = HERE / "baseline.txt"
    baseline_rel = baseline.relative_to(ROOT)
    expected = baseline.read_text().splitlines(keepends=True)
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
