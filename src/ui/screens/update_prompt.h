#pragma once

#include "ui/screens/overlay.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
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

enum class UpdateBannerPhase : std::uint8_t
{
    Hidden = 0,
    Visible,
    Dismissed,
};

struct UpdatePromptState
{
    UpdateBannerPhase phase = UpdateBannerPhase::Hidden;
    int focused = 0;
    int hovered = -1;
    runtime::UpdatePromptInfo info;
    std::vector<ui::Rect> button_rects;

    [[nodiscard]] bool IsVisible() const noexcept { return phase == UpdateBannerPhase::Visible; }

    [[nodiscard]] bool IsDismissed() const noexcept
    {
        return phase == UpdateBannerPhase::Dismissed;
    }

    void Show(runtime::UpdatePromptInfo next) noexcept
    {
        info = std::move(next);
        phase = UpdateBannerPhase::Visible;
        focused = 0;
        hovered = -1;
    }

    void Dismiss() noexcept
    {
        phase = UpdateBannerPhase::Dismissed;
        hovered = -1;
    }

    void Hide() noexcept
    {
        phase = UpdateBannerPhase::Hidden;
        hovered = -1;
    }
};

[[nodiscard]] std::string_view UpdatePromptChoiceLabel(UpdatePromptChoice choice) noexcept;
[[nodiscard]] UpdatePromptChoice ApplyUpdatePromptChoice(runtime::OverlayState& ov,
                                                         UpdatePromptChoice choice);
void PollUpdatePrompt(runtime::OverlayState& ov);
void DrawUpdatePromptBanner(runtime::OverlayState& ov, const ui::UIFrame& frame,
                            const ui::UITheme& theme);
[[nodiscard]] bool HandleUpdatePromptEvent(runtime::OverlayState& ov, const SDL_Event& event);

} // namespace ui::detail
