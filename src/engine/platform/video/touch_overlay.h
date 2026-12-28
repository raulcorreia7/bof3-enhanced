#pragma once

#include <memory>

namespace platform::input
{
class TouchPadController;
} // namespace platform::input

namespace platform::gfx
{

class IOverlayHooks;

[[nodiscard]] std::unique_ptr<IOverlayHooks> MakeTouchOverlay(const input::TouchPadController& pad);

} // namespace platform::gfx
