#pragma once

#include "engine/platform/api/events.h"

#include <cstdint>

namespace platform::detail
{

[[nodiscard]] std::uint16_t MapKeyMod(std::uint16_t mod) noexcept;
[[nodiscard]] int ToSdlScanCode(ScanCode sc) noexcept;
[[nodiscard]] int ToSdlGamepadButton(GamepadButton button) noexcept;
// Translates an SDL_Event pointer (passed opaquely to keep SDL3 out of headers).
[[nodiscard]] HostEvent TranslateEvent(const void* sdl_event) noexcept;

} // namespace platform::detail
