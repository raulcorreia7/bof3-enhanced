"""Boundary structure checks: layer coverage and rule glob existence."""

from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "tools/ast-grep/check_boundaries.py"
SPEC = importlib.util.spec_from_file_location("check_boundaries", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
check_boundaries = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_boundaries)


class BoundaryStructureTests(unittest.TestCase):
    def test_base_metrics_trace_and_task_pool_are_core(self) -> None:
        for path in (
            "src/base/metrics.cpp",
            "src/base/metrics.h",
            "src/base/task_pool.cpp",
            "src/base/task_pool.h",
            "src/base/trace.h",
        ):
            self.assertEqual(check_boundaries.layer(path), "core", path)

    def test_unassigned_sources_reports_only_sources_without_layer(self) -> None:
        paths = [
            "src/base/metrics.cpp",
            "src/base/trace.h",
            "src/unknown/feature.cpp",
            "src/unknown/readme.md",
        ]
        self.assertEqual(
            check_boundaries.unassigned_sources(paths),
            ["src/unknown/feature.cpp"],
        )

    def test_missing_rule_glob_directory_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            rules = root / "tools/ast-grep/rules"
            rules.mkdir(parents=True)
            (root / "src/existing").mkdir(parents=True)
            (rules / "probe.yml").write_text(
                'id: probe\nfiles:\n  - "src/existing/**"\nignores:\n  - "src/missing/**"\n',
                encoding="utf-8",
            )
            missing = check_boundaries.missing_rule_globs(root)
            self.assertEqual(len(missing), 1)
            self.assertIn("src/missing/**", missing[0])

    def test_repository_structure_is_complete(self) -> None:
        self.assertEqual(
            check_boundaries.unassigned_sources(check_boundaries.current_source_paths(REPO_ROOT)),
            [],
        )
        self.assertEqual(check_boundaries.missing_rule_globs(REPO_ROOT), [])

    def test_rejects_versioned_mod_api_tokens(self) -> None:
        for bad in (
            "modding::v1::Vm",
            "modding::v2::Runtime",
            "mod_api_v1.h",
            "mod_api_v2.h",
            "ModApiV1",
        ):
            self.assertIsNotNone(check_boundaries.MOD_API_OLD.search(bad), bad)
        self.assertIsNone(check_boundaries.MOD_API_OLD.search("modding::Vm"))
        self.assertIsNone(check_boundaries.MOD_API_OLD.search("mod_api.h"))


if __name__ == "__main__":
    unittest.main()
