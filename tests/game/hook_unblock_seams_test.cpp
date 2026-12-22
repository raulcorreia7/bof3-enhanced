#include "game/hooks.h"
#include "game/mod_host_adapter.h"
#include "game/mod_records.h"

#include "features/mods/script/runtime.h"
#include "features/mods/script/vm.h"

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

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Port_HookTableBase(const char* name, const volatile void* default_base);
    std::uint32_t Port_HookTableCount(const char* name, std::uint32_t default_count);
    std::int64_t Port_HookCap(const char* name, std::int64_t default_val);
    game::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, game::HookOverlayFn fn);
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

game::HookOverlayFn DynamicOverlayDispatch(int overlay_id, game::HookOverlayFn fn)
{
    constexpr int kSpecialOverlayId = 77;
    return overlay_id == kSpecialOverlayId ? &DynamicOverlayFn : fn;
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
    game::ClearAllUnblockHooks();
    game::SetVanillaMode(false);

    int retail_items = 1;
    int expanded_items = 2;
    int retail_spells = 3;
    int custom_table = 4;

    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);

    game::SetHookTableBase("items", &expanded_items);
    game::SetHookTableCount("items", 512U);
    Check(Port_HookTableBase("items", &retail_items) == &expanded_items);
    Check(Port_HookTableCount("items", 92U) == 512U);

    game::SetHookTableBase("custom_mod_table", &custom_table);
    game::SetHookTableCount("custom_mod_table", 1024U);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &custom_table);
    Check(Port_HookTableCount("custom_mod_table", 16U) == 1024U);

    game::SetHookTableBaseHandler(&DynamicTableBase);
    Check(Port_HookTableBase("spells", &retail_spells) != &retail_spells);

    // --vanilla strictly bypasses all table-base and table-count redirects
    game::SetVanillaMode(true);
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);
    Check(Port_HookTableBase("spells", &retail_spells) == &retail_spells);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &retail_items);
    Check(Port_HookTableCount("custom_mod_table", 16U) == 16U);

    game::SetVanillaMode(false);
    game::ClearHookTableBase("items");
    game::ClearHookTableCount("items");
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableCount("items", 92U) == 92U);
    game::ClearAllUnblockHooks();
    Check(Port_HookTableCount("custom_mod_table", 16U) == 16U);
}

void TestGeneratedRowBindings()
{
    const auto specs = game::CModHostAdapter::BuildSpecs();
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
    game::CModHostAdapter adapter(runtime);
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
    game::SetVanillaMode(true);
    Check(Port_HookTableBase("shops", &fallback) == &fallback);
    game::SetVanillaMode(false);
}

void TestRetailRowBindings()
{
    const auto specs = game::CModHostAdapter::BuildSpecs();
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
        .config = {.specs = specs, .records = &game::ScriptServices().records},
    });
    Check(loaded.has_value());
    game::CModHostAdapter adapter(runtime);
    Check(adapter.Install());
    int fallback = 0;
    // In-range overrides and invalid stock must both leave the retail base in use.
    Check(Port_HookTableBase("level_growth", &fallback) == &fallback);
    Check(Port_HookTableBase("shops", &fallback) == &fallback);
}

void TestCapAndVanillaBypass()
{
    game::ClearAllUnblockHooks();
    game::SetVanillaMode(false);

    constexpr std::int64_t kRetailHp = 999;
    constexpr std::int64_t kExpandedHp = 9999;
    constexpr std::int64_t kRetailDamage = 9999;

    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);

    game::SetHookCap("hp", kExpandedHp);
    Check(Port_HookCap("hp", kRetailHp) == kExpandedHp);

    game::SetHookCapHandler(&DynamicCap);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage * 10);

    // --vanilla strictly bypasses all cap overrides
    game::SetVanillaMode(true);
    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    game::SetVanillaMode(false);
    game::ClearHookCap("hp");
    Check(Port_HookCap("hp", kRetailHp) == kRetailHp);

    // Uncapped 32767 damage cap toggle via HOOK_CAP("damage", 9999) + --vanilla bypass
    constexpr std::int64_t kUncappedDamage = 32767;
    game::ClearAllUnblockHooks();
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    game::SetHookCap("damage", kUncappedDamage);
    Check(Port_HookCap("damage", kRetailDamage) == kUncappedDamage);
    game::SetVanillaMode(true);
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);
    game::SetVanillaMode(false);
    game::ClearHookCap("damage");
    Check(Port_HookCap("damage", kRetailDamage) == kRetailDamage);

    // Item stack cap seam (shop/item_add HOOK_CAP(stack, ITEM_STACK_MAX)) + --vanilla bypass
    constexpr std::int64_t kRetailStack = 99;
    constexpr std::int64_t kExpandedStack = 255;
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
    game::SetHookCap("stack", kExpandedStack);
    Check(Port_HookCap("stack", kRetailStack) == kExpandedStack);
    game::SetVanillaMode(true);
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
    game::SetVanillaMode(false);
    game::ClearHookCap("stack");
    Check(Port_HookCap("stack", kRetailStack) == kRetailStack);
    game::ClearAllUnblockHooks();
}

void TestOverlayDispatchAndVanillaBypass()
{
    game::ClearAllUnblockHooks();
    game::SetVanillaMode(false);

    constexpr int kBattleOverlay = 12;
    constexpr int kSpecialOverlay = 77;
    s_overlay_target_calls = 0;
    s_overlay_replacement_calls = 0;
    s_overlay_dynamic_calls = 0;

    Check(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);

    game::RegisterOverlayReplacement(kBattleOverlay, &RetailOverlayFn, &ReplacementOverlayFn);
    game::SetHookOverlayDispatchHandler(&DynamicOverlayDispatch);

    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    Check(s_overlay_replacement_calls == 1 && s_overlay_target_calls == 0);

    Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn)();
    Check(s_overlay_dynamic_calls == 1);

    // --vanilla strictly bypasses all overlay dispatch hooks
    game::SetVanillaMode(true);
    Check(Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    Check(Port_HookOverlayDispatch(kSpecialOverlay, &RetailOverlayFn) == &RetailOverlayFn);
    Port_HookOverlayDispatch(kBattleOverlay, &RetailOverlayFn)();
    Check(s_overlay_target_calls == 1 && s_overlay_replacement_calls == 1);

    game::SetVanillaMode(false);
    game::ClearAllUnblockHooks();
}

void TestScriptOpcodeAndVanillaBypass()
{
    game::ClearAllUnblockHooks();
    game::SetVanillaMode(false);

    constexpr int kCustomOp = 0xE1;
    constexpr int kFallbackOp = 0xE2;
    constexpr int kRetailOp = 0x10;
    int fake_ctx = 123;
    s_opcode_calls = 0;
    s_opcode_fallback_calls = 0;

    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    const auto& ops = game::NativeHookBindings();
    Check(ops.register_script_opcode != nullptr);
    Check(ops.set_script_opcode_handler != nullptr);
    ops.register_script_opcode(kCustomOp, &CustomOpcodeHandler);
    ops.set_script_opcode_handler(&FallbackOpcodeHandler);

    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 1);
    Check(s_opcode_calls == 1 && s_opcode_fallback_calls == 0);
    Check(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 1);
    Check(s_opcode_fallback_calls == 1);
    Check(Port_HookScriptOpcode(&fake_ctx, kRetailOp) == 0);

    game::SetVanillaMode(true);
    const int opcode_calls_before = s_opcode_calls;
    Check(Port_HookScriptOpcode(&fake_ctx, kCustomOp) == 0);
    Check(Port_HookScriptOpcode(&fake_ctx, kFallbackOp) == 0);
    Check(s_opcode_calls == opcode_calls_before);

    game::SetVanillaMode(false);
    game::ClearAllUnblockHooks();
}

void TestEmiLoadEntryAndVanillaBypass()
{
    game::ClearAllUnblockHooks();
    game::SetVanillaMode(false);

    constexpr std::uint32_t kInterceptAddr = 0x80120000U;
    constexpr std::uint32_t kOtherAddr = 0x80130000U;
    s_emi_calls = 0;

    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    const auto& ops = game::NativeHookBindings();
    Check(ops.set_emi_load_entry != nullptr);
    ops.set_emi_load_entry(&CustomEmiHandler);

    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 1);
    Check(Port_ActivateOverlay(kOtherAddr, 0U, 2048U) == 0);
    Check(s_emi_calls == 2);

    game::SetVanillaMode(true);
    const int emi_calls_before = s_emi_calls;
    Check(Port_ActivateOverlay(kInterceptAddr, 0U, 2048U) == 0);
    Check(s_emi_calls == emi_calls_before);

    game::SetVanillaMode(false);
    game::ClearAllUnblockHooks();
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
    const auto& records = game::ScriptServices().records;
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

} // namespace

int main()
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
    return 0;
}
