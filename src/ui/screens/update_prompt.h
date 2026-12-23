#pragma once

#include "ui/screens/overlay.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

union SDL_Event;

namespace runtime
{
struct OverlayState;
}

namespace ui::detail
{

enum class UpdatePromptChoice : std::uint8_t
{
    None = 0,
    UpdateNow,
    ApplyOnNextLaunch,
    SkipVersion,
    Later,
};

inline constexpr std::array<UpdatePromptChoice, 4> kUpdatePromptChoices = {
    UpdatePromptChoice::UpdateNow,
    UpdatePromptChoice::ApplyOnNextLaunch,
    UpdatePromptChoice::SkipVersion,
    UpdatePromptChoice::Later,
};

struct UpdatePromptState
{
    bool visible = false;
    bool dismissed = false;
    int focused = 0;
    int hovered = -1;
    runtime::UpdatePromptInfo info;
    std::vector<ui::Rect> button_rects;
};

[[nodiscard]] std::string_view UpdatePromptChoiceLabel(UpdatePromptChoice choice) noexcept;
[[nodiscard]] UpdatePromptChoice ApplyUpdatePromptChoice(runtime::OverlayState& ov,
                                                         UpdatePromptChoice choice);
void PollUpdatePrompt(runtime::OverlayState& ov);
void DrawUpdatePromptBanner(runtime::OverlayState& ov, const ui::UIFrame& frame,
                            const ui::UITheme& theme);
[[nodiscard]] bool HandleUpdatePromptEvent(runtime::OverlayState& ov, const SDL_Event& event);

} // namespace ui::detail
