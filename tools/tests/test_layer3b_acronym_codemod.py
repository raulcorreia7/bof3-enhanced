"""Unit tests for tools/layer3b_acronym_codemod.py."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "layer3b_acronym_codemod", ROOT / "tools" / "layer3b_acronym_codemod.py"
)
assert SPEC is not None and SPEC.loader is not None
codemod = importlib.util.module_from_spec(SPEC)
sys.modules["layer3b_acronym_codemod"] = codemod
SPEC.loader.exec_module(codemod)


class Layer3BAcronymCodemodTest(unittest.TestCase):
    def test_all_eighteen_acronyms_normalize_across_positions(self) -> None:
        cases = {
            "Ui": "UI",
            "UiState": "UIState",
            "MainUiPanel": "MainUIPanel",
            "IoError": "IOError",
            "TestPerFrameIo": "TestPerFrameIO",
            "Api": "API",
            "GenericHookRegistryApi": "GenericHookRegistryAPI",
            "AbiVersionMismatch": "ABIVersionMismatch",
            "kGameModuleAbiVersion": "kGameModuleABIVersion",
            "GpuContext": "GPUContext",
            "ActiveGpu": "ActiveGPU",
            "kCpuHz": "kCPUHz",
            "SetCpuFeatures": "SetCPUFeatures",
            "SpuChannel": "SPUChannel",
            "GlobalSpu": "GlobalSPU",
            "HudScene": "HUDScene",
            "DrawHudBox": "DrawHUDBox",
            "JsonStringField": "JSONStringField",
            "ReadJson": "ReadJSON",
            "TomlString": "TOMLString",
            "ParseToml": "ParseTOML",
            "UrlPolicy": "URLPolicy",
            "IsLoopbackHttpUrl": "IsLoopbackHTTPURL",
            "HttpResult": "HTTPResult",
            "kHttpStatusOk": "kHTTPStatusOk",
            "PngFormat": "PNGFormat",
            "kRedPixelPng": "kRedPixelPNG",
            "VramTileMask": "VRAMTileMask",
            "kVramWidth": "kVRAMWidth",
            "CaptureVramAndGpuSnapshot": "CaptureVRAMAndGPUSnapshot",
            "FullVfsPath": "FullVFSPath",
            "MountSessionVfs": "MountSessionVFS",
            "Sha256Hex": "SHA256Hex",
            "kSha256Bytes": "kSHA256Bytes",
            "PathUtf8": "PathUTF8",
            "kUtf8ContinuationMask": "kUTF8ContinuationMask",
            "IdMap": "IDMap",
            "ArenaId": "ArenaID",
            "kMaxSeId": "kMaxSeID",
        }
        for old, expected in cases.items():
            with self.subTest(symbol=old):
                actual, _ = codemod.normalize_identifier(old)
                self.assertEqual(actual, expected)

    def test_english_words_and_snake_case_unchanged(self) -> None:
        unchanged = (
            "Fluid",
            "Valid",
            "Build",
            "Audio",
            "Radio",
            "Studio",
            "Idle",
            "Identity",
            "Idempotent",
            "Idea",
            "Void",
            "Iota",
            "Uint",
            "Spur",
            "ui",
            "vram_bytes",
            "path_utf8",
            "gpu_context",
            "arena_id",
            "http_url",
            "m_spu",
            "g_gpu",
        )
        for sym in unchanged:
            with self.subTest(symbol=sym):
                updated, _, _, _ = codemod.transform_source(f"int {sym} = 0;\n")
                self.assertEqual(updated, f"int {sym} = 0;\n")

    def test_comments_and_literals_untouched(self) -> None:
        src = (
            "// GpuContext PathUtf8 Api\n"
            "/* SpuVoice VramTileMask */\n"
            'const char* msg = "HttpResult JsonStringField";\n'
            'const char* raw = R"(PngFormat UrlPolicy)";\n'
            "GpuContext ctx;\n"
        )
        expected = (
            "// GpuContext PathUtf8 Api\n"
            "/* SpuVoice VramTileMask */\n"
            'const char* msg = "HttpResult JsonStringField";\n'
            'const char* raw = R"(PngFormat UrlPolicy)";\n'
            "GPUContext ctx;\n"
        )
        updated, _, _, _ = codemod.transform_source(src)
        self.assertEqual(updated, expected)

    def test_external_prefixes_and_c_abi_guards(self) -> None:
        src = (
            "WinHttpQueryHeaders();\n"
            "ImGuiWindowFlags flags = 0;\n"
            "VkBuffer buf = nullptr;\n"
            "SDL_Window* win = nullptr;\n"
            "Bof3HookRegistryApi hooks;\n"
            "ModApi mod_api;\n"
        )
        default_out, _, _, skipped = codemod.transform_source(src)
        self.assertEqual(default_out, src)
        self.assertEqual(skipped["Bof3HookRegistryApi"], 1)
        self.assertEqual(skipped["ModApi"], 1)

        abi_out, _, _, skipped_abi = codemod.transform_source(src, include_c_abi=True)
        self.assertIn("Bof3HookRegistryAPI hooks;", abi_out)
        self.assertIn("ModAPI mod_api;", abi_out)
        self.assertIn("WinHttpQueryHeaders();", abi_out)
        self.assertEqual(skipped_abi, {})

    def test_collision_detection_returns_nonzero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src_dir = root / "src"
            src_dir.mkdir()
            (src_dir / "sample.h").write_text(
                "struct OldId {};\nstruct OldID {};\n", encoding="utf-8"
            )
            rc = codemod.main(["--root", str(root), "--audit-collisions"])
            self.assertEqual(rc, 1)

    def test_repo_dry_run_clean_zero_collisions(self) -> None:
        rc = codemod.main(["--root", str(ROOT), "--audit-collisions"])
        self.assertEqual(rc, 0)


if __name__ == "__main__":
    unittest.main()
