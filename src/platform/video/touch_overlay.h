#pragma once

#include "platform/input/touch_pad.h"

#include <memory>

namespace platform::gfx
{

class IOverlayHooks;

[[nodiscard]] std::unique_ptr<IOverlayHooks> MakeTouchOverlay(const input::TouchPadController& pad);

} // namespace platform::gfx
