#include "ui/screens/update_prompt.h"

#include "base/geometry.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace ui::detail
{
namespace
{

constexpr float kBannerWidthPx = 420.0F;
constexpr float kBannerMinWidthPx = 280.0F;
constexpr float kBannerMarginPx = 14.0F;
constexpr float kBannerPadPx = 12.0F;
constexpr float kBannerGapPx = 6.0F;
constexpr float kBannerRadiusPx = 10.0F;
constexpr float kBadgeFontPx = 10.5F;
constexpr float kTitleFontPx = 13.0F;
constexpr float kSummaryFontPx = 11.5F;
constexpr float kButtonFontPx = 11.0F;
constexpr float kButtonHeightPx = 26.0F;
constexpr float kButtonGapPx = 6.0F;
constexpr float kBadgeHeightPx = 18.0F;
constexpr float kLineHeightPx = 16.0F;
constexpr float kBannerAlpha = 0.94F;
constexpr float kButtonRadiusPx = 6.0F;
constexpr std::size_t kButtonsPerRow = 2U;
constexpr std::size_t kMaxSummaryChars = 96U;
constexpr std::size_t kEllipsisLen = 3U;
constexpr float kDouble = 2.0F;

void AppendSummaryChar(char ch, std::string& out)
{
    if (ch == '\n' || ch == '\r' || ch == '\t')
    {
        if (!out.empty() && out.back() != ' ')
        {
            out.push_back(' ');
        }
        return;
    }
    out.push_back(ch);
}

[[nodiscard]] std::string ConciseSummary(std::string_view raw)
{
    std::string out;
    out.reserve(std::min(raw.size(), kMaxSummaryChars));
    for (const char ch : raw)
    {
        AppendSummaryChar(ch, out);
        if (out.size() >= kMaxSummaryChars)
        {
            break;
        }
    }
    if (raw.size() > kMaxSummaryChars && out.size() >= kEllipsisLen)
    {
        out.replace(out.size() - kEllipsisLen, kEllipsisLen, "...");
    }
    return out;
}

[[nodiscard]] core::Rect ComputeBannerRect(const core::Rect& safe, bool has_summary) noexcept
{
    const float max_w = std::max(kBannerMinWidthPx, safe.W() - (kBannerMarginPx * kDouble));
    const float width = std::min(kBannerWidthPx, max_w);
    const float summary_h = has_summary ? (kLineHeightPx + kBannerGapPx) : 0.0F;
    const float buttons_h = (kButtonHeightPx * kDouble) + kButtonGapPx;
    const float height = (kBannerPadPx * kDouble) + kBadgeHeightPx + kBannerGapPx + kLineHeightPx +
                         kBannerGapPx + summary_h + buttons_h;
    const float x1 = safe.x1 - kBannerMarginPx;
    const float y0 = safe.y0 + kBannerMarginPx;
    return {x1 - width, y0, x1, y0 + height};
}

void PopulateButtonRects(UpdatePromptState& state, const core::Rect& card, float start_y)
{
    state.button_rects.clear();
    const float inner_w = card.W() - (kBannerPadPx * kDouble);
    const float btn_w = (inner_w - kButtonGapPx) * kHalf;
    for (std::size_t i = 0U; i < kUpdatePromptChoices.size(); ++i)
    {
        const std::size_t row = i / kButtonsPerRow;
        const std::size_t col = i % kButtonsPerRow;
        const float x0 =
            card.x0 + kBannerPadPx + (static_cast<float>(col) * (btn_w + kButtonGapPx));
        const float y0 = start_y + (static_cast<float>(row) * (kButtonHeightPx + kButtonGapPx));
        state.button_rects.push_back({x0, y0, x0 + btn_w, y0 + kButtonHeightPx});
    }
}

void DrawPromptButtons(const ui::Canvas& c, const UpdatePromptState& state,
                       const ui::UITheme& theme)
{
    for (std::size_t i = 0U; i < kUpdatePromptChoices.size() && i < state.button_rects.size(); ++i)
    {
        const UpdatePromptChoice choice = kUpdatePromptChoices[i];
        const bool primary = choice == UpdatePromptChoice::UpdateNow;
        ui::DrawActionButton(c,
                             {.rect = state.button_rects[i],
                              .label = std::string(UpdatePromptChoiceLabel(choice)),
                              .probe_name = std::format("update-prompt-btn-{}", i),
                              .font = c.Px(kButtonFontPx),
                              .radius = c.Px(kButtonRadiusPx),
                              .alpha = 1.0F,
                              .focused = std::cmp_equal(state.focused, i),
                              .hovered = false,
                              .primary = primary,
                              .disabled = false},
                             theme);
    }
}

void DispatchChoiceCallback(runtime::OverlayState& ov, UpdatePromptChoice choice)
{
    switch (choice)
    {
    case UpdatePromptChoice::UpdateNow:
        if (ov.cfg.update_apply_now_async)
        {
            ov.cfg.update_apply_now_async();
        }
        PushToast(ov, "Starting update...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::ApplyOnNextLaunch:
        if (ov.cfg.update_stage_next_launch_async)
        {
            ov.cfg.update_stage_next_launch_async();
        }
        PushToast(ov, "Staging update for next launch...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::SkipVersion:
        if (ov.cfg.update_skip_version)
        {
            ov.cfg.update_skip_version(ov.update_prompt.info.latest_version);
        }
        else if (ov.cfg.settings != nullptr)
        {
            ov.cfg.settings->update_skip_version = ov.update_prompt.info.latest_version;
            SaveCurrentSettings(ov);
        }
        PushToast(ov, std::format("Skipped version {}", ov.update_prompt.info.latest_version),
                  ActiveTheme(ov).text_secondary);
        break;
    case UpdatePromptChoice::Later:
        PushToast(ov, "Update postponed", ActiveTheme(ov).text_secondary);
        break;
    case UpdatePromptChoice::None:
        break;
    }
}

} // namespace

std::string_view UpdatePromptChoiceLabel(UpdatePromptChoice choice) noexcept
{
    switch (choice)
    {
    case UpdatePromptChoice::UpdateNow:
        return "Update Now";
    case UpdatePromptChoice::ApplyOnNextLaunch:
        return "Apply on Next Launch";
    case UpdatePromptChoice::SkipVersion:
        return "Skip This Version";
    case UpdatePromptChoice::Later:
        return "Later";
    case UpdatePromptChoice::None:
        break;
    }
    return {};
}

UpdatePromptChoice ApplyUpdatePromptChoice(runtime::OverlayState& ov, UpdatePromptChoice choice)
{
    if (choice == UpdatePromptChoice::None)
    {
        return UpdatePromptChoice::None;
    }
    DispatchChoiceCallback(ov, choice);
    ov.update_prompt.visible = false;
    ov.update_prompt.dismissed = true;
    return choice;
}

void PollUpdatePrompt(runtime::OverlayState& ov)
{
    if (!ov.cfg.update_poll)
    {
        return;
    }
    if (auto polled = ov.cfg.update_poll())
    {
        if (!ov.update_prompt.dismissed ||
            polled->latest_version != ov.update_prompt.info.latest_version)
        {
            ov.update_prompt.info = std::move(*polled);
            ov.update_prompt.dismissed = false;
            ov.update_prompt.visible = true;
            ov.update_prompt.focused = 0;
        }
    }
}

void DrawUpdatePromptBanner(runtime::OverlayState& ov, const ui::UIFrame& frame,
                            const ui::UITheme& theme)
{
    UpdatePromptState& state = ov.update_prompt;
    if (!state.visible || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas c(ov.active_backend, frame);
    const std::string summary =
        ConciseSummary(state.info.summary.empty() ? state.info.title : state.info.summary);
    const core::Rect card = ComputeBannerRect(frame.Safe(), !summary.empty());
    ui::DrawThemedPanel(c, card, theme, kBannerAlpha, c.Px(kBannerRadiusPx));
    c.Border(card, ui::Color(theme.border, kBannerAlpha), 1.0F, c.Px(kBannerRadiusPx));
    c.Note(ui::ProbeKind::Region, "update-prompt-banner", card);

    const float x = card.x0 + kBannerPadPx;
    const float inner_w = card.W() - (kBannerPadPx * kDouble);
    float y = card.y0 + kBannerPadPx;
    const std::string_view badge_text =
        state.info.pending_ready ? "Update Ready for Next Launch" : "Update Available";
    (void)ui::DrawStatusBadge(
        c,
        {.pos = {x, y},
         .text = std::string(badge_text),
         .tone = state.info.pending_ready ? ui::StatusTone::Info : ui::StatusTone::Success,
         .font = c.Px(kBadgeFontPx)},
        theme);
    y += kBadgeHeightPx + kBannerGapPx;

    const std::string heading = std::format(
        "{} -> {}", state.info.current_version.empty() ? "current" : state.info.current_version,
        state.info.latest_version.empty() ? "new" : state.info.latest_version);
    ui::DrawUIText(c, {x, y}, c.Px(kTitleFontPx), theme.text_primary, 1.0F,
                   ui::FitUIText(c, heading, c.Px(kTitleFontPx), inner_w, theme, true), theme,
                   true);
    y += kLineHeightPx + kBannerGapPx;

    if (!summary.empty())
    {
        ui::DrawUIText(c, {x, y}, c.Px(kSummaryFontPx), theme.text_secondary, 1.0F,
                       ui::FitUIText(c, summary, c.Px(kSummaryFontPx), inner_w, theme), theme);
        y += kLineHeightPx + kBannerGapPx;
    }

    PopulateButtonRects(state, card, y);
    DrawPromptButtons(c, state, theme);
}

bool HandleUpdatePromptEvent(runtime::OverlayState& ov, const SDL_Event& event)
{
    UpdatePromptState& state = ov.update_prompt;
    if (!state.visible || event.type != SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        return false;
    }
    const ui::Vec2 pt{event.button.x, event.button.y};
    for (std::size_t i = 0U; i < state.button_rects.size() && i < kUpdatePromptChoices.size(); ++i)
    {
        if (state.button_rects[i].Contains(pt))
        {
            (void)ApplyUpdatePromptChoice(ov, kUpdatePromptChoices[i]);
            return true;
        }
    }
    return false;
}

} // namespace ui::detail
