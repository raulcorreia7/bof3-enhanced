#pragma once

#include "platform/input/touch_pad.h"

#include <memory>

namespace platform
{

class IOverlayHooks;

[[nodiscard]] std::unique_ptr<IOverlayHooks> MakeTouchOverlay(const TouchPadController& pad);

} // namespace platform
