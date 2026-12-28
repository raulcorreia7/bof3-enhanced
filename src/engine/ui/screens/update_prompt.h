#pragma once

#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace platform
{
struct HostEvent;
} // namespace platform

namespace ui
{
struct OverlayState;
class Canvas;
struct UITheme;
} // namespace ui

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
    ui::UpdatePromptInfo info;
    ui::Rect card_rect{};
    std::vector<ui::Rect> button_rects;
    std::vector<UpdatePromptChoice> choices;
    std::optional<std::uint64_t> active_finger;
    int finger_button = -1;
    float display_w = 0.0F;
    float display_h = 0.0F;

    [[nodiscard]] bool IsVisible() const noexcept { return phase == UpdateBannerPhase::Visible; }

    [[nodiscard]] bool IsDismissed() const noexcept
    {
        return phase == UpdateBannerPhase::Dismissed;
    }

    [[nodiscard]] bool ShouldPresent(const ui::UpdatePromptInfo& next) const noexcept
    {
        if (!IsDismissed())
        {
            return true;
        }
        return next.user_initiated || next.latest_version != info.latest_version ||
               (next.pending_ready && !info.pending_ready);
    }

    void Show(ui::UpdatePromptInfo next, const OverlayUpdaterConfig* updater = nullptr)
    {
        button_rects.clear();
        choices.clear();
        if (!updater || updater->apply_now_async)
        {
            choices.push_back(UpdatePromptChoice::UpdateNow);
        }
        if (!next.pending_ready)
        {
            if (!updater || updater->stage_next_launch_async)
            {
                choices.push_back(UpdatePromptChoice::ApplyOnNextLaunch);
            }
            if (!next.latest_version.empty() && (!updater || updater->skip_version))
            {
                choices.push_back(UpdatePromptChoice::SkipVersion);
            }
        }
        choices.push_back(UpdatePromptChoice::Later);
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
[[nodiscard]] UpdatePromptChoice ApplyUpdatePromptChoice(ui::OverlayState& ov,
                                                         UpdatePromptChoice choice);
void FocusUpdatePrompt(ui::OverlayState& ov) noexcept;
void ReleaseUpdatePromptFocus(ui::OverlayState& ov) noexcept;
void PollUpdatePrompt(ui::OverlayState& ov);
void DrawUpdatePromptBanner(const ui::Canvas& c, UpdatePromptState& state,
                            const ui::UITheme& theme);
[[nodiscard]] bool HandleUpdatePromptEvent(ui::OverlayState& ov, const platform::HostEvent& event);

} // namespace ui::detail
