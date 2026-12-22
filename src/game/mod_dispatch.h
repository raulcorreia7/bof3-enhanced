#pragma once

#include "mod/mod_api.h"

#include <cstdarg>
#include <cstdint>
#include <span>

namespace game
{

struct ModHookRange
{
    std::int64_t low;
    std::int64_t high;
};

bool SetModHost(const ModHost* host) noexcept;
[[nodiscard]] const ModHost* InstalledModHost() noexcept;
[[nodiscard]] const ModHook* FindModHook(int id) noexcept;
[[nodiscard]] const ModHook* FindModFunc(int id) noexcept;
[[nodiscard]] const ModHook* FindModFix(int id) noexcept;
[[nodiscard]] const ModHook* FindModFeature(int id) noexcept;
[[nodiscard]] ModHookRange ResolveModHookRange(const ModHook& hook,
                                               std::span<const std::int64_t> args) noexcept;
[[nodiscard]] bool UnpackModHookArgs(const ModHook& hook, std::va_list args,
                                     std::span<std::int64_t> out,
                                     std::uint8_t* out_count = nullptr) noexcept;
std::int64_t ModHookValue(int id, std::int64_t value, std::va_list context);
int ModHookEvent(int id, std::va_list context);
int ModHookFuncCall(int id, std::int32_t* out_ret, std::va_list args);
void* ModHookTableBase(const char* name, const volatile void* default_base);
std::int64_t ModHookCap(const char* name, std::int64_t default_val);
ModOverlayFn ModHookOverlayDispatch(int overlay_id, ModOverlayFn fn);
int ModHookScriptOpcode(void* ctx, int op);
int ModHookEmiLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);
void ApplyModToggles() noexcept;
void ReapplyModHost() noexcept;

}
