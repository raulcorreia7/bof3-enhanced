#pragma once

#include "mod/mod_api_v1.h"

#include <cstdarg>
#include <cstdint>

namespace game
{

bool SetModHost(const ModHost* host) noexcept;
[[nodiscard]] const ModHost* InstalledModHost() noexcept;
[[nodiscard]] const ModHook* FindModHook(int id) noexcept;
[[nodiscard]] const ModHook* FindModFunc(int id) noexcept;
[[nodiscard]] const ModHook* FindModFix(int id) noexcept;
[[nodiscard]] const ModHook* FindModFeature(int id) noexcept;
std::int64_t ModHookValue(int id, std::int64_t value, std::va_list context);
int ModHookEvent(int id, std::va_list context);
int ModHookFuncCall(int id, std::int32_t* out_ret, std::va_list args);
void ApplyModToggles() noexcept;
void ReapplyModHost() noexcept;

}
