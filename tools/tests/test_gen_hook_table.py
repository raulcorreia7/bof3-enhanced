"""Hook descriptor generation from the decomp hook table."""

import sys
import tempfile
import tomllib
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import gen_hook_table  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DECOMP_TABLE = ROOT / "third_party/bof3-decomp/config/hooks.toml"


def row(**fields: object) -> dict:
    return {
        "id": 1,
        "name": "X",
        "kind": "value",
        "api": "battle.x",
        "tier": "stable",
        "since": 1,
    } | fields


class GenHookTableTest(unittest.TestCase):
    def test_rows_without_api_or_internal_are_skipped(self) -> None:
        rows = [
            {"id": 3, "name": "T", "kind": "event"},
            {
                "id": 20,
                "name": "STATS",
                "kind": "event",
                "tier": "internal",
                "internal_reason": "host_only",
            },
            {
                "name": "HOOK_FRAME_BOUNDARY",
                "kind": "named",
                "header": "hooks/runtime.h",
                "tier": "internal",
                "internal_reason": "host_only",
            },
        ]
        self.assertEqual(gen_hook_table.descriptors(rows), [])
        self.assertEqual(gen_hook_table.funcs(rows), [])
        self.assertEqual(gen_hook_table.fixes(rows), [])
        self.assertEqual(gen_hook_table.features(rows), [])

    def test_rejects_contract_violations(self) -> None:
        for bad in (
            row(args=[{"name": "a", "type": "pointer"}]),
            row(kind="named"),
            row(tier="internal"),
            row(tier="internal", internal_reason="bogus"),
            row(since=None),
            row(cancel=True),
            row(kind="event", range=[0, 1]),
            row(args=[{"name": f"a{i}", "type": "int"} for i in range(9)]),
            row(range_max_arg="a"),
            row(range=[0, 9], range_max_arg="missing", args=[{"name": "a", "type": "int"}]),
        ):
            with self.subTest(bad=bad), self.assertRaises(gen_hook_table.TableError):
                gen_hook_table.descriptors([bad])

    def test_index_maps_ids_to_positions(self) -> None:
        text = gen_hook_table.render(
            gen_hook_table.descriptors([row(id=5), row(id=2, name="Y", api="battle.y")])
        )
        self.assertIn("std::array<std::int16_t, 6> kModHookIndex{{-1, -1, 0, -1, -1, 1}};", text)

    def test_emits_func_fix_and_feature_descriptors_without_id_collision(self) -> None:
        rows = [
            row(id=0, name="REWARD_EXP", kind="value", api="reward.exp"),
            row(
                id=0,
                name="BATTLE_CALC_DAMAGE",
                kind="func",
                api="battle.calc_damage",
                tier="experimental",
                args=[{"name": "attacker", "type": "battler"}],
            ),
            row(
                id=0,
                name="ITEM_ROLLBACK",
                kind="fix",
                api="fixes.item_rollback",
                tier="experimental",
            ),
            row(
                id=0,
                name="ALWAYS_RUN",
                kind="feature",
                api="features.always_run",
                tier="experimental",
            ),
        ]
        text = gen_hook_table.render(
            gen_hook_table.descriptors(rows),
            gen_hook_table.tables(rows),
            gen_hook_table.funcs(rows),
            gen_hook_table.fixes(rows),
            gen_hook_table.features(rows),
        )
        self.assertIn('ModHook{"battle.calc_damage"', text)
        self.assertIn("MOD_HOOK_FUNC", text)
        self.assertIn("kModFuncIndex{{0}};", text)
        self.assertIn('ModHook{"fixes.item_rollback"', text)
        self.assertIn("MOD_HOOK_FIX", text)
        self.assertIn('ModHook{"features.always_run"', text)
        self.assertIn("MOD_HOOK_FEATURE", text)

    def test_applied_rows_become_tables(self) -> None:
        applied = {
            "id": 4,
            "name": "ITEM_RECORD",
            "kind": "row",
            "apply": "boot",
            "symbol": "g_Items",
            "api": "data.items",
        }
        found = gen_hook_table.tables([applied, {"id": 8, "name": "MASTER", "kind": "row"}])
        self.assertEqual(
            gen_hook_table.descriptors([applied | {"tier": "experimental", "since": 1}]), []
        )
        self.assertEqual([r["id"] for r in found], [4])
        self.assertIn(
            'ModTable{"data.items", "g_Items", 4, MOD_APPLY_BOOT},',
            gen_hook_table.render([], found),
        )
        with self.assertRaises(gen_hook_table.TableError):
            gen_hook_table.tables([applied | {"apply": "later"}])

    @unittest.skipUnless(DECOMP_TABLE.exists(), "Decomp hook table unavailable")
    def test_decomp_table_generates(self) -> None:
        rows = tomllib.loads(DECOMP_TABLE.read_text(encoding="utf-8")).get("hook", [])
        gen_hook_table.render(
            gen_hook_table.descriptors(rows),
            gen_hook_table.tables(rows),
            gen_hook_table.funcs(rows),
            gen_hook_table.fixes(rows),
            gen_hook_table.features(rows),
        )

    def test_cap_rows_emit_keyed_defaults(self) -> None:
        rows = [
            {"id": 1, "name": "HP", "kind": "cap", "key": "hp", "default": 999},
            {"id": 0, "name": "STAT", "kind": "cap", "key": "stat", "default": 999},
            {
                "id": 2,
                "name": "INTERNAL",
                "kind": "cap",
                "key": "x",
                "default": 1,
                "tier": "internal",
                "internal_reason": "host_only",
            },
        ]
        found = gen_hook_table.caps(rows)
        self.assertEqual([row["key"] for row in found], ["stat", "hp"])
        text = gen_hook_table.render([], [], [], [], [], found)
        self.assertIn('ModCap{"stat", 999}', text)
        self.assertIn('ModCap{"hp", 999}', text)
        self.assertNotIn('ModCap{"x"', text)
        with self.assertRaises(gen_hook_table.TableError):
            gen_hook_table.caps(
                [
                    {"name": "X", "kind": "cap", "key": "a", "default": 1},
                    {"name": "Y", "kind": "cap", "key": "a", "default": 2},
                ]
            )
        with self.assertRaises(gen_hook_table.TableError):
            gen_hook_table.caps([{"name": "X", "kind": "cap", "key": "a", "default": True}])

    def test_empty_mode_writes_empty_table(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "mod_hook_table.h"
            self.assertEqual(gen_hook_table.main(["--empty", str(out)]), 0)
            text = out.read_text(encoding="utf-8")
            self.assertIn("std::array<ModHook, 0> kModHooks", text)
            self.assertIn("std::array<std::int16_t, 0> kModHookIndex", text)
            self.assertIn("std::array<ModTable, 0> kModTables", text)
            self.assertIn("std::array<ModCap, 0> kModCaps", text)
            self.assertIn("std::array<std::string_view, 0> kModBaseKeys", text)
            with self.assertRaises(SystemExit):
                gen_hook_table.main([str(out)])

    def test_base_keys_emission(self) -> None:
        rows = [
            {"id": 2, "name": "SHOPS", "kind": "base", "key": "shops"},
            {"id": 0, "name": "ITEMS", "kind": "base", "key": "items"},
            {
                "id": 9,
                "name": "INTERNAL",
                "kind": "base",
                "key": "hidden",
                "tier": "internal",
                "internal_reason": "host_only",
            },
        ]
        found = gen_hook_table.bases(rows)
        self.assertEqual(found, ["items", "shops"])
        text = gen_hook_table.render([], [], [], [], [], [], found)
        self.assertIn("std::array<std::string_view, 2> kModBaseKeys", text)
        self.assertIn('"items",', text)
        self.assertIn('"shops",', text)
        self.assertNotIn('"hidden"', text)
        with self.assertRaises(gen_hook_table.TableError):
            gen_hook_table.bases(
                [
                    {"name": "A", "kind": "base", "key": "dup"},
                    {"name": "B", "kind": "base", "key": "dup"},
                ]
            )


if __name__ == "__main__":
    unittest.main()
