#pragma once

#include "engine/hud_layout.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"

namespace ui
{

[[nodiscard]] runtime::ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept;

// Draws subtle atmospheric chrome (gradient + 1px brass seam + optional vignette banner)
// strictly inside the left/right pillarbox gaps outside frame.game. Zero pixels touch frame.game.
void DrawWidescreenGapFrame(const Canvas& canvas, const UIFrame& frame, const UITheme& theme,
                            const UITextureBank* textures, float alpha = 1.0F);

} // namespace ui
