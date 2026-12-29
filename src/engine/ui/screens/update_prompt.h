#pragma once

#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <cstdint>
#include <optional>
#include <string>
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
    Cancel,
    TryAgain,
};

enum class UpdateBannerPhase : std::uint8_t
{
    Hidden = 0,
    Visible,
    Progress,
    Failed,
    Dismissed,
};

struct UpdatePromptMetrics
{
    bool handheld = false;
    float card_width_px = 0.0F;
    float badge_font_px = 0.0F;
    float title_font_px = 0.0F;
    float body_font_px = 0.0F;
    float meta_font_px = 0.0F;
    float button_font_px = 0.0F;
    float button_height_px = 0.0F;
    float pad_px = 0.0F;
    float gap_px = 0.0F;
    float radius_px = 0.0F;
};

struct UpdatePromptState
{
    UpdateBannerPhase phase = UpdateBannerPhase::Hidden;
    int focused = 0;
    int hovered = -1;
    bool notes_expanded = false;
    bool notes_toggle_focused = false;
    bool notes_toggle_hovered = false;
    bool has_expandable_notes = false;
    ui::UpdatePromptInfo info;
    ui::UpdateProgressInfo progress;
    UpdatePromptMetrics metrics{};
    ui::Rect card_rect{};
    ui::Rect notes_toggle_rect{};
    ui::Rect progress_bar_rect{};
    std::vector<std::string> highlights;
    std::string full_notes;
    std::vector<ui::Rect> button_rects;
    std::vector<UpdatePromptChoice> choices;
    std::optional<std::uint64_t> active_finger;
    int finger_button = -1;
    bool finger_on_toggle = false;
    float display_w = 0.0F;
    float display_h = 0.0F;

    [[nodiscard]] bool IsVisible() const noexcept
    {
        return phase == UpdateBannerPhase::Visible || phase == UpdateBannerPhase::Progress ||
               phase == UpdateBannerPhase::Failed;
    }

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
        notes_toggle_rect = {};
        progress_bar_rect = {};
        highlights.clear();
        full_notes.clear();
        notes_expanded = false;
        notes_toggle_focused = false;
        notes_toggle_hovered = false;
        has_expandable_notes = false;
        progress = {};
        if (!updater || updater->apply_now_async)
        {
            choices.push_back(UpdatePromptChoice::UpdateNow);
        }
        choices.push_back(UpdatePromptChoice::Later);
        if (!next.pending_ready && !next.latest_version.empty() &&
            (!updater || updater->skip_version))
        {
            choices.push_back(UpdatePromptChoice::SkipVersion);
        }
        info = std::move(next);
        phase = UpdateBannerPhase::Visible;
        focused = 0;
        hovered = -1;
        active_finger.reset();
        finger_button = -1;
        finger_on_toggle = false;
    }

    void SetProgress(ui::UpdateProgressInfo next_progress)
    {
        progress = std::move(next_progress);
        button_rects.clear();
        choices.clear();
        notes_toggle_rect = {};
        notes_toggle_focused = false;
        notes_toggle_hovered = false;
        if (progress.failed)
        {
            phase = UpdateBannerPhase::Failed;
            choices = {UpdatePromptChoice::TryAgain, UpdatePromptChoice::Later};
        }
        else if (progress.active)
        {
            phase = UpdateBannerPhase::Progress;
            choices = {UpdatePromptChoice::Cancel};
        }
        else if (progress.ready_to_restart)
        {
            info.pending_ready = true;
            phase = UpdateBannerPhase::Visible;
            choices = {UpdatePromptChoice::UpdateNow, UpdatePromptChoice::Later};
        }
        focused = 0;
        hovered = -1;
        active_finger.reset();
        finger_button = -1;
        finger_on_toggle = false;
    }

    void ToggleNotes() noexcept
    {
        if (has_expandable_notes)
        {
            notes_expanded = !notes_expanded;
        }
    }

    void Dismiss() noexcept
    {
        phase = UpdateBannerPhase::Dismissed;
        hovered = -1;
        notes_toggle_hovered = false;
        notes_toggle_focused = false;
        active_finger.reset();
        finger_button = -1;
        finger_on_toggle = false;
    }

    void Hide() noexcept
    {
        phase = UpdateBannerPhase::Hidden;
        hovered = -1;
        notes_toggle_hovered = false;
        notes_toggle_focused = false;
        active_finger.reset();
        finger_button = -1;
        finger_on_toggle = false;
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
