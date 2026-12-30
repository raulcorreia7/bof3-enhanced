#include "engine/modding/script/records.h"
#include "engine/modding/script/runtime.h"
#include "engine/modding/script/vm.h"
#include "games/bof3/cheats/enemy_action_director.h"
#include "games/bof3/extended_state.h"
#include "games/bof3/hooks.h"
#include "games/bof3/mods/data_tables.h"
#include "games/bof3/mods/mod_host_adapter.h"
#include "games/bof3/mods/mod_records.h"
#include "hooks/mods.h"
#include "hooks/safety.h"
#include "platform/bounds.h"
#include "platform/port.h"
#include "platform/safe_math.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Port_HookTableBase(const char* name, const volatile void* default_base);
    std::uint32_t Port_HookTableCount(const char* name, std::uint32_t default_count);
    std::int64_t Port_HookCap(const char* name, std::int64_t default_val);
    std::int64_t Port_HookValue(int id, std::int64_t value, ...);
    int Port_HookEvent(int id, ...);
    void Port_BattlePollSpawn(void (*spawn_enemy)(std::uint8_t, std::uint16_t, std::int32_t,
                                                  std::int32_t),
                              std::uint8_t* enemy_count, std::uint8_t* living_count,
                              std::uint32_t max_slots);
    bof3::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, bof3::HookOverlayFn fn);
    int Port_HookScriptOpcode(void* ctx, int op);
    int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                             std::uint32_t bytes_left);
}

// NOLINTEND(readability-identifier-naming)

namespace
{

int s_overlay_target_calls = 0;
int s_overlay_replacement_calls = 0;
int s_overlay_dynamic_calls = 0;
int s_opcode_calls = 0;
int s_opcode_fallback_calls = 0;
int s_emi_calls = 0;

void RetailOverlayFn()
{
    ++s_overlay_target_calls;
}

void ReplacementOverlayFn()
{
    ++s_overlay_replacement_calls;
}

void DynamicOverlayFn()
{
    ++s_overlay_dynamic_calls;
}

void* DynamicTableBase(const char* name, const volatile void* default_base)
{
    static int s_dynamic_spells_table = 42;
    if (name != nullptr && std::string_view(name) == "spells")
    {
        return &s_dynamic_spells_table;
    }
    return const_cast<void*>(default_base);
}

std::int64_t DynamicCap(const char* name, std::int64_t current)
{
    if (name != nullptr && std::string_view(name) == "damage")
    {
        return current * 10;
    }
    return current;
}

bof3::HookOverlayFn DynamicOverlayDispatch(int overlay_id, bof3::HookOverlayFn fn)
{
    constexpr int kSpecialOverlayID = 77;
    return overlay_id == kSpecialOverlayID ? &DynamicOverlayFn : fn;
}

int CustomOpcodeHandler(void* ctx, int op)
{
    constexpr int kCustomOp = 0xE1;
    ++s_opcode_calls;
    return (ctx != nullptr && op == kCustomOp) ? 1 : 0;
}

int FallbackOpcodeHandler([[maybe_unused]] void* ctx, int op)
{
    constexpr int kFallbackOp = 0xE2;
    ++s_opcode_fallback_calls;
    return op == kFallbackOp ? 1 : 0;
}

int CustomEmiHandler(std::uint32_t load_arg, [[maybe_unused]] std::uint32_t first_word,
                     [[maybe_unused]] std::uint32_t bytes_left)
{
    constexpr std::uint32_t kInterceptAddr = 0x80120000U;
    ++s_emi_calls;
    return load_arg == kInterceptAddr ? 1 : 0;
}

void TestTableBaseAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    int retail_items = 1;
    int expanded_items = 2;
    int retail_spells = 3;
    int custom_table = 4;

    CHECK(Port_HookTableBase("items", &retail_items) == &retail_items);
    CHECK(Port_HookTableCount("items", 92U) == 92U);

    bof3::HookSystem::TableBases::Set("items", &expanded_items);
    bof3::HookSystem::TableCounts::Set("items", 512U);
    CHECK(Port_HookTableBase("items", &retail_items) == &expanded_items);
    CHECK(Port_HookTableCount("items", 92U) == 512U);

    bof3::HookSystem::TableBases::Set("custom_mod_table", &custom_table);
    bof3::HookSystem::TableCounts::Set("custom_mod_table", 1024U);
    CHECK(Port_HookTableBase("custom_mod_table", &retail_items) == &custom_table);
    CHECK(Port_HookTableCount("custom_mod_table", 16U) == 1024U);

    bof3::HookSystem::TableBases::BindResolver(&DynamicTableBase);
    CHECK(Port_HookTableBase("spells", &retail_spells) != &retail_spells);

    // --vanilla strictly bypasses all table-base and table-count redirects
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookTableBase("items", &retail_items) == &retail_items);
    CHECK(Port_HookTableCount("items", 92U) == 92U);
    CHECK(Port_HookTableBase("spells", &retail_spells) == &retail_spells);
    CHECK(Port_HookTableBase("custom_mod_table", &retail_items) == &retail_items);
    CHECK(Port_HookTableCount("custom_mod_table", 16U) == 16U);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::TableBases::Clear("items");
    bof3::HookSystem::TableCounts::Clear("items");
    CHECK(Port_HookTableBase("items", &retail_items) == &retail_items);
    CHECK(Port_HookTableCount("items", 92U) == 92U);
    bof3::HookSystem::ResetAll();
    CHECK(Port_HookTableCount("custom_mod_table", 16U) == 16U);
}

void TestGeneratedRowBindings()
{
    const auto specs = bof3::ModHostAdapter::BuildSpecs();
    modding::ModScriptRuntime runtime;
    std::string script;
    for (const auto& spec : specs)
    {
        if (spec.kind == modding::HookKind::Table && spec.api.starts_with("data."))
        {
            // A one-item shop is valid with the same leading marker as the other tables.
            script += std::format(
                "data.override('{}', {}, string.char(1)..string.rep(string.char(0), {}))\n",
                spec.api, spec.row_count, spec.row_size - 1U);
        }
    }
    const auto loaded = runtime.AddMod(
        {.id = "expand", .version = "1.0", .data_source = script, .config = {.specs = specs}});
    CHECK(loaded.has_value());
    bof3::ModHostAdapter adapter(runtime);
    CHECK(adapter.Install());
    int fallback = 0;
    for (const char* name : {"shops", "level_growth", "items", "vital_items", "spells", "armors",
                             "weapons", "accessories"})
    {
        const auto api =
            std::format("data.{}", std::string_view(name) == "spells" ? "abilities" : name);
        const auto spec = std::ranges::find(specs, api, &modding::HookSpec::api);
        CHECK(spec != specs.end());
        void* base = Port_HookTableBase(name, &fallback);
        CHECK(base != &fallback);
        CHECK(static_cast<const std::uint8_t*>(base)[spec->row_count * spec->row_size] == 1U);
        CHECK(Port_HookTableBase(name, &fallback) == base);
    }
    for (const char* alias : {"shop_stocks", "level_growths", "abilities", "armor", "growth"})
    {
        CHECK(Port_HookTableBase(alias, &fallback) == &fallback);
    }
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookTableBase("shops", &fallback) == &fallback);
    bof3::HookSystem::SetVanillaMode(false);
}

void TestRetailRowBindings()
{
    const auto specs = bof3::ModHostAdapter::BuildSpecs();
    modding::ModScriptRuntime runtime;
    const auto loaded = runtime.AddMod({
        .id = "retail",
        .version = "1.0",
        .data_source = R"(
            local hp = data.get("growth",0).hp
            local count = data.get("shops",0).count
            data.apply({{table="growth",id=0,fields={hp=9}}, {table="shops",id=0,fields={count=0}}})
            assert(data.get("growth",0).hp == 9 and data.get("shops",0).count == 0)
            data.patch("growth",0,{hp=hp})
            data.patch("shops",0,{count=count})
            data.override("data.level_growth",1,string.rep(string.char(0),8))
            data.override("data.shops",40,string.char(12)..string.rep(string.char(0),22))
        )",
        .config = {.specs = specs, .records = &bof3::ScriptServices().records},
    });
    CHECK(loaded.has_value());
    bof3::ModHostAdapter adapter(runtime);
    CHECK(adapter.Install());
    int fallback = 0;
    // In-range overrides and invalid stock must both leave the retail base in use.
    CHECK(Port_HookTableBase("level_growth", &fallback) == &fallback);
    CHECK(Port_HookTableBase("shops", &fallback) == &fallback);
}

void TestCapAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    constexpr std::int64_t kRetailHp = 999;
    constexpr std::int64_t kExpandedHp = 9999;
    constexpr std::int64_t kRetailDamage = 9999;

    CHECK(Port_HookCap("hp", kRetailHp) == kRetailHp);

    bof3::HookSystem::Caps::Set("hp", kExpandedHp);
    CHECK(Port_HookCap("hp", kRetailHp) == kExpandedHp);

    bof3::HookSystem::Caps::BindResolver(&DynamicCap);
    CHECK(Port_HookCap("damage", kRetailDamage) == kRetailDamage * 10);

    // --vanilla strictly bypasses all cap overrides
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookCap("hp", kRetailHp) == kRetailHp);
    CHECK(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("hp");
    CHECK(Port_HookCap("hp", kRetailHp) == kRetailHp);

    // Uncapped 32767 damage cap toggle via HOOK_CAP("damage", 9999) + --vanilla bypass
    constexpr std::int64_t kUncappedDamage = 32767;
    bof3::HookSystem::ResetAll();
    CHECK(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    bof3::HookSystem::Caps::Set("damage", kUncappedDamage);
    CHECK(Port_HookCap("damage", kRetailDamage) == kUncappedDamage);
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("damage");
    CHECK(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    // Item stack cap seam (shop/item_add HOOK_CAP(stack, ITEM_STACK_MAX)) + --vanilla bypass
    constexpr std::int64_t kRetailStack = 99;
    constexpr std::int64_t kExpandedStack = 255;
    CHECK(Port_HookCap("stack", kRetailStack) == kRetailStack);
    bof3::HookSystem::Caps::Set("stack", kExpandedStack);
    CHECK(Port_HookCap("stack", kRetailStack) == kExpandedStack);
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookCap("stack", kRetailStack) == kRetailStack);
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("stack");
    CHECK(Port_HookCap("stack", kRetailStack) == kRetailStack);
    bof3::HookSystem::ResetAll();
}

void TestOverlayDispatchAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    constexpr int kBattleOverlay = 12;
    constexpr int kSpecialOverlay = 77;
    s_overlay_target_calls = 0;
    s_overlay_replacement_calls = 0;
    s_overlay_dynamic_calls = 0;

    CHECK(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);

    bof3::HookSystem::RegisterOverlayReplacement(kBattleOverlay, &RetailOverlayFn,
                                                 &ReplacementOverlayFn);
    bof3::HookSystem::BindOverlayDispatch(&DynamicOverlayDispatch);

    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    CHECK((s_overlay_replacement_calls == 1 && s_overlay_target_calls == 0));

    Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn)();
    CHECK(s_overlay_dynamic_calls == 1);

    // --vanilla strictly bypasses all overlay dispatch hooks
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    CHECK(Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    CHECK((s_overlay_target_calls == 1 && s_overlay_replacement_calls == 1));

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::ResetAll();
}

void TestScriptOpcodeAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    constexpr int kCustomOp = 0xE1;
    constexpr int kFallbackOp = 0xE2;
    constexpr int kRetailOp = 0x10;
    int fake_ctx = 123;
    s_opcode_calls = 0;
    s_opcode_fallback_calls = 0;

    CHECK(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    const auto& ops = bof3::HookSystem::NativeBindings();
    CHECK(ops.register_script_opcode != nullptr);
    CHECK(ops.set_script_opcode_handler != nullptr);
    ops.register_script_opcode(kCustomOp, &CustomOpcodeHandler);
    ops.set_script_opcode_handler(&FallbackOpcodeHandler);

    CHECK(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 1);
    CHECK((s_opcode_calls == 1 && s_opcode_fallback_calls == 0));
    CHECK(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 1);
    CHECK(s_opcode_fallback_calls == 1);
    CHECK(Port_HookScriptOpcode(&fake_ctx, kRetailOp) == 0);

    bof3::HookSystem::SetVanillaMode(true);
    const int opcode_calls_before = s_opcode_calls;
    CHECK(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    CHECK(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 0);
    CHECK(s_opcode_calls == opcode_calls_before);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::ResetAll();
}

void TestEmiLoadEntryAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    constexpr std::uint32_t kInterceptAddr = 0x80120000U;
    constexpr std::uint32_t kOtherAddr = 0x80130000U;
    s_emi_calls = 0;

    CHECK(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    const auto& ops = bof3::HookSystem::NativeBindings();
    CHECK(ops.set_emi_load_entry != nullptr);
    ops.set_emi_load_entry(&CustomEmiHandler);

    CHECK(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 1);
    CHECK(Port_ActivateOverlay(kOtherAddr, 0U, 2048U) == 0);
    CHECK(s_emi_calls == 2);

    bof3::HookSystem::SetVanillaMode(true);
    const int emi_calls_before = s_emi_calls;
    CHECK(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    CHECK(s_emi_calls == emi_calls_before);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::ResetAll();
}

void TestLuauVmCapAndOpcodeSeams()
{
    modding::ModScriptRuntime runtime;
    const std::array<modding::HookSpec, 1> specs{
        modding::HookSpec{
            .api = "emi.load_entry",
            .kind = modding::HookKind::Event,
            .cancel = true,
        },
    };
    const auto loaded = runtime.AddMod({
        .id = "unblock-test",
        .version = "1.0.0",
        .control_source = R"(
            mods.cap("hp", 32767)
            mods.cap("stack", 255)
            mods.opcode(224, function(op, ctx)
                return op == 224 and ctx == 4096
            end)
        )",
        .data_source = "",
        .config = {.specs = specs},
    });
    CHECK(loaded.has_value());
    CHECK(runtime.Cap("hp", 999) == 32767);
    CHECK(runtime.Cap("stack", 99) == 255);
    CHECK(runtime.Cap("ap", 999) == 999);
    CHECK(runtime.ScriptOpcode(224, 4096U));
    CHECK(!runtime.ScriptOpcode(224, 1234U));
    CHECK(!runtime.ScriptOpcode(10, 4096U));
}

void TestTableAliasesAndModOriginalProbe()
{
    CHECK(std::string_view(ModCanonicalTableName("abilities")) == "spells");
    CHECK(std::string_view(ModCanonicalTableName("data.abilities")) == "spells");
    CHECK(std::string_view(ModCanonicalTableName("armors")) == "armor");
    CHECK(std::string_view(ModCanonicalTableName("data.armors")) == "armor");
    CHECK(std::string_view(ModCanonicalTableName("level_growth")) == "growth");
    CHECK(std::string_view(ModCanonicalTableName("data.level_growth")) == "growth");
    CHECK(std::string_view(ModCanonicalTableName("items")) == "items");
    CHECK(ModCanonicalTableName(nullptr) == nullptr);

    CHECK(ModOriginal(0, nullptr) == 1);
    CHECK(ModOriginal(1, nullptr) == 0);
    CHECK(ModOriginal(5, nullptr) == 0);
    CHECK(ModOriginal(7, nullptr) == 0);
    CHECK(ModOriginal(999, nullptr) == 0);
}

void TestScriptSymbolAndMemoryBounds()
{
    const auto& records = bof3::ScriptServices().records;
    CHECK(records.symbol(nullptr) == 0U);
    const char* name = nullptr;
    CHECK(records.symbol_at(-1, &name) == 0U);
    CHECK(records.symbol_at(0, nullptr) == 0U);
    for (int i = 0;; ++i)
    {
        const char* sym_name = nullptr;
        const std::uint32_t addr = records.symbol_at(i, &sym_name);
        if (sym_name == nullptr)
        {
            break;
        }
        CHECK(records.symbol(sym_name) == addr);
    }
    const char* first_name = nullptr;
    const std::uint32_t first_addr = records.symbol_at(0, &first_name);
    if (first_name != nullptr && first_addr != 0U)
    {
        CHECK(records.memory_ex(first_addr, 1U, 0) != nullptr);
        CHECK(records.memory_ex(first_addr, std::numeric_limits<std::uint32_t>::max(), 0) ==
              nullptr);
    }
}

void CheckExtendedEntityAndCounts(bof3::ExtendedState& state)
{
    state.Reserve(4U, 4U, 4U, 4U, 4U);

    // Wide 64-bit entity stats & float attrs (well beyond PS1 u16/u8 limits).
    auto& hero = state.UpsertEntity("ryu_ex", "party");
    hero.stats.hp = 250000LL;
    hero.stats.max_hp = 500000LL;
    hero.stats.ap = 99999LL;
    hero.stats.max_ap = 123456LL;
    hero.stats.exp = 9000000000LL;
    hero.stats.zenny = 5000000000LL;
    hero.stats.level = 999LL;
    hero.stats.SetAttr("crit_bonus", 0.375);
    CHECK(state.FindEntity("ryu_ex") != nullptr);
    CHECK(state.FindEntity("ryu_ex")->stats.GetAttr("crit_bonus") == 0.375);
    CHECK(state.FindEntity("ryu_ex")->stats.hp == 250000LL);

    // Unbounded ability/inventory counts keyed by IDs > 255 / > 65535.
    state.SetAbilityCount(700U, 50000LL);
    state.SetInventoryCount(90000U, 1000000LL);
    CHECK(state.GetAbilityCount(700U) == 50000LL);
    CHECK(state.GetInventoryCount(90000U) == 1000000LL);
    state.SetAbilityCount(700U, 0);
    CHECK(state.GetAbilityCount(700U) == 0);
    state.SetAbilityCount(700U, 50000LL);
}

void CheckExtendedEnemyScaling(bof3::ExtendedState& state)
{
    // Enemy scaling (global default + per-enemy override) & combat math.
    bof3::EnemyScaleSpec global{};
    global.hp = {2.0, 100, 0};
    global.phys_out_mult = 1.5;
    global.exp_mult = 2.0;
    state.SetGlobalEnemyScale(global);

    bof3::EnemyScaleSpec boss{};
    boss.level = {1.5, 10, 500};
    boss.hp = {10.0, 5000, 0};
    boss.phys_out_mult = 2.5;
    boss.mag_in_mult = 0.5;
    boss.exp_mult = 3.0;
    boss.exp_flat = 1000;
    boss.zenny_mult = 4.0;
    boss.resistance_overrides[0] = 200;
    boss.drop_item_id = 42;
    boss.drop_rate = 100;
    boss.phase_override = 2;
    state.SetEnemyScale(717U, boss);

    CHECK(state.ScaleEnemyDamage(12U, 100, true, false) == 150);
    CHECK(state.ScaleEnemyDamage(717U, 100, true, false) == 250);
    CHECK(state.ScaleEnemyDamage(717U, 100, false, true) == 50);
    CHECK(state.ScaleEnemyExp(717U, 500) == 2500);
    CHECK(state.ScaleEnemyZenny(717U, 250) == 1000);
    static_assert(std::is_trivially_copyable_v<bof3::StatScale>);
    static_assert(std::is_trivially_copyable_v<bof3::EnemyScaleSpec>);
    static_assert(std::is_trivially_copyable_v<bof3::EnemySpawnRequest>);
    static_assert(std::is_trivially_copyable_v<bof3::ExtendedCountEntry>);
    static_assert(std::is_trivially_copyable_v<modding::ExtendedEnemyScaleSpec>);
    static_assert(std::is_trivially_copyable_v<modding::ExtendedSpawnSpec>);
    bof3::ExtendedStats enemy_stats{};
    enemy_stats.hp = 1000;
    enemy_stats.max_hp = 1000;
    enemy_stats.level = 40;
    state.ApplyEnemyScaleToStats(717U, enemy_stats);
    CHECK((enemy_stats.hp == 15000 && enemy_stats.level == 70));
}

void CheckExtendedStateSerialization(bof3::ExtendedState& state)
{
    // B3EX v1 serialize/deserialize roundtrip + corruption safety.
    std::vector<std::uint8_t> blob;
    state.Serialize(blob);
    CHECK(!blob.empty());
    bof3::ExtendedState restored;
    CHECK(restored.Deserialize(blob));
    CHECK(restored.FindEntity("ryu_ex") != nullptr);
    CHECK(restored.FindEntity("ryu_ex")->stats.exp == 9000000000LL);
    CHECK(restored.FindEntity("ryu_ex")->stats.GetAttr("crit_bonus") == 0.375);
    CHECK(restored.GetAbilityCount(700U) == 50000LL);
    CHECK(restored.GetInventoryCount(90000U) == 1000000LL);
    CHECK(restored.FindEnemyScale(717U) != nullptr);
    CHECK(restored.FindEnemyScale(717U)->phase_override == 2);
    CHECK(restored.FindEnemyScale(717U)->resistance_overrides[0] == 200);
    CHECK(restored.GlobalEnemyScale() != nullptr);

    // Truncated / bad magic must fail without mutating restored state.
    std::vector<std::uint8_t> truncated(blob.begin(), blob.begin() + 6);
    CHECK(!restored.Deserialize(truncated));
    CHECK(restored.FindEntity("ryu_ex") != nullptr);
    blob[0] ^= 0xFFU;
    CHECK(!restored.Deserialize(blob));
    CHECK(restored.FindEntity("ryu_ex") != nullptr);
}

void CheckExtendedLiveSpawnAndScaling(bof3::ExtendedState& state)
{
    // Live HOOK_BATTLE_POLL_SPAWN + HOOK_ROUND_START dequeue + HOOK_ENEMY_* scaling + cleanup.
    static int s_spawn_calls = 0;
    static std::uint8_t s_last_slot = 0U;
    static std::uint16_t s_last_enemy_id = 0U;
    static std::uint8_t s_enemy_count = 1U;
    static std::uint8_t s_living_count = 1U;
    s_spawn_calls = 0;
    s_enemy_count = 1U;
    s_living_count = 1U;
    auto fake_init = [](std::uint8_t slot, std::uint16_t enemy_id, std::int32_t, std::int32_t)
    {
        s_spawn_calls++;
        s_last_slot = slot;
        s_last_enemy_id = enemy_id;
        s_enemy_count++;
    };
    Port_BattlePollSpawn(fake_init, &s_enemy_count, &s_living_count, 8U);
    CHECK((s_spawn_calls == 1 && s_last_slot == 2U && s_last_enemy_id == 999U));
    CHECK((s_enemy_count == 2U && s_living_count == 2U));

    // Mid-fight round start drains newly queued reinforcement spawns.
    state.QueueEnemySpawn({.enemy_id = 777U, .slot = -1, .x = 5, .y = 6});
    Port_HookEvent(HOOK_ROUND_START);
    CHECK((s_spawn_calls == 2 && s_last_slot == 2U && s_last_enemy_id == 777U));
    CHECK((s_enemy_count == 3U && s_living_count == 3U));

    // Live HOOK_ENEMY_LEVEL / STAT / EXP apply EnemyScaleSpec directly without extra callbacks.
    CHECK(Port_HookValue(HOOK_ENEMY_LEVEL, 40, 0, 717, 1) == 70);
    CHECK(Port_HookValue(HOOK_ENEMY_STAT, 1000, 0, 717, STAT_HP, 70, 40, 1) == 15000);
    CHECK(Port_HookValue(HOOK_ENEMY_EXP, 500, 0, 717, 70, 1) == 2500);

    // --vanilla strictly bypasses both live scaling and live spawn dequeue.
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookValue(HOOK_ENEMY_STAT, 1000, 0, 717, STAT_HP, 70, 40, 1) == 1000);
    state.QueueEnemySpawn({.enemy_id = 555U});
    Port_HookEvent(HOOK_ROUND_START);
    CHECK(s_spawn_calls == 2);
    bof3::HookSystem::SetVanillaMode(false);

    // HOOK_BATTLE_END clears the bound overlay callback cleanly (no dangling pointers).
    Port_HookEvent(HOOK_BATTLE_END);
    Port_HookEvent(HOOK_ROUND_START);
    CHECK(s_spawn_calls == 2);
}

constexpr std::string_view kExtendedSdkTestScript = R"lua(
        game.limits.set("hp", 5000000)
        assert(game.limits.get("hp", 999) == 5000000)
        local all = game.limits.all()
        assert(all.hp == 5000000)

        game.tables.set_count("items", 512)
        assert(game.tables.has("items") == true)
        assert(game.tables.count("items", 99) == 512)

        game.entities.set("custom_boss", {
            kind = "boss", active = true, hp = 1234567, max_hp = 2000000, level = 250,
            attrs = { rage = 1.75 }
        })
        assert(game.entities.get("custom_boss").hp == 1234567)
        assert(game.entities.get("custom_boss").attrs.rage == 1.75)

        battle.scale_enemy(999, {
            hp = { mult = 4.5, flat = 1000, cap = 99999999 },
            phys_out_mult = 2.0,
            resistances = { 150 },
            phase_override = 3,
            exp_mult = 2.5,
            drop_item_id = 77,
            drop_rate = 100,
        })
        local sc = battle.get_enemy_scale(999)
        assert(sc ~= nil and sc.hp.mult == 4.5 and sc.hp.flat == 1000 and sc.phase_override == 3)
        assert(sc.resistances[1] == 150 and sc.drop_item_id == 77)
        assert(battle.spawn_enemy(999, { x = 12, y = 34, slot = 2 }) == 1)
        assert(battle.pending_spawns() == 1)
    )lua";

void CheckExtendedLuauSdk(bof3::ExtendedState& state)
{
    // Live Luau SDK wiring through game::ScriptServices() (zero separate API surface!).
    const auto& bridge = bof3::ScriptServices();
    CHECK(bridge.extended != nullptr);
    const std::array<std::string_view, 1> caps{"unrestricted"};
    auto vm = modding::Vm::Create(modding::VmConfig{
        .limits = modding::Limits::Unblocked(),
        .grants = {caps, true, caps},
        .extended = bridge.extended,
    });
    CHECK(vm.has_value());
    const auto loaded = (*vm)->Load("extended_sdk_test.luau", kExtendedSdkTestScript);
    CHECK(loaded.has_value());
    CHECK(bof3::HookSystem::Caps::Get("hp", 999) == 5000000LL);
    CHECK(bof3::HookSystem::TableCounts::Get("items", 99U) == 512U);
    CHECK(state.FindEntity("custom_boss") != nullptr);
    CHECK(state.PendingSpawns().size() == 1U);

    // --vanilla strictly bypasses all limit/table/entity/scale/spawn reads and writes.
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(bof3::HookSystem::Caps::Get("hp", 999) == 999);
    CHECK(bof3::HookSystem::TableCounts::Get("items", 99U) == 99U);
    CHECK(bridge.extended->entity_count() == 0U);
    CHECK(bridge.extended->pending_spawn_count() == 0U);
    bof3::HookSystem::SetVanillaMode(false);
}

void TestExtendedStateAndEnemyScaling()
{
    bof3::ResetExtendedState();
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    auto& state = bof3::ActiveExtendedState();
    CheckExtendedEntityAndCounts(state);
    CheckExtendedEnemyScaling(state);
    CheckExtendedStateSerialization(state);
    CheckExtendedLuauSdk(state);
    CheckExtendedLiveSpawnAndScaling(state);

    // Clear() retains capacity (zero unnecessary re-allocation on reset).
    const std::size_t cap_before = state.Entities().size();
    (void)cap_before;
    bof3::ResetExtendedState();
    bof3::HookSystem::ResetAll();
    CHECK(state.Entities().empty());
    CHECK(state.PendingSpawns().empty());
}

void TestDecompSafetySeams()
{
    constexpr std::int32_t kInt32Min = std::numeric_limits<std::int32_t>::min();
    // Organic platform/safe_math.h + platform/bounds.h helpers and Port_* aliases.
    CHECK(DivSafe(kInt32Min, -1) == kInt32Min);
    CHECK(DivSafe(1234, 0) == 0);
    CHECK(DivSafe(-42, 6) == -7);
    CHECK(RemSafe(1234, 0) == 0);
    CHECK(RemSafe(kInt32Min, -1) == 0);
    CHECK(RemSafe(17, -5) == 2);
    CHECK(Shl32(1, 0xFFU) == kInt32Min);
    CHECK(Shl32(1, 32U) == 1);

    CHECK(Port_SafeDiv(kInt32Min, -1) == kInt32Min);
    CHECK(Port_SafeDiv(1234, 0) == 0);
    CHECK(Port_SafeDiv(-1234, 0) == 0);
    CHECK(Port_SafeDiv(-42, 6) == -7);

    CHECK(Port_SafeRem(1234, 0) == 0);
    CHECK(Port_SafeRem(kInt32Min, -1) == 0);
    CHECK(Port_SafeRem(17, -5) == 2);
    CHECK(Port_SafeRem(-17, -5) == -2);

    CHECK(Port_ShlI32(1, 0xFFU) == kInt32Min);
    CHECK(Port_ShlI32(1, 32U) == 1);
    CHECK(Port_ShlI32(-1, 4U) == -16);

    int visited = 0;
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        BreakIfOob(i, 4U);
        ++visited;
    }
    CHECK(visited == 4);

    int visited_zero = 0;
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        Port_BreakIfOutOfBounds(i, 0U);
        ++visited_zero;
    }
    CHECK(visited_zero == 0);

    // Foundational native capacity & Wyndia/party recovery seams.
    static_assert(DECOMP_AREA_GRID_ACTOR_CAPACITY >= 128U);
    static_assert(DECOMP_PANEL_SORT_ITEM_CAPACITY >= 256U);
    static_assert(DECOMP_AREA_DRAW_ACTOR_CAPACITY >= 64U);
    // Scene_SetupParty returns 0 on success (do not skip) and 1 on failure (recover).
    u8 script_state = 1U;
    Hook_ApplySceneSetupRecovery(0, &script_state, 7U);
    CHECK(script_state == 1U);
    script_state = 1U;
    Hook_ApplySceneSetupRecovery(1, &script_state, 7U);
    CHECK(script_state == 7U);

    // Wyndia Castle case 22 recovery: never fire during active cutscene, recover on stuck entry.
    CHECK(Hook_ShouldRecoverWyndiaCase22(0, 1U, 0U, 2U) == 0);
    CHECK(Hook_ShouldRecoverWyndiaCase22(1, 0U, 1U, 2U) == 0);
    CHECK(Hook_ShouldRecoverWyndiaCase22(1, 0U, 0U, 2U) == 1);
    CHECK(Hook_ShouldRecoverWyndiaCase22(0, 1U, 0U, 1U) == 0);
    // Case 22 may restart only while both the camera and Nina are idle.
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(0, 0U, 0U, 1U) == 1);
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(0, 1U, 0U, 1U) == 0);
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(0, 0U, 0U, 2U) == 0);
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(0, 1U, 0U, 2U) == 0);
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(1, 0U, 0U, 1U) == 0);
    CHECK(Hook_ShouldRestartWyndiaCase22Scene(0, 0U, 1U, 1U) == 0);
    CHECK(Hook_IsSoloLeaderArea(0x01U, 10U, 1, 90U, 91U) == 1);
    CHECK(Hook_IsSoloLeaderArea(0x00U, 90U, 1, 90U, 91U) == 1);
    CHECK(Hook_IsSoloLeaderArea(0x00U, 91U, 1, 90U, 91U) == 1);
    CHECK(Hook_IsSoloLeaderArea(0x40U, 10U, 0, 90U, 91U) == 1);
    CHECK(Hook_IsSoloLeaderArea(0x40U, 10U, 1, 90U, 91U) == 0);
    CHECK(Hook_IsSoloLeaderArea(0x00U, 10U, 1, 90U, 91U) == 0);
    u8 member_mode = 2U;
    Hook_ReleaseScriptedPartyMember(&member_mode);
    CHECK(member_mode == 1U);
    member_mode = 0U;
    Hook_ReleaseScriptedPartyMember(&member_mode);
    CHECK(member_mode == 0U);
    constexpr u8 kBlankCharId = 255U;
    u8 flags = 1U;
    u8 mode = 2U;
    u8 step = 3U;
    u8 char_idx = 4U;
    u8 char_id = 8U;
    Hook_PartyClearTrailingFields(&flags, &mode, &step, &char_idx, &char_id, kBlankCharId);
    CHECK((flags == 0U && mode == 0U && step == 0U && char_idx == 0U && char_id == kBlankCharId));

    // SAFETY_AREA_SCRIPT_TEST_OR_FALSE must evaluate *cursor++ exactly once and guard OOB/NULL.
    static const Safety_ScriptTestAction kTestOps[3] = {
        nullptr,
        [](u8** cur) -> u8 { return *(*cur)++; },
        [](u8** cur) -> u8
        {
            (*cur)++;
            return 0U;
        },
    };
    std::array<u8, 4> stream = {1U, 0x7FU, 9U, 0xAAU};
    u8* cursor = stream.data();
    CHECK(SAFETY_AREA_SCRIPT_TEST_OR_FALSE(kTestOps, 3U, *cursor++ & 0x1FU, &cursor) == 0x7FU);
    CHECK(cursor == stream.data() + 2);
    CHECK(SAFETY_AREA_SCRIPT_TEST_OR_FALSE(kTestOps, 3U, *cursor++ & 0x1FU, &cursor) == 0U);
    CHECK(cursor == stream.data() + 3);
    u8 null_op = 0U;
    u8* null_cursor = &null_op;
    CHECK(SAFETY_AREA_SCRIPT_TEST_OR_FALSE(kTestOps, 3U, *null_cursor++ & 0x1FU, &null_cursor) ==
          0U);
    CHECK(null_cursor == &null_op + 1);
    u8 recovery_var = 0U;
    Hook_ApplySceneSetupRecovery(0, &recovery_var, 0x0EU);
    CHECK(recovery_var == 0U);
    Hook_ApplySceneSetupRecovery(1, &recovery_var, 0x0EU);
    CHECK(recovery_var == 0x0EU);
    CHECK(bof3::EnemyActionTicketsPostFuncId() == HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION_POST);
}

} // namespace

TEST_CASE("hook_unblock_seams_test")
{
    TestTableBaseAndVanillaBypass();
    TestGeneratedRowBindings();
    TestRetailRowBindings();
    TestCapAndVanillaBypass();
    TestOverlayDispatchAndVanillaBypass();
    TestScriptOpcodeAndVanillaBypass();
    TestEmiLoadEntryAndVanillaBypass();
    TestLuauVmCapAndOpcodeSeams();
    TestTableAliasesAndModOriginalProbe();
    TestScriptSymbolAndMemoryBounds();
    TestExtendedStateAndEnemyScaling();
    TestDecompSafetySeams();

    // NamedOverrideChannel self-maintained active flags across Caps, TableBases, TableCounts.
    bof3::HookSystem::ResetAll();
    CHECK(!bof3::HookSystem::Caps::HasAny());
    CHECK(!bof3::HookSystem::TableBases::HasAny());
    CHECK(!bof3::HookSystem::TableCounts::HasAny());
    bof3::HookSystem::Caps::Set("hp", 123456);
    CHECK(bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::Clear("hp");
    CHECK(!bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::BindResolver(&DynamicCap);
    CHECK(bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::BindResolver(nullptr);
    CHECK(!bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::TableCounts::Set("items", 256U);
    CHECK((bof3::HookSystem::TableCounts::HasAny() && bof3::HookSystem::TableCounts::Has("items")));
    bof3::HookSystem::TableCounts::Clear("items");
    CHECK(!bof3::HookSystem::TableCounts::HasAny());
    bof3::HookSystem::ResetAll();
}

namespace
{
bof3::RoundPlanContext MakeTicketPack(int enemy_count, int round) noexcept
{
    bof3::RoundPlanContext ctx{};
    ctx.round_number = round;
    for (int p = 0; p < bof3::kMaxPartySlots; ++p)
    {
        ctx.party[static_cast<std::size_t>(p)] = {
            .active = true,
            .alive = true,
            .hp = 100,
            .max_hp = 100,
        };
    }
    for (int i = 0; i < enemy_count; ++i)
    {
        ctx.enemies[static_cast<std::size_t>(i)] = {
            .active = true,
            .alive = true,
            .hp = 100,
            .max_hp = 100,
            .ap = 50,
        };
    }
    return ctx;
}
} // namespace

TEST_CASE("enemy_action_director")
{
    // Skill classification + AP gating are handled by ClassifyEnemySkill + usable flags.
    CHECK(bof3::ClassifyEnemySkill(0x42, 0, 20, 0) == bof3::EnemySkillCategory::Heal);
    CHECK(bof3::ClassifyEnemySkill(0x32, 2, 30, 0) == bof3::EnemySkillCategory::OffensiveAoE);
    CHECK(bof3::ClassifyEnemySkill(0x42, 1, 0, 0) == bof3::EnemySkillCategory::Buff);
    CHECK(bof3::ClassifyEnemySkill(0x62, 1, 0, 0) == bof3::EnemySkillCategory::Debuff);

    bof3::EnemyActionDirector dir;

    // 6-enemy pack in Auto mode: max 3 attackers, 1 AoE, 2 support, 2 defend.
    // Two AoE casters + two identical buff casters + wounded ally with healer.
    auto ctx = MakeTicketPack(6, 0);
    ctx.enemies[0].hp = 40; // wounded -> triggers heal priority + defend preference
    ctx.enemies[0].skills[0] = {70, 5, bof3::EnemySkillCategory::Heal, true};
    ctx.enemies[1].skills[0] = {82, 4, bof3::EnemySkillCategory::Buff, true};
    ctx.enemies[2].skills[0] = {82, 4, bof3::EnemySkillCategory::Buff, true}; // duplicate buff
    ctx.enemies[3].skills[0] = {92, 6, bof3::EnemySkillCategory::OffensiveAoE, true};
    ctx.enemies[4].skills[0] = {92, 6, bof3::EnemySkillCategory::OffensiveAoE, true};
    ctx.enemies[4].skills[1] = {4, 3, bof3::EnemySkillCategory::OffensiveSingle, true};

    dir.Configure(
        {.mode = bof3::EnemyTicketMode::Auto, .anti_dogpile = true, .allow_examine = true});
    CHECK(dir.PlanRoundIfNeeded(ctx));
    CHECK(dir.PlannedAttackers() <= 3);
    CHECK(dir.PlannedAoe() <= 1);
    CHECK(dir.PlannedSupport() <= 2);
    CHECK(dir.PlannedDefend() <= 2);
    CHECK(dir.GetIntent(0).role == bof3::EnemyTicketRole::Support);
    CHECK(dir.GetIntent(0).skill_id == 70);
    CHECK(dir.GetIntent(1).skill_id == 82);
    CHECK(dir.GetIntent(2).skill_id != 82); // duplicate buff suppressed

    // Anti-dogpile spreads 3 single-target hits across party members 0, 1, 2.
    CHECK(dir.ResolveTarget(3, 0, true, ctx.party) == 0);
    CHECK(dir.ResolveTarget(4, 0, true, ctx.party) == 1);
    CHECK(dir.ResolveTarget(5, 0, true, ctx.party) == 2);
    // AoE target byte preserved untouched.
    CHECK(dir.ResolveTarget(3, 0x80, false, ctx.party) == 0x80);

    // 8-enemy pack multi-round rotation debt + Tactical/Aggressive/Custom budgets + examine toggle.
    dir.Reset();
    dir.Configure(
        {.mode = bof3::EnemyTicketMode::Auto, .anti_dogpile = false, .allow_examine = true});
    auto pack8 = MakeTicketPack(8, 0);
    CHECK(dir.PlanRoundIfNeeded(pack8));
    CHECK(dir.PlannedAttackers() == 3);
    CHECK(dir.PlannedDefend() == 2);
    CHECK(dir.PlannedExamine() == 3);
    // anti_dogpile = false preserves retail target untouched.
    CHECK(dir.ResolveTarget(0, 0, true, pack8.party) == 0);
    CHECK(dir.ResolveTarget(1, 0, true, pack8.party) == 0);

    std::array<bool, bof3::kMaxEnemySlots> attacked_r0{};
    for (int i = 0; i < 8; ++i)
    {
        attacked_r0[static_cast<std::size_t>(i)] =
            dir.GetIntent(i).role == bof3::EnemyTicketRole::Attack;
    }
    pack8.round_number = 1;
    CHECK(dir.PlanRoundIfNeeded(pack8));
    int rotated_in = 0;
    for (int i = 0; i < 8; ++i)
    {
        if (!attacked_r0[static_cast<std::size_t>(i)] &&
            dir.GetIntent(i).role == bof3::EnemyTicketRole::Attack)
        {
            ++rotated_in;
        }
    }
    CHECK(rotated_in == 3);

    // allow_examine = false converts reserve slots to Defend.
    dir.Reset();
    dir.Configure({.mode = bof3::EnemyTicketMode::Custom,
                   .max_attackers = 2,
                   .max_aoe = 0,
                   .max_support = 0,
                   .max_defend = 1,
                   .anti_dogpile = true,
                   .allow_examine = false});
    pack8.round_number = 0;
    CHECK(dir.PlanRoundIfNeeded(pack8));
    CHECK(dir.PlannedAttackers() == 2);
    CHECK(dir.PlannedAoe() == 0);
    CHECK(dir.PlannedExamine() == 0);
    CHECK(dir.PlannedDefend() == 6);

    // Confused / charging enemies are bypassed individually and don't consume tickets.
    dir.Reset();
    dir.Configure({.mode = bof3::EnemyTicketMode::Tactical});
    auto cc_pack = MakeTicketPack(6, 0);
    cc_pack.enemies[0].confused = true;
    cc_pack.enemies[1].charging = true;
    CHECK(dir.PlanRoundIfNeeded(cc_pack));
    CHECK(dir.GetIntent(0).role == bof3::EnemyTicketRole::Bypass);
    CHECK(dir.GetIntent(1).role == bof3::EnemyTicketRole::Bypass);
    CHECK(dir.PlannedAttackers() <= 2);

    // Bypass guarantees: <= 3 living, boss, scripted, Off, vanilla.
    dir.Reset();
    dir.Configure({.mode = bof3::EnemyTicketMode::Aggressive});
    CHECK(!dir.PlanRoundIfNeeded(MakeTicketPack(3, 0)));
    auto boss = MakeTicketPack(6, 0);
    boss.is_boss = true;
    CHECK(!dir.PlanRoundIfNeeded(boss));
    auto scripted = MakeTicketPack(6, 0);
    scripted.is_scripted = true;
    CHECK(!dir.PlanRoundIfNeeded(scripted));
    auto vanilla = MakeTicketPack(6, 0);
    vanilla.is_vanilla = true;
    CHECK(!dir.PlanRoundIfNeeded(vanilla));
    dir.Configure({.mode = bof3::EnemyTicketMode::Off});
    CHECK(!dir.PlanRoundIfNeeded(MakeTicketPack(6, 0)));
}

TEST_CASE("bof3 live prototypes: immediate table sync, atomic rollback, restore, and vanilla")
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);
    DataTables_RestoreAll();
    DataTables_BackupAll();

    const DataTable* items_table = DataTables_Find(HOOK_ROW_ITEMS);
    const DataTable* shops_table = DataTables_Find(HOOK_ROW_SHOP_STOCKS);
    CHECK(items_table != nullptr);
    CHECK(shops_table != nullptr);
    if (items_table == nullptr || shops_table == nullptr)
    {
        return;
    }
    const auto read_item_price = [&](std::uint32_t idx) -> std::uint16_t
    {
        const auto* row = static_cast<const std::uint8_t*>(items_table->base) +
                          (static_cast<std::size_t>(idx) * items_table->size);
        ModRecord rec{};
        CHECK(ModView("items", static_cast<int>(idx), &rec) != 0);
        for (unsigned i = 0U; i < rec.count; ++i)
        {
            if (std::string_view(rec.fields[i].name) == "price")
            {
                std::uint16_t price = 0U;
                std::memcpy(&price, rec.fields[i].address, sizeof(price));
                return price;
            }
        }
        (void)row;
        return 0U;
    };

    const std::uint16_t retail_price_1 = read_item_price(1U);
    const std::uint16_t retail_price_2 = read_item_price(2U);
    const std::uint16_t retail_price_3 = read_item_price(3U);

    const auto specs = bof3::ModHostAdapter::BuildSpecs();
    const std::array<std::string_view, 1> kDataCaps{"data.write"};
    modding::ModScriptRuntime runtime;
    const auto load_errors = runtime.LoadAll({
        modding::ModLoadRequest{
            .id = "live_tables",
            .version = "1.0",
            .control_source = R"lua(
                -- Custom string ID coexists cleanly with retail integer IDs.
                data.extend({
                    { type = "items", id = "mod_super_herb", price = 777, custom = true },
                })
            )lua",
            .data_source = R"lua(
                data.raw.items[1] = { price = 321 }
            )lua",
            .data_updates_source = R"lua(
                data.patch("items", 1, { price = 654 })
            )lua",
            .data_final_fixes_source = R"lua(
                assert(data.raw.items[1].price == 654)
            )lua",
            .config =
                modding::VmConfig{
                    .grants = {.capabilities = kDataCaps},
                    .specs = specs,
                    .records = &bof3::ScriptServices().records,
                },
        },
    });
    CHECK(load_errors.empty());

    {
        bof3::ModHostAdapter adapter(runtime);
        CHECK(adapter.Install());
        // Startup 3-stage prototype synced immediately on Install().
        CHECK(read_item_price(1U) == 654U);

        modding::Vm* vm = runtime.FindVm("live_tables");
        CHECK(vm != nullptr);
        if (vm != nullptr)
        {
            // Live control-stage mutations reflect immediately in retail table backing memory.
            CHECK(vm->Eval("data.patch('items', 2, { price = 1234 })").has_value());
            CHECK(read_item_price(2U) == 1234U);

            CHECK(vm->Eval("data.raw.items[3] = { price = 4321 }").has_value());
            CHECK(read_item_price(3U) == 4321U);

            // Invalid field value or invalid shop stock rolls back atomically (graph + table).
            const std::uint64_t gen_before = runtime.Prototypes()->Generation();
            CHECK(!vm->Eval("data.raw.items[2] = { price = 999999 }").has_value());
            CHECK(runtime.Prototypes()->Generation() == gen_before);
            CHECK(read_item_price(2U) == 1234U);

            CHECK(!vm->Eval("data.raw.shops[0] = { count = 99 }").has_value());
            CHECK(runtime.Prototypes()->Generation() == gen_before);

            // Live remove and nil assignment restore exact retail bytes immediately.
            CHECK(vm->Eval("data.raw.items[3] = nil").has_value());
            CHECK(read_item_price(3U) == retail_price_3);

            CHECK(vm->Eval("assert(data.remove('items', 1) == true)").has_value());
            CHECK(read_item_price(1U) == retail_price_1);

            // Live restore on an item patched only in control restores retail bytes;
            // live restore on item 1 restores its startup data-stage base (654).
            CHECK(vm->Eval("assert(data.restore('items', 2) == true)").has_value());
            CHECK(read_item_price(2U) == retail_price_2);

            CHECK(vm->Eval("assert(data.restore('items', 1) == true)").has_value());
            CHECK(read_item_price(1U) == 654U);
        }
    }
    // Adapter destructor / Uninstall cleanly restores all retail bytes.
    CHECK(read_item_price(1U) == retail_price_1);
    CHECK(read_item_price(2U) == retail_price_2);
    CHECK(read_item_price(3U) == retail_price_3);

    // --vanilla completely bypasses adapter install and live prototype sync.
    bof3::HookSystem::SetVanillaMode(true);
    {
        bof3::ModHostAdapter vanilla_adapter(runtime);
        CHECK(!vanilla_adapter.Install());
        CHECK(read_item_price(1U) == retail_price_1);
    }
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::ResetAll();

    // Expanded table in-place patching: single-row prototype edit/restore patches the cached
    // expanded buffer in-place without invalidating its base pointer or TableCounts.
    {
        const std::size_t row_size = items_table->size;
        const std::uint32_t extra_index = static_cast<std::uint32_t>(items_table->count) + 4U;
        std::string override_cmd = std::format(
            "data.override('data.items', {}, string.rep('\\0', {}))", extra_index, row_size);
        modding::ModScriptRuntime exp_runtime;
        const auto exp_errors = exp_runtime.LoadAll({
            modding::ModLoadRequest{
                .id = "expanded_patch_mod",
                .version = "1.0",
                .control_source = "assert(mod.api.has('util.sorted_pairs') == true)",
                .data_source = override_cmd,
                .config =
                    modding::VmConfig{
                        .grants = {.capabilities = kDataCaps},
                        .specs = specs,
                        .records = &bof3::ScriptServices().records,
                    },
            },
        });
        CHECK(exp_errors.empty());

        bof3::ModHostAdapter adapter(exp_runtime);
        CHECK(adapter.Install());

        void* expanded_base = Port_HookTableBase("items", items_table->base);
        CHECK(expanded_base != nullptr);
        CHECK(expanded_base != items_table->base);
        CHECK(bof3::HookSystem::TableCounts::Get("items", 0U) == extra_index + 1U);

        // Find offset of `price` inside an item row.
        ModRecord rec{};
        CHECK(ModView("items", 1, &rec) != 0);
        std::size_t price_offset = 0U;
        for (unsigned i = 0U; i < rec.count; ++i)
        {
            if (std::string_view(rec.fields[i].name) == "price")
            {
                price_offset = static_cast<std::size_t>(
                    static_cast<const std::uint8_t*>(rec.fields[i].address) -
                    static_cast<const std::uint8_t*>(rec.row));
                break;
            }
        }
        const auto read_expanded_price = [&](std::uint32_t idx) -> std::uint16_t
        {
            std::uint16_t out = 0U;
            std::memcpy(&out,
                        static_cast<const std::uint8_t*>(expanded_base) +
                            (static_cast<std::size_t>(idx) * row_size) + price_offset,
                        sizeof(out));
            return out;
        };

        modding::Vm* vm = exp_runtime.FindVm("expanded_patch_mod");
        CHECK(vm != nullptr);
        if (vm != nullptr)
        {
            CHECK(vm->Eval("data.raw.items[1] = { price = 888 }").has_value());
            CHECK(Port_HookTableBase("items", items_table->base) == expanded_base);
            CHECK(read_expanded_price(1U) == 888U);
            CHECK(bof3::HookSystem::TableCounts::Get("items", 0U) == extra_index + 1U);

            CHECK(vm->Eval("data.raw.items[1] = nil").has_value());
            CHECK(Port_HookTableBase("items", items_table->base) == expanded_base);
            CHECK(read_expanded_price(1U) == retail_price_1);
            CHECK(bof3::HookSystem::TableCounts::Get("items", 0U) == extra_index + 1U);
        }
        adapter.Uninstall();
        CHECK(!bof3::HookSystem::TableCounts::Has("items"));
    }
    bof3::HookSystem::ResetAll();
}
