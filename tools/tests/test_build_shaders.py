from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

_SPEC = importlib.util.spec_from_file_location(
    "build_shaders", Path(__file__).resolve().parents[1] / "build_shaders.py"
)
assert _SPEC is not None and _SPEC.loader is not None
build_shaders = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(build_shaders)
sys.modules.setdefault("build_shaders", build_shaders)


class BuildShadersTests(unittest.TestCase):
    def test_resolve_spirv_opt_respects_disable_and_explicit(self) -> None:
        self.assertIsNone(build_shaders.resolve_spirv_opt("/custom/spirv-opt", True))
        self.assertEqual(
            build_shaders.resolve_spirv_opt("/custom/spirv-opt", False),
            "/custom/spirv-opt",
        )
        self.assertIsNone(build_shaders.resolve_spirv_opt(None, False))

    def test_compile_one_uses_o3_spirv_opt_and_val(self) -> None:
        calls: list[list[str]] = []

        def fake_run(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
            calls.append(cmd)
            out_idx = cmd.index("-o") + 1 if "-o" in cmd else -1
            if out_idx > 0:
                Path(cmd[out_idx]).write_bytes(b"OPT" if cmd[0] == "spirv-opt" else b"RAW")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch("build_shaders.subprocess.run", side_effect=fake_run),
        ):
            tmp_dir = Path(tmp)
            src = tmp_dir / "sample.frag.slang"
            src.write_text("", encoding="utf-8")
            out = tmp_dir / "sample.spv"
            data = build_shaders.compile_one("slangc", "spirv-opt", "spirv-val", src, (), out)

        self.assertEqual(data, b"OPT")
        self.assertEqual(len(calls), 3)
        self.assertIn("-O3", calls[0])
        self.assertEqual(
            calls[1][:6],
            [
                "spirv-opt",
                "-O",
                "--target-env=vulkan1.1",
                "--preserve-bindings",
                "--strip-debug",
                "--compact-ids",
            ],
        )
        self.assertEqual(calls[2][:3], ["spirv-val", "--target-env", "vulkan1.1"])

    def test_compile_one_respects_explicit_opt_override_and_skips_absent_spirv_opt(self) -> None:
        calls: list[list[str]] = []

        def fake_run(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
            calls.append(cmd)
            if "-o" in cmd:
                Path(cmd[cmd.index("-o") + 1]).write_bytes(b"RAW")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch("build_shaders.subprocess.run", side_effect=fake_run),
        ):
            tmp_dir = Path(tmp)
            src = tmp_dir / "light_composite.frag.slang"
            src.write_text("", encoding="utf-8")
            out = tmp_dir / "lc.spv"
            data = build_shaders.compile_one("slangc", None, "spirv-val", src, ("-O1",), out)

        self.assertEqual(data, b"RAW")
        self.assertEqual(len(calls), 2)
        self.assertNotIn("-O3", calls[0])
        self.assertIn("-separate-debug-info", calls[0])
        self.assertIn("-O1", calls[0])
        self.assertEqual(calls[1][:3], ["spirv-val", "--target-env", "vulkan1.1"])


if __name__ == "__main__":
    unittest.main()
