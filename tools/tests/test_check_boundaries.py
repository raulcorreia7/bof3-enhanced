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
            "src/base/log/metrics.cpp",
            "src/base/log/metrics.h",
            "src/base/jobs/task_pool.cpp",
            "src/base/jobs/task_pool.h",
            "src/base/log/trace.h",
        ):
            self.assertEqual(check_boundaries.layer(path), "core", path)

    def test_scaling_package_layer_and_namespace(self) -> None:
        self.assertEqual(
            check_boundaries.layer("src/scaling/include/scaling/formulas.h"), "scaling"
        )
        self.assertEqual(check_boundaries.layer("src/scaling/src/formulas.cpp"), "scaling")
        self.assertEqual(
            check_boundaries.expected_directory_namespaces("src/scaling/include/scaling/config.h"),
            ("scaling",),
        )

    def test_longest_prefix_prevents_parent_layer_shadowing(self) -> None:
        layers = [
            ("engine", "src/engine/"),
            ("settings", "src/engine/settings/"),
            ("frontend", "src/platform/"),
            ("platform_api", "src/platform/api/"),
        ]
        self.assertEqual(
            check_boundaries.layer("src/engine/settings/options.h", layers), "settings"
        )
        self.assertEqual(check_boundaries.layer("src/engine/worker.h", layers), "engine")
        self.assertEqual(
            check_boundaries.layer("src/platform/api/video_types.h", layers), "platform_api"
        )

    def test_unassigned_sources_reports_only_sources_without_layer(self) -> None:
        paths = [
            "src/base/log/metrics.cpp",
            "src/base/log/trace.h",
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

    def test_namespace_ratchet_allows_canonical_and_detail_and_anon(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "src/a.h"
            src.parent.mkdir(parents=True)
            src.write_text(
                "\n".join(
                    [
                        "namespace core {}",
                        "namespace core::detail {}",
                        "namespace platform::gfx {}",
                        "namespace platform::gfx::detail {}",
                        "namespace platform::audio {}",
                        "namespace platform::input {}",
                        "namespace platform::net {}",
                        "namespace platform::media {}",
                        "namespace psx {}",
                        "namespace runtime {}",
                        "namespace scaling {}",
                        "namespace ui {}",
                        "namespace modding {}",
                        "namespace bof3 {}",
                        "namespace { int s_x = 0; }",
                    ]
                ),
                encoding="utf-8",
            )
            self.assertEqual(
                check_boundaries.namespace_ratchet_errors(root, ["src/a.h"], limits={}),
                [],
            )

    def test_namespace_ratchet_handles_cpp14_digit_separators(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "src/a.cpp"
            src.parent.mkdir(parents=True)
            src.write_text(
                "namespace core { constexpr int kNs = 1'500'000; }\nnamespace bogus { int x; }\n",
                encoding="utf-8",
            )
            errors = check_boundaries.namespace_ratchet_errors(root, ["src/a.cpp"], limits={})
            self.assertEqual(len(errors), 1)
            self.assertIn("bogus", errors[0])

    def test_namespace_ratchet_rejects_new_and_grown_and_retired_namespaces(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "src/a.h"
            src.parent.mkdir(parents=True)
            src.write_text(
                "\n".join(
                    [
                        "namespace foo {}",
                        "namespace engine {}",
                        "namespace engine {}",
                        "namespace sim {}",
                        "namespace core { namespace bad_detail {} }",
                    ]
                ),
                encoding="utf-8",
            )
            errors = check_boundaries.namespace_ratchet_errors(
                root, ["src/a.h"], limits={"engine": 1}
            )
            joined = "\n".join(errors)
            self.assertIn("foo", joined)
            self.assertIn("grew: 2 > 1", joined)
            self.assertIn("sim", joined)
            self.assertIn("core::bad_detail", joined)

    def test_generic_prefix_guard_rejects_declarations_and_ignores_non_decls(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel, body in (
                (
                    "src/engine/ok.h",
                    "\n".join(
                        [
                            "// Bof3Enhanced comment",
                            'const char* kName = "BOF3_TEST";',
                            "#define ENHANCED_PK4 1",
                            "enum class LookPreset { Enhanced = 1 };",
                        ]
                    ),
                ),
                ("src/base/bad.h", "struct Bof3State {};\nclass EnhancedHost {};\n"),
                ("src/runtime/bad.cpp", "enum class BOF3_Mode {};\nvoid EnhancedInit() {}\n"),
                ("src/ui/bad.h", "namespace Bof3Util {}\n"),
            ):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(body, encoding="utf-8")

            paths = [
                "src/engine/ok.h",
                "src/base/bad.h",
                "src/runtime/bad.cpp",
                "src/ui/bad.h",
            ]
            errors = check_boundaries.generic_prefix_errors(root, paths, baseline={})
            joined = "\n".join(errors)
            self.assertNotIn("src/engine/ok.h", joined)
            self.assertIn("src/base/bad.h", joined)
            self.assertIn("src/runtime/bad.cpp", joined)
            self.assertIn("src/ui/bad.h", joined)
            self.assertEqual(
                check_boundaries.generic_prefix_errors(
                    root,
                    ["src/base/bad.h"],
                    baseline={"src/base/bad.h": 2},
                ),
                [],
            )

    def test_directory_namespace_enforces_owner_and_ignores_header_fwd_decls(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cases = {
                "src/base/ok.h": (
                    "namespace runtime { class Machine; struct Game; }\n"
                    "namespace core { struct BuildInfo {}; }\n"
                    "namespace core::detail { int Helper(); }\n"
                    "namespace core::cache::detail { int Slot(); }\n"
                ),
                "src/base/memory/cache_pool.h": "namespace core::cache { struct CachePool {}; }\n",
                "src/engine/data/loaders.h": "namespace runtime::data { bool Load(); }\n",
                "src/engine/data/bad.h": "namespace runtime { bool Unscoped(); }\n",
                "src/platform/video/ok.cpp": (
                    "namespace platform::gfx { void Draw() {} }\n"
                    "namespace platform::gfx::detail { int s_x = 0; }\n"
                    "namespace platform { namespace gfx { void Nested() {} } }\n"
                ),
                "src/runtime/bad.h": (
                    "namespace core { class Arena; }\nnamespace core { using runtime::Foo; }\n"
                ),
                "src/base/bad.cpp": "namespace runtime { void Wrong() {} }\n",
                "src/platform/video/bad.cpp": "namespace platform { void Unscoped() {} }\n",
                "src/ui/screens/bad.h": "namespace runtime { struct OverlayState {}; }\n",
                "src/features/mods/ok.h": "namespace modding { struct HostInfo {}; }\n",
            }
            for rel, body in cases.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(body, encoding="utf-8")

            errors = check_boundaries.directory_namespace_errors(root, sorted(cases.keys()))
            joined = "\n".join(errors)
            self.assertNotIn("src/base/ok.h", joined)
            self.assertNotIn("src/base/memory/cache_pool.h", joined)
            self.assertNotIn("src/engine/data/loaders.h", joined)
            self.assertNotIn("src/platform/video/ok.cpp", joined)
            self.assertNotIn("src/features/mods/ok.h", joined)
            self.assertIn("src/runtime/bad.h", joined)
            self.assertIn("src/base/bad.cpp", joined)
            self.assertIn("src/engine/data/bad.h", joined)
            self.assertIn("src/platform/video/bad.cpp", joined)
            self.assertIn("src/ui/screens/bad.h", joined)

    def test_header_using_namespace_guard_rejects_headers_only(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cases = {
                "src/base/ok.h": (
                    "// using namespace std;\n"
                    'const char* kMsg = "using namespace foo;";\n'
                    "namespace core { using std::uint32_t; }\n"
                ),
                "src/base/ok.cpp": "using namespace core;\n",
                "src/base/bad.h": "namespace core { void f() { using namespace detail; } }\n",
                "src/base/bad.hpp": "using namespace std;\n",
            }
            for rel, body in cases.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(body, encoding="utf-8")

            errors = check_boundaries.header_using_namespace_errors(root, sorted(cases.keys()))
            joined = "\n".join(errors)
            self.assertNotIn("src/base/ok.h", joined)
            self.assertNotIn("src/base/ok.cpp", joined)
            self.assertIn("src/base/bad.h:1:", joined)
            self.assertIn("src/base/bad.hpp:1:", joined)

    def test_file_size_ratchet_catches_new_oversized_and_allows_shrinking(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cases = {
                "src/base/ok.h": "int x;\n" * 10,
                "src/base/new_big.h": "int x;\n" * (check_boundaries.MAX_HEADER_LOC + 1),
                "src/base/new_big.cpp": "int x;\n" * (check_boundaries.MAX_SOURCE_LOC + 1),
                "src/base/legacy.cpp": "int x;\n" * 2100,
                "src/base/legacy_grew.cpp": "int x;\n" * 2105,
            }
            for rel, body in cases.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(body, encoding="utf-8")

            baseline = {
                "src/base/legacy.cpp": 2200,
                "src/base/legacy_grew.cpp": 2100,
            }
            errors = check_boundaries.file_size_ratchet_errors(
                root, sorted(cases.keys()), baseline=baseline
            )
            joined = "\n".join(errors)
            self.assertNotIn("src/base/ok.h", joined)
            self.assertNotIn("src/base/legacy.cpp", joined)
            self.assertIn("src/base/new_big.h", joined)
            self.assertIn("src/base/new_big.cpp", joined)
            self.assertIn("src/base/legacy_grew.cpp", joined)

    def test_file_size_ratchet_rejects_stale_missing_and_under_budget_baseline(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            small_cpp = root / "src/base/small.cpp"
            small_cpp.parent.mkdir(parents=True, exist_ok=True)
            small_cpp.write_text("int x;\n" * 50, encoding="utf-8")
            baseline = {
                "src/base/missing.cpp": 2500,
                "src/base/small.cpp": 2100,
            }
            errors = check_boundaries.file_size_ratchet_errors(
                root, ["src/base/small.cpp"], baseline=baseline
            )
            joined = "\n".join(errors)
            self.assertIn("src/base/missing.cpp", joined)
            self.assertIn("does not exist", joined)
            self.assertIn("src/base/small.cpp", joined)
            self.assertIn("remove from baseline", joined)

    def test_path_layers_resolves_coarse_and_fine_and_preserves_raii_platform(self) -> None:
        self.assertEqual(check_boundaries.path_layers("src/base/memory/raii.h"), ("platform",))
        self.assertEqual(check_boundaries.layer("src/base/memory/raii.h"), "platform")
        self.assertEqual(
            check_boundaries.path_layers("src/platform/api/video_types.h"),
            ("frontend", "platform_api"),
        )
        self.assertEqual(
            check_boundaries.path_layers("src/platform/window/host.cpp"),
            ("frontend", "video_sdl"),
        )
        self.assertEqual(
            check_boundaries.path_layers("src/engine/settings/options.h"),
            ("engine", "settings"),
        )
        self.assertEqual(
            check_boundaries.path_layers("src/ui/toolkit/localization.h"),
            ("engine", "ui_toolkit"),
        )

    def test_forbidden_enforces_both_coarse_and_fine_deny_rules_against_arch_rules(self) -> None:
        # Coarse deny rules still fire even when files also belong to fine 8-module layers.
        self.assertTrue(
            check_boundaries.forbidden(
                "src/platform/window/host.cpp", '"engine/settings/options.h"'
            )
        )
        self.assertTrue(
            check_boundaries.forbidden("src/base/log/metrics.cpp", '"platform/api/video_types.h"')
        )
        self.assertTrue(check_boundaries.forbidden("src/engine/worker.cpp", '"game/port.h"'))
        # Fine 8-module deny rules actively fire against real arch_rules.txt.
        self.assertTrue(
            check_boundaries.forbidden("src/platform/api/video_types.h", '"base/os/os.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/platform/api/video_types.h", '"base/log/metrics.h"')
        )
        self.assertFalse(check_boundaries.forbidden("src/platform/api/video_types.h", "platform"))
        self.assertTrue(
            check_boundaries.forbidden("src/platform/api/video_types.h", '"platform/window/host.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden(
                "src/platform/window/host_os.cpp", '"platform/video/video.h"'
            )
        )
        self.assertTrue(
            check_boundaries.forbidden(
                "src/engine/settings/options.h", '"platform/video/hdr_color.h"'
            )
        )
        self.assertTrue(
            check_boundaries.forbidden("src/engine/settings/options.h", '"platform/window/host.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/engine/settings/options.h", '"engine/worker.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/ui/toolkit/canvas.h", '"platform/video/video.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/ui/toolkit/canvas.h", '"features/registry.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/features/registry.cpp", '"ui/screens/menu.h"')
        )
        self.assertTrue(
            check_boundaries.forbidden("src/ui/screens/menu.cpp", '"app/enhanced/session.h"')
        )
        # Allowed edges stay permitted (including core -> platform via raii.h).
        self.assertFalse(
            check_boundaries.forbidden("src/base/log/metrics.cpp", '"base/memory/raii.h"')
        )
        self.assertFalse(
            check_boundaries.forbidden("src/ui/screens/menu.cpp", '"ui/toolkit/localization.h"')
        )

    def test_repository_namespaces_and_prefixes_meet_baseline(self) -> None:
        paths = check_boundaries.current_source_paths(REPO_ROOT)
        self.assertEqual(check_boundaries.namespace_ratchet_errors(REPO_ROOT, paths), [])
        self.assertEqual(check_boundaries.generic_prefix_errors(REPO_ROOT, paths), [])
        self.assertEqual(check_boundaries.header_using_namespace_errors(REPO_ROOT, paths), [])
        self.assertEqual(check_boundaries.file_size_ratchet_errors(REPO_ROOT, paths), [])


if __name__ == "__main__":
    unittest.main()
