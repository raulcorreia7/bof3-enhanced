"""Shift-left guard asserting unified schema = 1 / api = 1 across bof3-enhanced."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent

SCAN_TARGETS = (
    "AGENTS.md",
    "README.md",
    "llms.txt",
    "docs",
    "sdk",
    "src",
    "tools",
    "web",
    "tests",
)

TEXT_EXTENSIONS = {
    ".c",
    ".cc",
    ".cpp",
    ".h",
    ".hpp",
    ".md",
    ".txt",
    ".toml",
    ".py",
    ".luau",
    ".js",
    ".html",
    ".css",
    ".yml",
    ".yaml",
    ".sh",
}

SKIP_RELATIVE = {
    "tools/tests/test_single_schema.py",
    "tools/tests/test_check_boundaries.py",
}

FORBIDDEN_PATTERNS = (
    re.compile(r"\bschema_version\s*=\s*[2-9]\b"),
    re.compile(r"\bschema\s*=\s*[2-9]\b"),
    re.compile(r"\bSCHEMA\s*=\s*[2-9]\b"),
    re.compile(r"\bapi_version\s*=\s*[2-9]\b"),
    re.compile(r"\bapi\s*=\s*[2-9]\b"),
    re.compile(r"\bPack\s+v2\b", re.IGNORECASE),
    re.compile(r"\bmod\s+api\s+v2\b", re.IGNORECASE),
    re.compile(r"\bapi\s+v2\b", re.IGNORECASE),
    re.compile(r"\bschema\s+v2\b", re.IGNORECASE),
)

ALLOWED_LINE_MARKERS = (
    "CHECK(!",
    "CHECK_FALSE(",
    "bad_ver",
    "section_bad",
    "future_entry",
    'replace("api = 1"',
    "assertIn",
    "assertRaises",
    "Reject ",
    "bad.write_text",
    "openbof_ffi",
)


def _is_allowed_negative_fixture(rel_path: str, line: str, prev_line: str) -> bool:
    if any(marker in line for marker in ALLOWED_LINE_MARKERS):
        return True
    if any(marker in prev_line for marker in ("CHECK(!", "CHECK_FALSE(")):
        return True
    if rel_path == "tests/features/mod_profile_test.cpp" and '"schema_version = 2' in line:
        return True
    if rel_path == "tests/runtime/engine_test_settings.cpp" and '"schema_version = 2' in line:
        return True
    return rel_path == "tests/runtime/save_cli_test.cpp" and ".schema_version =" in line


def scan_text(rel_path: str, text: str) -> list[str]:
    """Return human-readable violations for non-1 schema or mod API declarations."""
    if rel_path in SKIP_RELATIVE:
        return []
    violations: list[str] = []
    lines = text.splitlines()
    for idx, line in enumerate(lines):
        prev_line = lines[idx - 1] if idx > 0 else ""
        if _is_allowed_negative_fixture(rel_path, line, prev_line):
            continue
        for pattern in FORBIDDEN_PATTERNS:
            if pattern.search(line):
                violations.append(f"{rel_path}:{idx + 1}: {line.strip()}")
                break
    return violations


def scan_repo(root: Path) -> list[str]:
    violations: list[str] = []
    for target in SCAN_TARGETS:
        path = root / target
        if not path.exists():
            continue
        files = [path] if path.is_file() else sorted(path.rglob("*"))
        for entry in files:
            if not entry.is_file():
                continue
            rel = entry.relative_to(root).as_posix()
            if rel.startswith("third_party/") or rel in SKIP_RELATIVE:
                continue
            if entry.suffix.lower() not in TEXT_EXTENSIONS:
                continue
            text = entry.read_text(encoding="utf-8", errors="ignore")
            violations.extend(scan_text(rel, text))
    return violations


class SingleSchemaGuardTest(unittest.TestCase):
    def test_rejects_synthetic_non_one_declarations(self) -> None:
        samples = (
            "schema_version = 2",
            "api = 2",
            "Pack v2 manifest",
            "SCHEMA = 2",
            "mod api v2",
        )
        for sample in samples:
            self.assertTrue(
                scan_text("docs/example.md", sample),
                f"Expected violation for: {sample}",
            )
        self.assertEqual(
            scan_text("docs/example.md", "schema = 1\napi = 1\nopenbof_ffi ABI v2\n"),
            [],
        )
        self.assertEqual(
            scan_text("tests/example_test.cpp", 'CHECK_FALSE(Parse("schema = 2"));\n'),
            [],
        )

    def test_repo_has_no_non_one_schema_or_mod_api_drift(self) -> None:
        violations = scan_repo(REPO_ROOT)
        self.assertEqual(
            violations,
            [],
            "Found non-1 schema/mod-API declarations:\n" + "\n".join(violations),
        )


if __name__ == "__main__":
    unittest.main()
