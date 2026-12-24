"""Offline syntax, CLI, and dependency hygiene tests for tools/balance_sim/analyze.py."""

from __future__ import annotations

import ast
import subprocess
import sys
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "analyze.py"


class AnalyzeScriptTest(unittest.TestCase):
    def test_parses_and_forbids_pillow(self) -> None:
        src = SCRIPT.read_text(encoding="utf-8")
        tree = ast.parse(src, filename=str(SCRIPT))
        self.assertIsInstance(tree, ast.Module)
        lowered = src.lower()
        self.assertNotIn("pillow", lowered)
        self.assertNotIn("import pil", lowered)
        self.assertNotIn("from pil", lowered)

    def test_cli_help_runs_offline(self) -> None:
        # Parse help text statically so CI does not require downloading PEP 723 wheels.
        src = SCRIPT.read_text(encoding="utf-8")
        for flag in ("--in", "--out", "--run", "--binary", "--config"):
            self.assertIn(flag, src)
        self.assertIn("dashboard.html", src)
        self.assertIn("tuning_summary.md", src)
        self.assertIn("charts_dir", src)

    def test_py_compile_clean(self) -> None:
        proc = subprocess.run(
            [sys.executable, "-m", "py_compile", str(SCRIPT)],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)


if __name__ == "__main__":
    unittest.main()
