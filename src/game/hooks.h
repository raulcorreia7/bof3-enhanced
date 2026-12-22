#pragma once

#include "game/listener.h"

#include "api/hooks/bof3_hook_abi.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <cstdarg>
#include <cstdint>
#include <string_view>

namespace game
{

enum class HookSlot : std::uint8_t
{
    Gameplay = 0,
    Observer = 1,
    Mod = 2,
    Count = 3,
};

inline constexpr int kMaxHookFixId = 64;
inline constexpr int kMaxHookFeatureId = 64;
inline constexpr int kMaxHookFuncId = 32;
inline constexpr int kMaxScriptOpcode = 256;
inline constexpr int kHookFixItemRollback = 0;

void SetVanillaMode(bool vanilla) noexcept;
[[nodiscard]] bool IsVanillaMode() noexcept;

void SetItemRollbackFix(bool enabled) noexcept;
void SetHookFix(int fix_id, bool enabled) noexcept;
void SetModHookFix(int fix_id, bool enabled) noexcept;
void ClearAllHookFixes() noexcept;
void SetHookFeature(int feature_id, bool enabled) noexcept;
void SetModHookFeature(int feature_id, bool enabled) noexcept;
void ClearAllHookFeatures() noexcept;
void ClearModHookOverrides() noexcept;

using HookValueFn = std::int64_t (*)(int id, std::int64_t value, std::va_list context);
using HookEventFn = int (*)(int id, std::va_list context);
using HookFuncFn = int (*)(int id, std::int32_t* out_ret, std::va_list args);
using HookOverlayFn = void (*)();
using HookTableBaseFn = void* (*)(const char* name, const volatile void* default_base);
using HookCapFn = std::int64_t (*)(const char* name, std::int64_t default_val);
using HookOverlayDispatchFn = HookOverlayFn (*)(int overlay_id, HookOverlayFn fn);
using HookScriptOpcodeFn = int (*)(void* ctx, int op);
using HookEmiLoadEntryFn = int (*)(std::uint32_t load_arg, std::uint32_t first_word,
                                   std::uint32_t bytes_left);

void SetHookHandlers(HookValueFn value, HookEventFn event) noexcept;
void SetFieldCameraHost(machine::FieldCameraHost host) noexcept;
void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept;
void SetHookListener(HookSlot slot, IListener* listener) noexcept;
void SetHookFuncHandler(int func_id, HookFuncFn fn) noexcept;
void ClearAllHookFuncs() noexcept;

void SetHookTableBase(std::string_view name, void* base) noexcept;
void ClearHookTableBase(std::string_view name) noexcept;
void ClearAllHookTableBases() noexcept;
void SetHookTableBaseHandler(HookTableBaseFn fn) noexcept;

void SetHookTableCount(std::string_view name, std::uint32_t count) noexcept;
void ClearHookTableCount(std::string_view name) noexcept;
void ClearAllHookTableCounts() noexcept;
[[nodiscard]] std::uint32_t GetHookTableCount(std::string_view name,
                                              std::uint32_t default_count) noexcept;
[[nodiscard]] bool HasHookTableCount(std::string_view name) noexcept;

void SetHookCap(std::string_view name, std::int64_t value) noexcept;
void ClearHookCap(std::string_view name) noexcept;
void ClearAllHookCaps() noexcept;
[[nodiscard]] std::int64_t GetHookCap(std::string_view name, std::int64_t default_val) noexcept;
void VisitHookCaps(void* ctx,
                   void (*cb)(void* ctx, std::string_view name, std::int64_t value)) noexcept;
void SetHookCapHandler(HookCapFn fn) noexcept;

void SetHookOverlayDispatchHandler(HookOverlayDispatchFn fn) noexcept;
void RegisterOverlayReplacement(int overlay_id, HookOverlayFn target,
                                HookOverlayFn replacement) noexcept;
void ClearAllOverlayHooks() noexcept;

void RegisterScriptOpcode(int op, HookScriptOpcodeFn fn) noexcept;
void SetHookScriptOpcodeHandler(HookScriptOpcodeFn fn) noexcept;
void ClearAllScriptOpcodeHooks() noexcept;

void SetHookEmiLoadEntryHandler(HookEmiLoadEntryFn fn) noexcept;
void ClearHookEmiLoadEntryHandler() noexcept;
void ClearBattleSpawnBinding() noexcept;

void ClearAllUnblockHooks() noexcept;
[[nodiscard]] const machine::NativeHookSeamOps& NativeHookBindings() noexcept;

[[nodiscard]] std::uint64_t RegisterGenericHook(const Bof3HookRegistration& registration) noexcept;
bool UnregisterGenericHook(std::uint64_t handle) noexcept;
void ClearAllGenericHooks() noexcept;
[[nodiscard]] bool HasGenericHooks() noexcept;
Bof3HookResult DispatchGenericHook(const Bof3HookEvent& event, Bof3HookPayload& payload) noexcept;
[[nodiscard]] Bof3HookRegistryApi GenericHookRegistryApi() noexcept;

struct TextCell;

struct TextRequest
{
    int family;
    int group;
    int slot;
    int area;
};

struct TextPosition
{
    int x;
    int y;
    int glyph;
    int style;
    int palette;
    int layer;
};

class TextPresentation
{
public:
    virtual ~TextPresentation() = default;
    virtual void Observe(const std::uint8_t* source, TextRequest request) = 0;
    [[nodiscard]] virtual const TextCell* Find(const std::uint8_t* source, int style) const = 0;
    [[nodiscard]] virtual int Right(int y, int style) const = 0;
    virtual bool Draw(const TextCell& cell, TextPosition position) = 0;
};

void SetTextPresentation(TextPresentation* presentation) noexcept;
}
