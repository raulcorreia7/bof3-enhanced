#pragma once

#include "engine/hud_layout.h"

namespace ui
{

[[nodiscard]] runtime::ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept;

} // namespace ui
