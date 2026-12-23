#include "ui/screens/update_prompt.h"

#include "base/geometry.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
namespace
{

constexpr float kBannerWidthPx = 448.0F;
constexpr float kBannerMinWidthPx = 296.0F;
constexpr float kBannerMarginPx = 14.0F;
constexpr float kBannerPadPx = 14.0F;
constexpr float kBannerGapPx = 7.0F;
constexpr float kBannerRadiusPx = 10.0F;
constexpr float kBadgeFontPx = 10.5F;
constexpr float kTitleFontPx = 13.5F;
constexpr float kSummaryFontPx = 11.5F;
constexpr float kTrustFontPx = 10.5F;
constexpr float kButtonFontPx = 11.0F;
constexpr float kButtonHeightPx = 28.0F;
constexpr float kButtonGapPx = 6.0F;
constexpr float kBadgeHeightPx = 18.0F;
constexpr float kLineHeightPx = 16.0F;
constexpr float kBannerAlpha = 0.96F;
constexpr float kSecondaryBtnAlpha = 0.80F;
constexpr float kButtonRadiusPx = 6.0F;
constexpr float kBadgeGapPx = 6.0F;
constexpr std::size_t kButtonsPerRow = 2U;
constexpr std::size_t kMaxSummaryLines = 2U;
constexpr std::size_t kMaxSummaryChars = 144U;
constexpr std::size_t kEllipsisLen = 3U;
constexpr float kDouble = 2.0F;

[[nodiscard]] std::string NormalizeVersionTag(std::string_view raw, std::string_view fallback)
{
    if (raw.empty())
    {
        return std::string(fallback);
    }
    if (raw.starts_with('v') || raw.starts_with('V'))
    {
        return std::string(raw);
    }
    return "v" + std::string(raw);
}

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

[[nodiscard]] std::size_t FindWrapBreak(const ui::Canvas& c, std::string_view text, float font,
                                        float max_w, const ui::UITheme& theme)
{
    std::size_t cut = text.size();
    while (cut > 0U && ui::MeasureUIText(c, text.substr(0U, cut), font, theme).x > max_w)
    {
        const std::size_t sp = text.rfind(' ', cut - 1U);
        cut = (sp == std::string::npos || sp == 0U) ? cut - 1U : sp;
    }
    return cut;
}

[[nodiscard]] std::vector<std::string> WrapSummaryLines(const ui::Canvas& c, std::string_view text,
                                                        float font, float max_w,
                                                        const ui::UITheme& theme)
{
    std::vector<std::string> lines;
    std::string remaining(text);
    for (std::size_t line_idx = 0U; line_idx < kMaxSummaryLines && !remaining.empty(); ++line_idx)
    {
        const bool is_last = (line_idx + 1U == kMaxSummaryLines);
        if (is_last || ui::MeasureUIText(c, remaining, font, theme).x <= max_w)
        {
            lines.push_back(ui::FitUIText(c, remaining, font, max_w, theme));
            break;
        }
        std::size_t cut = FindWrapBreak(c, remaining, font, max_w, theme);
        if (cut == 0U)
        {
            lines.push_back(ui::FitUIText(c, remaining, font, max_w, theme));
            break;
        }
        lines.push_back(remaining.substr(0U, cut));
        const std::size_t next = remaining.find_first_not_of(' ', cut);
        remaining = next == std::string::npos ? std::string{} : remaining.substr(next);
    }
    return lines;
}

[[nodiscard]] core::Rect ComputeBannerRect(const core::Rect& safe,
                                           std::size_t summary_lines) noexcept
{
    const float max_w = std::max(kBannerMinWidthPx, safe.W() - (kBannerMarginPx * kDouble));
    const float width = std::min(kBannerWidthPx, max_w);
    const float summary_h = summary_lines > 0U
                                ? (kLineHeightPx * static_cast<float>(summary_lines)) + kBannerGapPx
                                : 0.0F;
    const float trust_h = kLineHeightPx + kBannerGapPx;
    const float buttons_h = (kButtonHeightPx * kDouble) + kButtonGapPx;
    const float height = (kBannerPadPx * kDouble) + kBadgeHeightPx + kBannerGapPx + kLineHeightPx +
                         kBannerGapPx + summary_h + trust_h + buttons_h;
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
        const bool secondary =
            choice == UpdatePromptChoice::Later || choice == UpdatePromptChoice::SkipVersion;
        const bool focused = std::cmp_equal(state.focused, i);
        const bool hovered = std::cmp_equal(state.hovered, i);
        const float alpha = (secondary && !focused && !hovered) ? kSecondaryBtnAlpha : 1.0F;
        ui::DrawActionButton(c,
                             {.rect = state.button_rects[i],
                              .label = std::string(UpdatePromptChoiceLabel(choice)),
                              .probe_name = std::format("update-prompt-btn-{}", i),
                              .font = c.Px(kButtonFontPx),
                              .radius = c.Px(kButtonRadiusPx),
                              .alpha = alpha,
                              .focused = focused,
                              .hovered = hovered,
                              .primary = primary,
                              .disabled = false},
                             theme);
    }
}

void MovePromptFocus(UpdatePromptState& state, int delta) noexcept
{
    const int count = static_cast<int>(kUpdatePromptChoices.size());
    state.focused = (state.focused + delta + count) % count;
}

[[nodiscard]] bool HandlePromptKeyEvent(runtime::OverlayState& ov, SDL_Keycode key)
{
    UpdatePromptState& state = ov.update_prompt;
    constexpr int kRowStep = static_cast<int>(kButtonsPerRow);
    switch (key)
    {
    case SDLK_LEFT:
        MovePromptFocus(state, -1);
        return true;
    case SDLK_RIGHT:
    case SDLK_TAB:
        MovePromptFocus(state, 1);
        return true;
    case SDLK_UP:
        MovePromptFocus(state, -kRowStep);
        return true;
    case SDLK_DOWN:
        MovePromptFocus(state, kRowStep);
        return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE:
    {
        const auto idx = static_cast<std::size_t>(
            std::clamp(state.focused, 0, static_cast<int>(kUpdatePromptChoices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, kUpdatePromptChoices[idx]);
        return true;
    }
    case SDLK_ESCAPE:
        (void)ApplyUpdatePromptChoice(ov, UpdatePromptChoice::Later);
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool HandlePromptGamepadEvent(runtime::OverlayState& ov, std::uint8_t button)
{
    UpdatePromptState& state = ov.update_prompt;
    constexpr int kRowStep = static_cast<int>(kButtonsPerRow);
    switch (button)
    {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        MovePromptFocus(state, -1);
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        MovePromptFocus(state, 1);
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        MovePromptFocus(state, -kRowStep);
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        MovePromptFocus(state, kRowStep);
        return true;
    case SDL_GAMEPAD_BUTTON_SOUTH:
    {
        const auto idx = static_cast<std::size_t>(
            std::clamp(state.focused, 0, static_cast<int>(kUpdatePromptChoices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, kUpdatePromptChoices[idx]);
        return true;
    }
    case SDL_GAMEPAD_BUTTON_EAST:
        (void)ApplyUpdatePromptChoice(ov, UpdatePromptChoice::Later);
        return true;
    default:
        return false;
    }
}

void DrawBadgeRow(const ui::Canvas& c, float x, float y, float inner_w, bool pending_ready,
                  const ui::UITheme& theme)
{
    const float badge_font = c.Px(kBadgeFontPx);
    const std::string_view status_text =
        pending_ready ? "Update Ready for Next Launch" : "Update Available";
    const float status_w =
        ui::DrawStatusBadge(c,
                            {.pos = {x, y},
                             .text = std::string(status_text),
                             .tone = pending_ready ? ui::StatusTone::Info : ui::StatusTone::Success,
                             .font = badge_font},
                            theme);
    const std::string_view verify_text = "SHA-256 Verified";
    const float verify_w = ui::MeasureStatusBadge(c, verify_text, badge_font);
    if (status_w + kBadgeGapPx + verify_w <= inner_w)
    {
        (void)ui::DrawStatusBadge(c,
                                  {.pos = {x + inner_w - verify_w, y},
                                   .text = std::string(verify_text),
                                   .tone = ui::StatusTone::Success,
                                   .font = badge_font},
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
    ov.update_prompt.hovered = -1;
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
            ov.update_prompt.hovered = -1;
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
    const float max_w = std::max(kBannerMinWidthPx, frame.Safe().W() - (kBannerMarginPx * kDouble));
    const float inner_w = std::min(kBannerWidthPx, max_w) - (kBannerPadPx * kDouble);
    const std::vector<std::string> summary_lines =
        WrapSummaryLines(c, summary, c.Px(kSummaryFontPx), inner_w, theme);
    const core::Rect card = ComputeBannerRect(frame.Safe(), summary_lines.size());
    ui::DrawThemedPanel(c, card, theme, kBannerAlpha, c.Px(kBannerRadiusPx));
    c.Border(card, ui::Color(theme.border, kBannerAlpha), 1.0F, c.Px(kBannerRadiusPx));
    c.Note(ui::ProbeKind::Region, "update-prompt-banner", card);

    const float x = card.x0 + kBannerPadPx;
    float y = card.y0 + kBannerPadPx;
    DrawBadgeRow(c, x, y, inner_w, state.info.pending_ready, theme);
    y += kBadgeHeightPx + kBannerGapPx;

    const std::string heading =
        std::format("{} -> {}", NormalizeVersionTag(state.info.current_version, "current"),
                    NormalizeVersionTag(state.info.latest_version, "new"));
    ui::DrawUIText(c, {x, y}, c.Px(kTitleFontPx), theme.text_primary, 1.0F,
                   ui::FitUIText(c, heading, c.Px(kTitleFontPx), inner_w, theme, true), theme,
                   true);
    y += kLineHeightPx + kBannerGapPx;

    for (const std::string& line : summary_lines)
    {
        ui::DrawUIText(c, {x, y}, c.Px(kSummaryFontPx), theme.text_secondary, 1.0F, line, theme);
        y += kLineHeightPx;
    }
    if (!summary_lines.empty())
    {
        y += kBannerGapPx;
    }

    ui::DrawUIText(c, {x, y}, c.Px(kTrustFontPx), theme.text_muted, 1.0F,
                   "Saves & settings are kept.", theme);
    y += kLineHeightPx + kBannerGapPx;

    PopulateButtonRects(state, card, y);
    DrawPromptButtons(c, state, theme);
}

void HandlePromptMouseMotion(UpdatePromptState& state, float x, float y) noexcept
{
    const ui::Vec2 pt{x, y};
    state.hovered = -1;
    for (std::size_t i = 0U; i < state.button_rects.size(); ++i)
    {
        if (state.button_rects[i].Contains(pt))
        {
            state.hovered = static_cast<int>(i);
            state.focused = static_cast<int>(i);
            return;
        }
    }
}

[[nodiscard]] bool HandlePromptMouseDown(runtime::OverlayState& ov, float x, float y)
{
    const ui::Vec2 pt{x, y};
    const auto& rects = ov.update_prompt.button_rects;
    for (std::size_t i = 0U; i < rects.size() && i < kUpdatePromptChoices.size(); ++i)
    {
        if (rects[i].Contains(pt))
        {
            (void)ApplyUpdatePromptChoice(ov, kUpdatePromptChoices[i]);
            return true;
        }
    }
    return false;
}

bool HandleUpdatePromptEvent(runtime::OverlayState& ov, const SDL_Event& event)
{
    if (!ov.update_prompt.visible)
    {
        return false;
    }
    if (event.type == SDL_EVENT_MOUSE_MOTION)
    {
        HandlePromptMouseMotion(ov.update_prompt, event.motion.x, event.motion.y);
        return false;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        return HandlePromptMouseDown(ov, event.button.x, event.button.y);
    }
    if (event.type == SDL_EVENT_KEY_DOWN)
    {
        return HandlePromptKeyEvent(ov, event.key.key);
    }
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
    {
        return HandlePromptGamepadEvent(ov, event.gbutton.button);
    }
    return false;
}

} // namespace ui::detail
