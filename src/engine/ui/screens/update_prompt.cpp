#include "engine/ui/screens/update_prompt.h"

#include "engine/core/build_info.h"
#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/core/text/utf8.h"
#include "engine/platform/api/events.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"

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
constexpr float kBannerMarginPx = 14.0F;
constexpr float kBannerPadPx = 24.0F;
constexpr float kBannerGapPx = 7.0F;
constexpr float kBannerRadiusPx = 10.0F;
constexpr float kBadgeFontPx = 10.5F;
constexpr float kTitleFontPx = 18.0F;
constexpr float kSummaryFontPx = 11.5F;
constexpr float kTrustFontPx = 10.5F;
constexpr float kButtonFontPx = 13.0F;
constexpr float kButtonHeightPx = 28.0F;
constexpr float kButtonGapPx = 6.0F;
constexpr float kBadgeHeightPx = 26.0F;
constexpr float kLineHeightPx = 20.0F;
constexpr float kBannerAlpha = 0.96F;
constexpr float kSecondaryBtnAlpha = 0.80F;
constexpr float kButtonRadiusPx = 6.0F;
constexpr float kBadgeGapPx = 6.0F;
constexpr std::size_t kButtonsPerRow = 2U;
constexpr std::size_t kMaxSummaryLines = 2U;
constexpr std::size_t kMaxSummaryChars = 144U;
constexpr std::size_t kEllipsisLen = 3U;
constexpr float kDouble = 2.0F;

[[nodiscard]] std::string FormatArchiveSize(std::size_t bytes)
{
    if (bytes == 0U)
    {
        return {};
    }
    constexpr std::size_t kKiB = 1024UZ;
    constexpr std::size_t kMiB = 1024UZ * 1024UZ;
    constexpr std::size_t kGiB = 1024UZ * 1024UZ * 1024UZ;
    if (bytes >= kGiB)
    {
        return std::format("{:.2f} GB", static_cast<double>(bytes) / static_cast<double>(kGiB));
    }
    if (bytes >= kMiB)
    {
        return std::format("{:.1f} MB", static_cast<double>(bytes) / static_cast<double>(kMiB));
    }
    if (bytes >= kKiB)
    {
        return std::format("{} KB", (bytes + (kKiB / 2U)) / kKiB);
    }
    return std::format("{} B", bytes);
}

[[nodiscard]] bool TryAppendSummaryCodepoint(std::string& out, char32_t cp, std::string_view slice)
{
    if (cp == U'\n' || cp == U'\r' || cp == U'\t')
    {
        if (out.size() + 1U > kMaxSummaryChars)
        {
            return false;
        }
        if (!out.empty() && out.back() != ' ')
        {
            out.push_back(' ');
        }
        return true;
    }
    if (out.size() + slice.size() > kMaxSummaryChars)
    {
        return false;
    }
    out.append(slice);
    return true;
}

[[nodiscard]] std::string ConciseSummary(std::string_view raw)
{
    std::string out;
    out.reserve(std::min(raw.size(), kMaxSummaryChars));
    std::size_t pos = 0U;
    std::size_t last_fit_pos = 0U;
    bool truncated = false;
    while (pos < raw.size())
    {
        const std::size_t cp_start = pos;
        const char32_t cp = core::string::NextUTF8Codepoint(raw, pos);
        if (cp == 0U)
        {
            break;
        }
        if (!TryAppendSummaryCodepoint(out, cp, raw.substr(cp_start, pos - cp_start)))
        {
            truncated = true;
            break;
        }
        if (out.size() + kEllipsisLen <= kMaxSummaryChars)
        {
            last_fit_pos = out.size();
        }
    }
    if (truncated)
    {
        out.resize(last_fit_pos);
        out.append("...");
    }
    return out;
}

[[nodiscard]] std::size_t PickWrapCut(std::size_t last_space, std::size_t last_fit,
                                      std::size_t pos) noexcept
{
    if (last_space != std::string::npos && last_space > 0U)
    {
        return last_space;
    }
    return last_fit > 0U ? last_fit : pos;
}

[[nodiscard]] std::size_t FindWrapBreak(const ui::Canvas& c, std::string_view text, float font,
                                        float max_w, const ui::UITheme& theme)
{
    if (text.empty() || ui::MeasureUIText(c, text, font, theme).x <= max_w)
    {
        return text.size();
    }
    std::vector<std::size_t> boundaries;
    boundaries.reserve(text.size() + 1U);
    std::size_t scan = 0U;
    while (scan < text.size())
    {
        const char32_t cp = core::string::NextUTF8Codepoint(text, scan);
        if (cp == 0U)
        {
            break;
        }
        boundaries.push_back(scan);
    }
    if (boundaries.empty())
    {
        return text.size();
    }
    std::size_t lo = 0U;
    std::size_t hi = boundaries.size();
    while (lo < hi)
    {
        const std::size_t mid = lo + ((hi - lo) / 2U);
        if (ui::MeasureUIText(c, text.substr(0U, boundaries[mid]), font, theme).x <= max_w)
        {
            lo = mid + 1U;
        }
        else
        {
            hi = mid;
        }
    }
    const std::size_t over_pos = lo < boundaries.size() ? boundaries[lo] : text.size();
    const std::size_t last_fit = lo > 0U ? boundaries[lo - 1U] : 0U;
    const std::size_t last_space =
        last_fit > 0U ? text.rfind(' ', last_fit - 1U) : std::string_view::npos;
    return PickWrapCut(last_space, last_fit, over_pos);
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

[[nodiscard]] core::math::Rect ComputeBannerRect(const ui::Canvas& c, std::size_t summary_lines,
                                                 std::size_t choices) noexcept
{
    const auto safe = c.Frame().Safe();
    const float summary_h = summary_lines > 0U
                                ? (kLineHeightPx * static_cast<float>(summary_lines)) + kBannerGapPx
                                : 0.0F;
    const float trust_h = kLineHeightPx + kBannerGapPx;
    const float buttons_h =
        choices > kButtonsPerRow ? (kButtonHeightPx * kDouble) + kButtonGapPx : kButtonHeightPx;
    const float height = (kBannerPadPx * kDouble) + kBadgeHeightPx + kBannerGapPx + kLineHeightPx +
                         kBannerGapPx + summary_h + trust_h + buttons_h;
    const float x1 = safe.x1 - c.Px(kBannerMarginPx);
    const float y0 = safe.y0 + c.Px(kBannerMarginPx);
    return {std::max(safe.x0 + c.Px(kBannerMarginPx), x1 - c.Px(kBannerWidthPx)), y0, x1,
            y0 + c.Px(height)};
}

void PopulateButtonRects(const ui::Canvas& c, UpdatePromptState& state,
                         const core::math::Rect& card, float start_y)
{
    state.button_rects.clear();
    const float inner_w = card.W() - (c.Px(kBannerPadPx) * kDouble);
    const float btn_w = (inner_w - c.Px(kButtonGapPx)) * kHalf;
    for (std::size_t i = 0U; i < state.choices.size(); ++i)
    {
        const std::size_t row = i / kButtonsPerRow;
        const std::size_t col = i % kButtonsPerRow;
        const float x0 =
            card.x0 + c.Px(kBannerPadPx) + (static_cast<float>(col) * (btn_w + c.Px(kButtonGapPx)));
        const float y0 =
            start_y + (static_cast<float>(row) * (c.Px(kButtonHeightPx) + c.Px(kButtonGapPx)));
        const bool single = col == 0U && i + 1U == state.choices.size();
        state.button_rects.push_back(
            {x0, y0, x0 + (single ? inner_w : btn_w), y0 + c.Px(kButtonHeightPx)});
    }
}

void DrawPromptButtons(const ui::Canvas& c, const UpdatePromptState& state,
                       const ui::UITheme& theme)
{
    for (std::size_t i = 0U; i < state.choices.size() && i < state.button_rects.size(); ++i)
    {
        const UpdatePromptChoice choice = state.choices[i];
        const bool primary = choice == UpdatePromptChoice::UpdateNow;
        const bool secondary =
            choice == UpdatePromptChoice::Later || choice == UpdatePromptChoice::SkipVersion;
        const bool focused = std::cmp_equal(state.focused, i);
        const bool hovered = std::cmp_equal(state.hovered, i);
        const float alpha = (secondary && !focused && !hovered) ? kSecondaryBtnAlpha : 1.0F;
        ui::DrawActionButton(c,
                             {.rect = state.button_rects[i],
                              .label = primary && state.info.pending_ready
                                           ? "Restart Now"
                                           : std::string(UpdatePromptChoiceLabel(choice)),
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
    const int count = static_cast<int>(state.choices.size());
    constexpr int columns = static_cast<int>(kButtonsPerRow);
    if (delta == columns || delta == -columns)
    {
        if (count > columns)
        {
            state.focused = state.focused < columns ? std::min(state.focused + columns, count - 1)
                                                    : state.focused - columns;
        }
    }
    else if (count > 1)
    {
        state.focused = (state.focused + delta + count) % count;
    }
}

[[nodiscard]] bool HandlePromptKeyEvent(OverlayState& ov, platform::KeyCode key)
{
    UpdatePromptState& state = *ov.update_prompt;
    constexpr int kRowStep = static_cast<int>(kButtonsPerRow);
    switch (key)
    {
    case platform::KeyCode::Left:
        MovePromptFocus(state, -1);
        return true;
    case platform::KeyCode::Right:
    case platform::KeyCode::Tab:
        MovePromptFocus(state, 1);
        return true;
    case platform::KeyCode::Up:
        MovePromptFocus(state, -kRowStep);
        return true;
    case platform::KeyCode::Down:
        MovePromptFocus(state, kRowStep);
        return true;
    case platform::KeyCode::Return:
    case platform::KeyCode::KpEnter:
    case platform::KeyCode::Space:
    {
        const auto idx = static_cast<std::size_t>(
            core::math::Clamp(state.focused, 0, static_cast<int>(state.choices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, state.choices[idx]);
        return true;
    }
    case platform::KeyCode::Escape:
        (void)ApplyUpdatePromptChoice(ov, UpdatePromptChoice::Later);
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool HandlePromptGamepadEvent(OverlayState& ov, platform::GamepadButton button)
{
    UpdatePromptState& state = *ov.update_prompt;
    constexpr int kRowStep = static_cast<int>(kButtonsPerRow);
    switch (button)
    {
    case platform::GamepadButton::DpadLeft:
        MovePromptFocus(state, -1);
        return true;
    case platform::GamepadButton::DpadRight:
        MovePromptFocus(state, 1);
        return true;
    case platform::GamepadButton::DpadUp:
        MovePromptFocus(state, -kRowStep);
        return true;
    case platform::GamepadButton::DpadDown:
        MovePromptFocus(state, kRowStep);
        return true;
    case platform::GamepadButton::South:
    {
        const auto idx = static_cast<std::size_t>(
            core::math::Clamp(state.focused, 0, static_cast<int>(state.choices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, state.choices[idx]);
        return true;
    }
    case platform::GamepadButton::East:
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
    const std::string_view verify_text = "Verified";
    const float verify_w = ui::MeasureStatusBadge(c, verify_text, badge_font, theme);
    if (pending_ready && status_w + c.Px(kBadgeGapPx) + verify_w <= inner_w)
    {
        (void)ui::DrawStatusBadge(c,
                                  {.pos = {x + inner_w - verify_w, y},
                                   .text = std::string(verify_text),
                                   .tone = ui::StatusTone::Success,
                                   .font = badge_font},
                                  theme);
    }
}

void DispatchChoiceCallback(OverlayState& ov, UpdatePromptChoice choice)
{
    switch (choice)
    {
    case UpdatePromptChoice::UpdateNow:
        if (ov.cfg.updater.apply_now_async)
        {
            ov.cfg.updater.apply_now_async();
        }
        PushToast(ov, "Starting update...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::ApplyOnNextLaunch:
        if (ov.cfg.updater.stage_next_launch_async)
        {
            ov.cfg.updater.stage_next_launch_async();
        }
        PushToast(ov, "Staging update for next launch...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::SkipVersion:
        if (ov.cfg.updater.skip_version)
        {
            ov.cfg.updater.skip_version(ov.update_prompt->info.latest_version);
        }
        else if (ov.cfg.host.settings != nullptr)
        {
            ov.cfg.host.settings->update_skip_version = ov.update_prompt->info.latest_version;
            SaveCurrentSettings(ov);
        }
        PushToast(ov, std::format("Skipped version {}", ov.update_prompt->info.latest_version),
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
        return "Next Launch";
    case UpdatePromptChoice::SkipVersion:
        return "Skip Version";
    case UpdatePromptChoice::Later:
        return "Later";
    case UpdatePromptChoice::None:
        break;
    }
    return {};
}

void FocusUpdatePrompt(OverlayState& ov) noexcept
{
    if (ov.update_prompt->IsVisible())
    {
        ov.focus_owner = OverlayFocusOwner::UpdateBanner;
    }
}

void ReleaseUpdatePromptFocus(OverlayState& ov) noexcept
{
    if (ov.focus_owner == OverlayFocusOwner::UpdateBanner)
    {
        ov.focus_owner =
            ov.mode == OverlayMode::Hidden ? OverlayFocusOwner::Game : OverlayFocusOwner::Menu;
    }
}

UpdatePromptChoice ApplyUpdatePromptChoice(OverlayState& ov, UpdatePromptChoice choice)
{
    if (choice == UpdatePromptChoice::None)
    {
        return UpdatePromptChoice::None;
    }
    DispatchChoiceCallback(ov, choice);
    ov.update_prompt->Dismiss();
    ReleaseUpdatePromptFocus(ov);
    SyncOverlayInputLayer(ov);
    return choice;
}

void PollUpdatePrompt(OverlayState& ov)
{
    if (!ov.cfg.updater.poll)
    {
        return;
    }
    if (auto polled = ov.cfg.updater.poll())
    {
        if (ov.update_prompt->ShouldPresent(*polled))
        {
            ov.update_prompt->Show(std::move(*polled), &ov.cfg.updater);
            if (ov.mode == OverlayMode::Hidden)
            {
                FocusUpdatePrompt(ov);
            }
            SyncOverlayInputLayer(ov);
        }
    }
}

void DrawUpdatePromptContents(const ui::Canvas& c, UpdatePromptState& state,
                              const core::math::Rect& card, float inner_w,
                              const std::vector<std::string>& summary_lines,
                              const ui::UITheme& theme)
{
    const float x = card.x0 + c.Px(kBannerPadPx);
    float y = card.y0 + c.Px(kBannerPadPx);
    DrawBadgeRow(c, x, y, inner_w, state.info.pending_ready, theme);
    y += c.Px(kBadgeHeightPx) + c.Px(kBannerGapPx);

    const std::string cur = state.info.current_version.empty()
                                ? std::string("current")
                                : core::FormatDisplayVersion(state.info.current_version);
    const std::string next = state.info.latest_version.empty()
                                 ? std::string("new")
                                 : core::FormatDisplayVersion(state.info.latest_version);
    const std::string size_str = FormatArchiveSize(state.info.asset_size);
    const std::string heading = size_str.empty()
                                    ? std::format("{} -> {}", cur, next)
                                    : std::format("{} -> {} ({})", cur, next, size_str);
    ui::DrawUIText(c, {x, y}, c.Px(kTitleFontPx), theme.text_primary, 1.0F,
                   ui::FitUIText(c, heading, c.Px(kTitleFontPx), inner_w, theme, true), theme,
                   true);
    y += c.Px(kLineHeightPx) + c.Px(kBannerGapPx);

    for (const std::string& line : summary_lines)
    {
        ui::DrawUIText(c, {x, y}, c.Px(kSummaryFontPx), theme.text_secondary, 1.0F, line, theme);
        y += c.Px(kLineHeightPx);
    }
    if (!summary_lines.empty())
    {
        y += c.Px(kBannerGapPx);
    }

    const std::string_view prompt_question = state.info.pending_ready
                                                 ? "The update will apply when you restart."
                                                 : "Choose when to install the update.";
    ui::DrawUIText(c, {x, y}, c.Px(kTrustFontPx), theme.text_secondary, 1.0F,
                   ui::FitUIText(c, prompt_question, c.Px(kTrustFontPx), inner_w, theme), theme);
    y += c.Px(kLineHeightPx) + c.Px(kBannerGapPx);

    PopulateButtonRects(c, state, card, y);
    DrawPromptButtons(c, state, theme);
}

void DrawUpdatePromptBanner(const ui::Canvas& c, UpdatePromptState& state, const ui::UITheme& theme)
{
    if (!state.IsVisible())
    {
        return;
    }
    const auto& frame = c.Frame();
    const std::string summary =
        ConciseSummary(state.info.summary.empty() ? state.info.title : state.info.summary);
    const float inner_w =
        std::min(c.Px(kBannerWidthPx), frame.Safe().W() - c.Px(kBannerMarginPx * kDouble)) -
        c.Px(kBannerPadPx * kDouble);
    const std::vector<std::string> summary_lines =
        WrapSummaryLines(c, summary, c.Px(kSummaryFontPx), inner_w, theme);
    const core::math::Rect card = ComputeBannerRect(c, summary_lines.size(), state.choices.size());
    state.card_rect = card;
    state.display_w = frame.size.x;
    state.display_h = frame.size.y;
    if (theme.HasGameStyle())
    {
        ui::DrawGameWindow(c, card, theme, kBannerAlpha);
    }
    else
    {
        ui::DrawThemedPanel(c, card, theme, kBannerAlpha, c.Px(kBannerRadiusPx));
        c.Border(card, ui::Color(theme.border, kBannerAlpha), 1.0F, c.Px(kBannerRadiusPx));
    }
    c.Note(ui::ProbeKind::Region, "update-prompt-banner", card);
    DrawUpdatePromptContents(c, state, card, inner_w, summary_lines, theme);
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

[[nodiscard]] int HitTestPromptButton(const UpdatePromptState& state, float x, float y) noexcept
{
    const ui::Vec2 pt{x, y};
    const auto& rects = state.button_rects;
    for (std::size_t i = 0U; i < rects.size() && i < state.choices.size(); ++i)
    {
        if (rects[i].Contains(pt))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

[[nodiscard]] bool HandlePromptMouseDown(OverlayState& ov, float x, float y)
{
    const int hit = HitTestPromptButton(*ov.update_prompt, x, y);
    if (hit < 0)
    {
        return false;
    }
    (void)ApplyUpdatePromptChoice(ov, ov.update_prompt->choices[static_cast<std::size_t>(hit)]);
    return true;
}

[[nodiscard]] bool HandlePromptFingerDown(UpdatePromptState& state, std::uint64_t finger_id,
                                          float px, float py) noexcept
{
    if (state.display_w <= 0.0F || state.display_h <= 0.0F || !state.card_rect.Contains({px, py}))
    {
        return false;
    }
    state.active_finger = finger_id;
    state.finger_button = HitTestPromptButton(state, px, py);
    if (state.finger_button >= 0)
    {
        state.focused = state.finger_button;
    }
    return true;
}

[[nodiscard]] bool HandlePromptFingerUp(OverlayState& ov, std::uint64_t finger_id, float px,
                                        float py)
{
    UpdatePromptState& state = *ov.update_prompt;
    if (state.active_finger != finger_id)
    {
        return false;
    }
    const int pressed_btn = state.finger_button;
    state.active_finger.reset();
    state.finger_button = -1;
    const int hit = HitTestPromptButton(state, px, py);
    if (pressed_btn >= 0 && hit == pressed_btn)
    {
        (void)ApplyUpdatePromptChoice(ov, ov.update_prompt->choices[static_cast<std::size_t>(hit)]);
    }
    return true;
}

[[nodiscard]] bool HandlePromptFingerEvent(OverlayState& ov, const platform::HostEvent& event)
{
    UpdatePromptState& state = *ov.update_prompt;
    const auto& finger = event.touch;
    const auto finger_id = finger.finger_id;
    if (event.type == platform::HostEventType::FingerCanceled)
    {
        if (state.active_finger == finger_id)
        {
            state.active_finger.reset();
            state.finger_button = -1;
        }
        return false;
    }
    const float px = finger.x * state.display_w;
    const float py = finger.y * state.display_h;
    if (event.type == platform::HostEventType::FingerDown)
    {
        return HandlePromptFingerDown(state, finger_id, px, py);
    }
    return event.type == platform::HostEventType::FingerUp &&
           HandlePromptFingerUp(ov, finger_id, px, py);
}

[[nodiscard]] bool HandlePromptMouseEvent(OverlayState& ov, const platform::HostEvent& event)
{
    if (event.type == platform::HostEventType::MouseMotion)
    {
        if (!event.pointer.from_touch)
        {
            HandlePromptMouseMotion(*ov.update_prompt, event.pointer.x, event.pointer.y);
        }
        return false;
    }
    if (event.type == platform::HostEventType::MouseButtonDown && !event.pointer.from_touch &&
        event.pointer.button == platform::kMouseButtonLeft)
    {
        return HandlePromptMouseDown(ov, event.pointer.x, event.pointer.y);
    }
    return false;
}

bool HandleUpdatePromptEvent(OverlayState& ov, const platform::HostEvent& event)
{
    if (ov.mode != OverlayMode::Hidden || !ov.update_prompt->IsVisible() ||
        ov.update_prompt->choices.empty())
    {
        return false;
    }
    if (event.type == platform::HostEventType::FingerDown ||
        event.type == platform::HostEventType::FingerUp ||
        event.type == platform::HostEventType::FingerCanceled)
    {
        return HandlePromptFingerEvent(ov, event);
    }
    if (event.type == platform::HostEventType::MouseMotion ||
        event.type == platform::HostEventType::MouseButtonDown)
    {
        return HandlePromptMouseEvent(ov, event);
    }
    if (ResolveOverlayFocusOwner(ov) != OverlayFocusOwner::UpdateBanner)
    {
        return false;
    }
    if (event.type == platform::HostEventType::KeyDown)
    {
        return HandlePromptKeyEvent(ov, event.key.key);
    }
    return event.type == platform::HostEventType::GamepadButtonDown &&
           HandlePromptGamepadEvent(ov, event.gamepad.button);
}

} // namespace ui::detail
