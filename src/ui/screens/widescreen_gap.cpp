#include "ui/screens/widescreen_gap.h"

#include "engine/hud_layout.h"

namespace ui
{

runtime::ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept
{
    if (const auto active = runtime::ActiveWidescreenHUDLayout())
    {
        return active->ResolveForAspect(aspect);
    }
    static const runtime::WidescreenHUDLayout s_default =
        runtime::WidescreenHUDLayout::MakeDefault();
    return s_default.ResolveForAspect(aspect);
}

} // namespace ui
