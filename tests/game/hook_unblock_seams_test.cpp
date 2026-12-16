#include "game/hooks.h"

#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <string_view>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Port_HookTableBase(const char* name, const volatile void* default_base);
    std::int64_t Port_HookCap(const char* name, std::int64_t default_val);
    game::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, game::HookOverlayFn fn);
    int Port_HookScriptOpcode(void* ctx, int op);
    int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                             std::uint32_t bytes_left);
    std::uint32_t Port_HookEmiSlotLba(std::uint32_t emi_id, std::uint32_t default_lba);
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

    game::SetHookTableBase("items", &expanded_items);
    Check(Port_HookTableBase("items", &retail_items) == &expanded_items);

    game::SetHookTableBase("custom_mod_table", &custom_table);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &custom_table);

    game::SetHookTableBaseHandler(&DynamicTableBase);
    Check(Port_HookTableBase("spells", &retail_spells) != &retail_spells);

    // --vanilla strictly bypasses all table-base redirects
    game::SetVanillaMode(true);
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    Check(Port_HookTableBase("spells", &retail_spells) == &retail_spells);
    Check(Port_HookTableBase("custom_mod_table", &retail_items) == &retail_items);

    game::SetVanillaMode(false);
    game::ClearHookTableBase("items");
    Check(Port_HookTableBase("items", &retail_items) == &retail_items);
    game::ClearAllUnblockHooks();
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
    Check(ops.set_emi_slot_lba != nullptr && ops.clear_emi_slot_lbas != nullptr);
    Check(ops.register_symbol_override != nullptr && ops.unregister_symbol_override != nullptr &&
          ops.clear_symbol_overrides != nullptr);
    ops.set_emi_slot_lba(77U, 0x100020U);
    Check(Port_HookEmiSlotLba(77U, 0x1234U) == 0x100020U);
    Check(Port_HookEmiSlotLba(78U, 0x1234U) == 0x1234U);
    ops.clear_emi_slot_lbas();
    Check(Port_HookEmiSlotLba(77U, 0x1234U) == 0x1234U);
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
    modding::v1::CModRuntime runtime;
    const std::array<modding::v1::HookSpec, 1> specs{
        modding::v1::HookSpec{
            .api = "emi.load_entry",
            .kind = modding::v1::HookKind::Event,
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

} // namespace

int main()
{
    TestTableBaseAndVanillaBypass();
    TestCapAndVanillaBypass();
    TestOverlayDispatchAndVanillaBypass();
    TestScriptOpcodeAndVanillaBypass();
    TestEmiLoadEntryAndVanillaBypass();
    TestLuauVmCapAndOpcodeSeams();
    return 0;
}
