#pragma once

#include "platform/window/host_events.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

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
    ui::Rect card_rect{};
    std::vector<ui::Rect> button_rects;
    std::optional<std::uint64_t> active_finger;
    int finger_button = -1;
    float display_w = 0.0F;
    float display_h = 0.0F;

    [[nodiscard]] bool IsVisible() const noexcept { return phase == UpdateBannerPhase::Visible; }

    [[nodiscard]] bool IsDismissed() const noexcept
    {
        return phase == UpdateBannerPhase::Dismissed;
    }

    [[nodiscard]] bool ShouldPresent(const runtime::UpdatePromptInfo& next) const noexcept
    {
        if (!IsDismissed())
        {
            return true;
        }
        return next.user_initiated || next.latest_version != info.latest_version;
    }

    void Show(runtime::UpdatePromptInfo next) noexcept
    {
        info = std::move(next);
        phase = UpdateBannerPhase::Visible;
        focused = 0;
        hovered = -1;
        active_finger.reset();
        finger_button = -1;
    }

    void Dismiss() noexcept
    {
        phase = UpdateBannerPhase::Dismissed;
        hovered = -1;
        active_finger.reset();
        finger_button = -1;
    }

    void Hide() noexcept
    {
        phase = UpdateBannerPhase::Hidden;
        hovered = -1;
        active_finger.reset();
        finger_button = -1;
    }
};

[[nodiscard]] std::string_view UpdatePromptChoiceLabel(UpdatePromptChoice choice) noexcept;
[[nodiscard]] UpdatePromptChoice ApplyUpdatePromptChoice(runtime::OverlayState& ov,
                                                         UpdatePromptChoice choice);
void FocusUpdatePrompt(runtime::OverlayState& ov) noexcept;
void ReleaseUpdatePromptFocus(runtime::OverlayState& ov) noexcept;
void PollUpdatePrompt(runtime::OverlayState& ov);
void DrawUpdatePromptBanner(runtime::OverlayState& ov, const ui::UIFrame& frame,
                            const ui::UITheme& theme);
[[nodiscard]] bool HandleUpdatePromptEvent(runtime::OverlayState& ov,
                                           const platform::HostEvent& event);

} // namespace ui::detail
