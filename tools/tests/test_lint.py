"""Changed-file clang-tidy selection must fail closed to the full tree."""

import importlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
lint = importlib.import_module("lint")


class LintSelectionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
        self.build = self.root / "build"
        self.build.mkdir()
        for path in ("src/a.cpp", "src/b.cc", "src/new.cpp", "tests/test.cxx"):
            source = self.root / path
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text("// source\n")
        commands = [
            {"directory": str(self.root), "file": path, "command": "c++"}
            for path in ("src/a.cpp", "src/b.cc", "src/new.cpp", "tests/test.cxx")
        ]
        (self.build / "compile_commands.json").write_text(json.dumps(commands))
        self.root_patch = patch.object(lint, "ROOT", self.root)
        self.root_patch.start()

    def tearDown(self):
        self.root_patch.stop()
        self.temp.cleanup()

    def test_selects_only_changed_compiled_translation_units(self):
        sources, filtered = lint.select_sources(self.build, ["src/a.cpp", "tests/test.cxx"])
        self.assertTrue(filtered)
        self.assertEqual(
            sources,
            sorted((str(self.root / "src/a.cpp"), str(self.root / "tests/test.cxx"))),
        )

    def test_indirect_or_ambiguous_changes_run_full_lint(self):
        all_sources, _ = lint.select_sources(self.build)
        for changed in (
            ["CMakeLists.txt"],
            ["cmake/Options.cmake"],
            [".clang-tidy"],
            ["tests/.clang-tidy"],
            ["tools/lint.py"],
            ["src/deleted.h"],
            [],
            [""],
        ):
            with self.subTest(changed=changed):
                sources, filtered = lint.select_sources(self.build, changed)
                self.assertFalse(filtered)
                self.assertEqual(sources, all_sources)

    def test_changed_header_selects_only_dependent_translation_units(self):
        (self.root / "src/inner.h").write_text("#pragma once\ninline int kInner = 1;\n")
        (self.root / "src/outer.h").write_text('#pragma once\n#include "inner.h"\n')
        (self.root / "src/a.cpp").write_text('#include "outer.h"\n')
        (self.root / "src/new.cpp").write_text('#include "inner.h"\n')
        sources, filtered = lint.select_sources(self.build, ["src/inner.h"])
        self.assertTrue(filtered)
        self.assertEqual(
            sources,
            sorted((str(self.root / "src/a.cpp"), str(self.root / "src/new.cpp"))),
        )

    def test_non_cpp_changes_select_zero_sources(self):
        sources, filtered = lint.select_sources(
            self.build, [".github/workflows/check.yml", "docs/ci.md"]
        )
        self.assertTrue(filtered)
        self.assertEqual(sources, [])
        with patch.object(lint, "clang_tidy") as resolve:
            self.assertEqual(
                lint.run_lint(
                    self.build, jobs=1, changed=[".github/workflows/check.yml", "docs/ci.md"]
                ),
                0,
            )
            resolve.assert_not_called()

    def test_changed_translation_unit_missing_from_database_runs_full_lint(self):
        (self.root / "src/unlisted.cpp").write_text("// unlisted source\n")
        sources, filtered = lint.select_sources(self.build, ["src/unlisted.cpp"])
        self.assertFalse(filtered)
        self.assertEqual(sources, lint.source_files(self.build))

    @patch.object(lint, "clang_tidy", return_value="/tools/clang-tidy")
    def test_selected_source_invokes_clang_tidy(self, resolve):
        with patch.object(
            lint.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
        ) as run:
            self.assertEqual(lint.run_lint(self.build, jobs=1, changed=["src/a.cpp"]), 0)
        resolve.assert_called_once_with()
        command = run.call_args.args[0]
        self.assertEqual(command[0], "/tools/clang-tidy")
        self.assertIn(str(self.root / "build"), command)
        self.assertEqual(command[-1], str(self.root / "src/a.cpp"))

    def test_full_lint_bounds_workers_and_resolves_once(self):
        for jobs, env, workers in (
            (None, {}, lint.MAX_JOBS),
            (32, {}, lint.MAX_JOBS),
            (1, {}, 1),
            (None, {"JOBS": "1"}, 1),
            (32, {"HEAVY_JOBS": "1", "JOBS": "32"}, 1),
        ):
            with (
                self.subTest(jobs=jobs, env=env),
                patch.dict(os.environ, env, clear=True),
                patch.object(lint, "ThreadPoolExecutor") as pool,
                patch.object(lint.shutil, "which", return_value="/tools/tidy") as which,
                patch.object(lint.subprocess, "run") as run,
            ):
                pool.return_value.__enter__.return_value.map.side_effect = map
                run.return_value = subprocess.CompletedProcess([], 0, stdout="", stderr="")
                self.assertEqual(lint.run_lint(self.build, jobs), 0)
                pool.assert_called_once_with(workers)
                which.assert_called_once_with("clang-tidy")
                self.assertEqual(run.call_count, 4)
                for call in run.call_args_list:
                    self.assertEqual(call.args[0][0], "/tools/tidy")

    def test_cli_imports_adjacent_change_helper(self):
        repo = self.root / "git-repo"
        repo.mkdir()

        def git(*args):
            return subprocess.run(
                ["git", *args], cwd=repo, capture_output=True, text=True, check=True
            ).stdout.strip()

        git("init", "-b", "main")
        git("config", "user.name", "Lint test")
        git("config", "user.email", "lint@example.invalid")
        (repo / "base.txt").write_text("base\n")
        git("add", "base.txt")
        git("commit", "-m", "base")
        git("switch", "-c", "feature")
        (repo / "src").mkdir()
        (repo / "src/change.cpp").write_text("// change\n")
        git("add", "src/change.cpp")
        git("commit", "-m", "change")
        git("switch", "main")
        git("merge", "--no-ff", "feature", "-m", "synthetic PR merge")

        empty_build = self.root / "empty-build"
        empty_build.mkdir()
        (empty_build / "compile_commands.json").write_text("[]")
        script = Path(lint.__file__).resolve()
        result = subprocess.run(
            [sys.executable, str(script), "--build", str(empty_build), "--changed"],
            cwd=repo,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("no C++ sources", result.stderr)
        self.assertNotIn("cannot classify changed paths", result.stderr)

    def test_changed_mode_rejects_non_merge_head(self):
        repo = self.root / "single-commit-repo"
        repo.mkdir()
        subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
        subprocess.run(
            [
                "git",
                "-c",
                "user.name=Lint test",
                "-c",
                "user.email=lint@example.invalid",
                "commit",
                "--allow-empty",
                "-m",
                "base",
            ],
            cwd=repo,
            check=True,
            capture_output=True,
        )
        current = Path.cwd()
        try:
            os.chdir(repo)
            self.assertIsNone(lint.changed_paths())
        finally:
            os.chdir(current)

    def test_shards_partition_sources_and_allow_empty_shard(self):
        self.assertEqual(lint.parse_shard("2/4"), (2, 4))
        for bad in ("0/4", "5/4", "1/0", "1", "a/b"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                lint.parse_shard(bad)

        seen: list[str] = []
        with (
            patch.object(lint, "clang_tidy", return_value="/tools/tidy"),
            patch.object(
                lint.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
            ) as run,
        ):
            for idx in (1, 2, 3):
                self.assertEqual(lint.run_lint(self.build, jobs=1, shard=(idx, 3)), 0)
            seen = [call.args[0][-1] for call in run.call_args_list]
        self.assertEqual(sorted(seen), lint.source_files(self.build))

        empty_shard = 1 if lint.shard_for_source(self.root / "src/a.cpp", 2) == 2 else 2
        with patch.object(lint, "clang_tidy") as resolve:
            self.assertEqual(
                lint.run_lint(self.build, jobs=1, changed=["src/a.cpp"], shard=(empty_shard, 2)),
                0,
            )
            resolve.assert_not_called()

        # Adding an unrelated file must not change shard assignment for existing files.
        before = {s: lint.shard_for_source(Path(s), 4) for s in lint.source_files(self.build)}
        (self.root / "src/extra.cpp").write_text("// extra\n")
        after = {s: lint.shard_for_source(Path(s), 4) for s in before}
        self.assertEqual(before, after)

    @patch.object(lint, "clang_tidy", return_value="/tools/clang-tidy")
    def test_analyzer_mode_runs_only_on_src_with_analyzer_checks(self, _resolve):
        with patch.object(
            lint.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
        ) as run:
            self.assertEqual(lint.run_lint(self.build, jobs=1, analyzer=True), 0)
        targets = [call.args[0][-1] for call in run.call_args_list]
        self.assertEqual(
            sorted(targets),
            sorted(str(self.root / p) for p in ("src/a.cpp", "src/b.cc", "src/new.cpp")),
        )
        for call in run.call_args_list:
            self.assertIn(f"--checks={lint.ANALYZER_CHECKS}", call.args[0])

    def test_cpp_compile_database_filters_out_c_and_cmake_generated_units(self):
        commands = json.loads((self.build / "compile_commands.json").read_text())
        commands.extend(
            [
                {"directory": str(self.root), "file": "src/generated.c", "command": "cc"},
                {
                    "directory": str(self.build),
                    "file": "src/engine/CMakeFiles/bof3_engine.dir/cmake_pch.hxx.cxx",
                    "command": "c++",
                },
                {
                    "directory": str(self.build),
                    "file": "src/engine/bof3_engine_verify_interface_header_sets/asset_cache.h.cxx",
                    "command": "c++",
                },
            ]
        )
        (self.build / "compile_commands.json").write_text(json.dumps(commands))
        self.assertEqual(len(lint.source_files(self.build)), 4)
        with lint.cpp_compile_database(self.build) as db_dir:
            self.assertNotEqual(db_dir, self.build)
            filtered = json.loads((db_dir / "compile_commands.json").read_text())
            self.assertEqual(len(filtered), 4)
            self.assertTrue(all(not e["file"].endswith(".c") for e in filtered))
            self.assertTrue(all("CMakeFiles" not in e["file"] for e in filtered))
        self.assertFalse(db_dir.exists())

    @patch.object(lint, "clang_tidy", return_value="/tools/clang-tidy")
    def test_incremental_cache_skips_clean_files_and_invalidates_on_header_change(
        self, _resolve
    ) -> None:
        header = self.root / "src/shared.h"
        header.write_text("#pragma once\ninline int kVal = 1;\n")
        (self.root / "src/a.cpp").write_text('#include "shared.h"\n')
        with patch.object(
            lint.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
        ) as run:
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 4)
            run.reset_mock()
            # Unchanged files hit the cache with zero clang-tidy invocations.
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 0)
            # Editing an included header invalidates only the TU that includes it.
            header.write_text("#pragma once\ninline int kVal = 2;\n")
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 1)
            self.assertEqual(run.call_args.args[0][-1], str(self.root / "src/a.cpp"))

    def test_cache_is_portable_across_executable_paths(self) -> None:
        with (
            patch.dict(os.environ, {"CLANG_TIDY_VERSION": "20.1.0"}, clear=False),
            patch.object(lint, "clang_tidy", return_value="/tmp/uv-a/clang-tidy"),
            patch.object(
                lint.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
            ) as run,
        ):
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 4)

        with (
            patch.dict(os.environ, {"CLANG_TIDY_VERSION": "20.1.0"}, clear=False),
            patch.object(lint, "clang_tidy", return_value="/tmp/uv-b/clang-tidy"),
            patch.object(
                lint.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
            ) as run,
        ):
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 0)

        with (
            patch.dict(os.environ, {"CLANG_TIDY_VERSION": "21.0.0"}, clear=False),
            patch.object(lint, "clang_tidy", return_value="/tmp/uv-b/clang-tidy"),
            patch.object(
                lint.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
            ) as run,
        ):
            self.assertEqual(lint.run_lint(self.build, jobs=1, use_cache=True), 0)
            self.assertEqual(run.call_count, 4)


if __name__ == "__main__":
    unittest.main()
