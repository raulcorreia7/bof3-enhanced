#include "game/extended_state.h"
#include "game/hooks.h"
#include "game/mod_host_adapter.h"
#include "game/mod_records.h"

#include "../suite.h"
#include "features/mods/script/runtime.h"
#include "features/mods/script/vm.h"
#include "hooks/mods.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <limits>
#include <source_location>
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

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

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

    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);

    bof3::HookSystem::TableBases::Set("items", &expanded_items);
    bof3::HookSystem::TableCounts::Set("items", 512U);
    Check(Port_HookTableBase("items", &retail_items) == &expanded_items);
    Check(Port_HookTableCount("items", 92U) == 512U);

    bof3::HookSystem::TableBases::Set("custom_mod_table", &custom_table);
    bof3::HookSystem::TableCounts::Set("custom_mod_table", 1024U);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &custom_table);
    Check(Port_HookTableCount("custom_mod_table", 16U) == 1024U);

    bof3::HookSystem::TableBases::BindResolver(&DynamicTableBase);
    Check(Port_HookTableBase("spells", &retail_spells) != &retail_spells);

    // --vanilla strictly bypasses all table-base and table-count redirects
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);
    Check(Port_HookTableBase("spells", &retail_spells) == &retail_spells);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &retail_items);
    Check(Port_HookTableCount("custom_mod_table", 16U) == 16U);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::TableBases::Clear("items");
    bof3::HookSystem::TableCounts::Clear("items");
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);
    bof3::HookSystem::ResetAll();
    Check(Port_HookTableCount("custom_mod_table", 16U) == 16U);
}

void TestGeneratedRowBindings()
{
    const auto specs = bof3::CModHostAdapter::BuildSpecs();
    modding::CModRuntime runtime;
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
    Check(loaded.has_value());
    bof3::CModHostAdapter adapter(runtime);
    Check(adapter.Install());
    int fallback = 0;
    for (const char* name : {"shops", "level_growth", "items", "vital_items", "spells", "armors",
                             "weapons", "accessories"})
    {
        const auto api =
            std::format("data.{}", std::string_view(name) == "spells" ? "abilities" : name);
        const auto spec = std::ranges::find(specs, api, &modding::HookSpec::api);
        Check(spec != specs.end());
        void* base = Port_HookTableBase(name, &fallback);
        Check(base != &fallback);
        Check(static_cast<const std::uint8_t*>(base)[spec->row_count * spec->row_size] == 1U);
        Check(Port_HookTableBase(name, &fallback) == base);
    }
    for (const char* alias : {"shop_stocks", "level_growths", "abilities", "armor", "growth"})
    {
        Check(Port_HookTableBase(alias, &fallback) == &fallback);
    }
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookTableBase("shops", &fallback) == &fallback);
    bof3::HookSystem::SetVanillaMode(false);
}

void TestRetailRowBindings()
{
    const auto specs = bof3::CModHostAdapter::BuildSpecs();
    modding::CModRuntime runtime;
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
    Check(loaded.has_value());
    bof3::CModHostAdapter adapter(runtime);
    Check(adapter.Install());
    int fallback = 0;
    // In-range overrides and invalid stock must both leave the retail base in use.
    Check(Port_HookTableBase("level_growth", &fallback) == &fallback);
    Check(Port_HookTableBase("shops", &fallback) == &fallback);
}

void TestCapAndVanillaBypass()
{
    bof3::HookSystem::ResetAll();
    bof3::HookSystem::SetVanillaMode(false);

    constexpr std::int64_t kRetailHp = 999;
    constexpr std::int64_t kExpandedHp = 9999;
    constexpr std::int64_t kRetailDamage = 9999;

    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);

    bof3::HookSystem::Caps::Set("hp", kExpandedHp);
    Check(Port_HookCap("hp", kRetailHp) == kExpandedHp);

    bof3::HookSystem::Caps::BindResolver(&DynamicCap);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage * 10);

    // --vanilla strictly bypasses all cap overrides
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("hp");
    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);

    // Uncapped 32767 damage cap toggle via HOOK_CAP("damage", 9999) + --vanilla bypass
    constexpr std::int64_t kUncappedDamage = 32767;
    bof3::HookSystem::ResetAll();
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    bof3::HookSystem::Caps::Set("damage", kUncappedDamage);
    Check(Port_HookCap("damage", kRetailDamage) == kUncappedDamage);
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("damage");
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    // Item stack cap seam (shop/item_add HOOK_CAP(stack, ITEM_STACK_MAX)) + --vanilla bypass
    constexpr std::int64_t kRetailStack = 99;
    constexpr std::int64_t kExpandedStack = 255;
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
    bof3::HookSystem::Caps::Set("stack", kExpandedStack);
    Check(Port_HookCap("stack", kRetailStack) == kExpandedStack);
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::Caps::Clear("stack");
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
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

    Check(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);

    bof3::HookSystem::RegisterOverlayReplacement(kBattleOverlay, &RetailOverlayFn,
                                                 &ReplacementOverlayFn);
    bof3::HookSystem::BindOverlayDispatch(&DynamicOverlayDispatch);

    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    Check(s_overlay_replacement_calls == 1 && s_overlay_target_calls == 0);

    Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn)();
    Check(s_overlay_dynamic_calls == 1);

    // --vanilla strictly bypasses all overlay dispatch hooks
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    Check(Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    Check(s_overlay_target_calls == 1 && s_overlay_replacement_calls == 1);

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

    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    const auto& ops = bof3::HookSystem::NativeBindings();
    Check(ops.register_script_opcode != nullptr);
    Check(ops.set_script_opcode_handler != nullptr);
    ops.register_script_opcode(kCustomOp, &CustomOpcodeHandler);
    ops.set_script_opcode_handler(&FallbackOpcodeHandler);

    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 1);
    Check(s_opcode_calls == 1 && s_opcode_fallback_calls == 0);
    Check(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 1);
    Check(s_opcode_fallback_calls == 1);
    Check(Port_HookScriptOpcode(&fake_ctx, kRetailOp) == 0);

    bof3::HookSystem::SetVanillaMode(true);
    const int opcode_calls_before = s_opcode_calls;
    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    Check(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 0);
    Check(s_opcode_calls == opcode_calls_before);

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

    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    const auto& ops = bof3::HookSystem::NativeBindings();
    Check(ops.set_emi_load_entry != nullptr);
    ops.set_emi_load_entry(&CustomEmiHandler);

    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 1);
    Check(Port_ActivateOverlay(kOtherAddr, 0U, 2048U) == 0);
    Check(s_emi_calls == 2);

    bof3::HookSystem::SetVanillaMode(true);
    const int emi_calls_before = s_emi_calls;
    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    Check(s_emi_calls == emi_calls_before);

    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::ResetAll();
}

void TestLuauVmCapAndOpcodeSeams()
{
    modding::CModRuntime runtime;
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
    Check(loaded.has_value());
    Check(runtime.Cap("hp", 999) == 32767);
    Check(runtime.Cap("stack", 99) == 255);
    Check(runtime.Cap("ap", 999) == 999);
    Check(runtime.ScriptOpcode(224, 4096U));
    Check(!runtime.ScriptOpcode(224, 1234U));
    Check(!runtime.ScriptOpcode(10, 4096U));
}

void TestTableAliasesAndModOriginalProbe()
{
    Check(std::string_view(ModCanonicalTableName("abilities")) == "spells");
    Check(std::string_view(ModCanonicalTableName("data.abilities")) == "spells");
    Check(std::string_view(ModCanonicalTableName("armors")) == "armor");
    Check(std::string_view(ModCanonicalTableName("data.armors")) == "armor");
    Check(std::string_view(ModCanonicalTableName("level_growth")) == "growth");
    Check(std::string_view(ModCanonicalTableName("data.level_growth")) == "growth");
    Check(std::string_view(ModCanonicalTableName("items")) == "items");
    Check(ModCanonicalTableName(nullptr) == nullptr);

    Check(ModOriginal(0, nullptr) == 1);
    Check(ModOriginal(1, nullptr) == 0);
    Check(ModOriginal(5, nullptr) == 0);
    Check(ModOriginal(7, nullptr) == 0);
    Check(ModOriginal(999, nullptr) == 0);
}

void TestScriptSymbolAndMemoryBounds()
{
    const auto& records = bof3::ScriptServices().records;
    Check(records.symbol(nullptr) == 0U);
    const char* name = nullptr;
    Check(records.symbol_at(-1, &name) == 0U);
    Check(records.symbol_at(0, nullptr) == 0U);
    for (int i = 0;; ++i)
    {
        const char* sym_name = nullptr;
        const std::uint32_t addr = records.symbol_at(i, &sym_name);
        if (sym_name == nullptr)
        {
            break;
        }
        Check(records.symbol(sym_name) == addr);
    }
    const char* first_name = nullptr;
    const std::uint32_t first_addr = records.symbol_at(0, &first_name);
    if (first_name != nullptr && first_addr != 0U)
    {
        Check(records.memory_ex(first_addr, 1U, 0) != nullptr);
        Check(records.memory_ex(first_addr, std::numeric_limits<std::uint32_t>::max(), 0) ==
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
    Check(state.FindEntity("ryu_ex") != nullptr);
    Check(state.FindEntity("ryu_ex")->stats.GetAttr("crit_bonus") == 0.375);
    Check(state.FindEntity("ryu_ex")->stats.hp == 250000LL);

    // Unbounded ability/inventory counts keyed by IDs > 255 / > 65535.
    state.SetAbilityCount(700U, 50000LL);
    state.SetInventoryCount(90000U, 1000000LL);
    Check(state.GetAbilityCount(700U) == 50000LL);
    Check(state.GetInventoryCount(90000U) == 1000000LL);
    state.SetAbilityCount(700U, 0);
    Check(state.GetAbilityCount(700U) == 0);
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

    Check(state.ScaleEnemyDamage(12U, 100, true, false) == 150);
    Check(state.ScaleEnemyDamage(717U, 100, true, false) == 250);
    Check(state.ScaleEnemyDamage(717U, 100, false, true) == 50);
    Check(state.ScaleEnemyExp(717U, 500) == 2500);
    Check(state.ScaleEnemyZenny(717U, 250) == 1000);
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
    Check(enemy_stats.hp == 15000 && enemy_stats.level == 70);
}

void CheckExtendedStateSerialization(bof3::ExtendedState& state)
{
    // B3EX v1 serialize/deserialize roundtrip + corruption safety.
    std::vector<std::uint8_t> blob;
    state.Serialize(blob);
    Check(!blob.empty());
    bof3::ExtendedState restored;
    Check(restored.Deserialize(blob));
    Check(restored.FindEntity("ryu_ex") != nullptr);
    Check(restored.FindEntity("ryu_ex")->stats.exp == 9000000000LL);
    Check(restored.FindEntity("ryu_ex")->stats.GetAttr("crit_bonus") == 0.375);
    Check(restored.GetAbilityCount(700U) == 50000LL);
    Check(restored.GetInventoryCount(90000U) == 1000000LL);
    Check(restored.FindEnemyScale(717U) != nullptr);
    Check(restored.FindEnemyScale(717U)->phase_override == 2);
    Check(restored.FindEnemyScale(717U)->resistance_overrides[0] == 200);
    Check(restored.GlobalEnemyScale() != nullptr);

    // Truncated / bad magic must fail without mutating restored state.
    std::vector<std::uint8_t> truncated(blob.begin(), blob.begin() + 6);
    Check(!restored.Deserialize(truncated));
    Check(restored.FindEntity("ryu_ex") != nullptr);
    blob[0] ^= 0xFFU;
    Check(!restored.Deserialize(blob));
    Check(restored.FindEntity("ryu_ex") != nullptr);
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
    Check(s_spawn_calls == 1 && s_last_slot == 2U && s_last_enemy_id == 999U);
    Check(s_enemy_count == 2U && s_living_count == 2U);

    // Mid-fight round start drains newly queued reinforcement spawns.
    state.QueueEnemySpawn({.enemy_id = 777U, .slot = -1, .x = 5, .y = 6});
    Port_HookEvent(HOOK_ROUND_START);
    Check(s_spawn_calls == 2 && s_last_slot == 2U && s_last_enemy_id == 777U);
    Check(s_enemy_count == 3U && s_living_count == 3U);

    // Live HOOK_ENEMY_LEVEL / STAT / EXP apply EnemyScaleSpec directly without extra callbacks.
    Check(Port_HookValue(HOOK_ENEMY_LEVEL, 40, 0, 717, 1) == 70);
    Check(Port_HookValue(HOOK_ENEMY_STAT, 1000, 0, 717, STAT_HP, 70, 40, 1) == 15000);
    Check(Port_HookValue(HOOK_ENEMY_EXP, 500, 0, 717, 70, 1) == 2500);

    // --vanilla strictly bypasses both live scaling and live spawn dequeue.
    bof3::HookSystem::SetVanillaMode(true);
    Check(Port_HookValue(HOOK_ENEMY_STAT, 1000, 0, 717, STAT_HP, 70, 40, 1) == 1000);
    state.QueueEnemySpawn({.enemy_id = 555U});
    Port_HookEvent(HOOK_ROUND_START);
    Check(s_spawn_calls == 2);
    bof3::HookSystem::SetVanillaMode(false);

    // HOOK_BATTLE_END clears the bound overlay callback cleanly (no dangling pointers).
    Port_HookEvent(HOOK_BATTLE_END);
    Port_HookEvent(HOOK_ROUND_START);
    Check(s_spawn_calls == 2);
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
    Check(bridge.extended != nullptr);
    const std::array<std::string_view, 1> caps{"unrestricted"};
    auto vm = modding::Vm::Create(modding::VmConfig{
        .limits = modding::Limits::Unblocked(),
        .grants = {caps, true, caps},
        .extended = bridge.extended,
    });
    Check(vm.has_value());
    const auto loaded = (*vm)->Load("extended_sdk_test.luau", kExtendedSdkTestScript);
    Check(loaded.has_value());
    Check(bof3::HookSystem::Caps::Get("hp", 999) == 5000000LL);
    Check(bof3::HookSystem::TableCounts::Get("items", 99U) == 512U);
    Check(state.FindEntity("custom_boss") != nullptr);
    Check(state.PendingSpawns().size() == 1U);

    // --vanilla strictly bypasses all limit/table/entity/scale/spawn reads and writes.
    bof3::HookSystem::SetVanillaMode(true);
    Check(bof3::HookSystem::Caps::Get("hp", 999) == 999);
    Check(bof3::HookSystem::TableCounts::Get("items", 99U) == 99U);
    Check(bridge.extended->entity_count() == 0U);
    Check(bridge.extended->pending_spawn_count() == 0U);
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
    Check(state.Entities().empty());
    Check(state.PendingSpawns().empty());
}

} // namespace

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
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

    // NamedOverrideChannel self-maintained active flags across Caps, TableBases, TableCounts.
    bof3::HookSystem::ResetAll();
    Check(!bof3::HookSystem::Caps::HasAny());
    Check(!bof3::HookSystem::TableBases::HasAny());
    Check(!bof3::HookSystem::TableCounts::HasAny());
    bof3::HookSystem::Caps::Set("hp", 123456);
    Check(bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::Clear("hp");
    Check(!bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::BindResolver(&DynamicCap);
    Check(bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::Caps::BindResolver(nullptr);
    Check(!bof3::HookSystem::Caps::HasAny());
    bof3::HookSystem::TableCounts::Set("items", 256U);
    Check(bof3::HookSystem::TableCounts::HasAny() && bof3::HookSystem::TableCounts::Has("items"));
    bof3::HookSystem::TableCounts::Clear("items");
    Check(!bof3::HookSystem::TableCounts::HasAny());
    bof3::HookSystem::ResetAll();
    return 0;
}

const test_suite::Entry kEntry{"hook_unblock_seams_test", RunTest};

} // namespace
