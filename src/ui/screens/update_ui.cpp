#include "base/math.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{
constexpr float kFontPx = 16.0F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kPadEm = 1.3F;
constexpr float kGapEm = 0.8F;
constexpr float kCardMaxWidthPx = 640.0F;
constexpr float kCardMaxHeightPx = 500.0F;
constexpr float kRadiusEm = 0.6F;
constexpr float kHeadingEm = 1.7F;
constexpr float kBodyEm = 1.0F;
constexpr float kSmallEm = 0.86F;
constexpr float kActionHeightEm = 2.7F;
constexpr float kActionGapEm = 0.45F;
constexpr float kActionMinWidthEm = 9.0F;
constexpr float kActionPadEm = 2.2F;
constexpr float kFooterHeightEm = 2.4F;
constexpr float kFooterFontEm = 0.84F;
constexpr float kProgressHeightEm = 1.15F;
constexpr float kScrimAlpha = 0.58F;
constexpr float kInfoGapEm = 0.7F;
constexpr float kTextGapEm = 0.3F;
constexpr float kFooterPadEm = 0.5F;
constexpr std::size_t kMaxPromptNoteLines = 3U;
constexpr float kProgressCheck = 0.08F;
constexpr float kProgressDownload = 0.35F;
constexpr float kProgressVerify = 0.55F;
constexpr float kProgressExtract = 0.75F;
constexpr float kProgressApply = 0.92F;
constexpr float kProgressReady = 1.0F;
constexpr float kProgressFailed = 0.0F;

enum class UpdateAction : std::uint8_t
{
    UpdateNow = 0,
    Later,
    SkipVersion,
    Restart,
    Retry,
};

struct UpdateControl
{
    UpdateAction action = UpdateAction::Later;
    std::string label;
};

struct UpdateControls
{
    std::vector<UpdateControl> items;
};

struct ButtonRects
{
    std::vector<ui::Rect> rects;
    float height = 0.0F;
};

std::string UpdateText(const OverlayState& ov, std::string_view key, std::string_view fallback)
{
    const auto text = ov.localization.Text(key, fallback);
    return std::string(text);
}

void DrawTextLine(const ui::Canvas& c, const ui::Rect& area, float& y, std::string_view text,
                  float size, ui::Color4 color, const theme::UITheme& ui_theme, bool bold,
                  const char* probe)
{
    const std::string fitted = FitUIText(c, text, size, area.W(), ui_theme, bold);
    const ui::Vec2 measured = MeasureUIText(c, fitted, size, ui_theme, bold);
    DrawUIText(c, {area.x0, y}, size, color, 1.0F, fitted, ui_theme, bold);
    if (probe != nullptr)
    {
        c.Note(ui::ProbeKind::Label, probe, {area.x0, y, area.x0 + measured.x, y + measured.y});
    }
    y += measured.y + (size * kTextGapEm);
}

bool SafeUpdateMoment(const OverlayState& ov)
{
    return ov.mode == OverlayMode::MainMenu || ReadTitleMenu(ov).opacity > 0.0F;
}

std::string ActionLabel(UpdateAction action, const OverlayState& ov)
{
    switch (action)
    {
    case UpdateAction::UpdateNow:
        return UpdateText(ov, "update.update_now", "Update now");
    case UpdateAction::Later:
        return UpdateText(ov, "update.later", "Later");
    case UpdateAction::SkipVersion:
        return UpdateText(ov, "update.skip_version", "Skip this version");
    case UpdateAction::Restart:
        return UpdateText(ov, "update.restart", "Restart to update");
    case UpdateAction::Retry:
        break;
    }
    return UpdateText(ov, "update.retry", "Try Again");
}

void AppendControl(UpdateControls& controls, UpdateAction action, const OverlayState& ov)
{
    controls.items.push_back(UpdateControl{.action = action, .label = ActionLabel(action, ov)});
}

UpdateControls BuildUpdateControls(const OverlayState& ov)
{
    UpdateControls controls;
    if (ov.update.prompt_visible)
    {
        AppendControl(controls, UpdateAction::UpdateNow, ov);
        AppendControl(controls, UpdateAction::Later, ov);
        AppendControl(controls, UpdateAction::SkipVersion, ov);
        return controls;
    }
    if (ov.update.status.needs_restart)
    {
        AppendControl(controls, UpdateAction::Restart, ov);
        AppendControl(controls, UpdateAction::Later, ov);
    }
    else if (ov.update.status.phase == UpdateUIPhase::Failed)
    {
        if (ov.update.status.available)
        {
            AppendControl(controls, UpdateAction::Retry, ov);
        }
        AppendControl(controls, UpdateAction::Later, ov);
    }
    else if (ov.update.progress_visible)
    {
        AppendControl(controls, UpdateAction::Later, ov);
    }
    return controls;
}

void RunUpdateAction(OverlayState& ov, UpdateAction action)
{
    switch (action)
    {
    case UpdateAction::UpdateNow:
    case UpdateAction::Retry:
        RequestUpdateDownload(ov);
        break;
    case UpdateAction::Later:
        DismissUpdateCard(ov);
        break;
    case UpdateAction::SkipVersion:
        SkipUpdateVersion(ov);
        break;
    case UpdateAction::Restart:
        RequestUpdateRestart(ov);
        break;
    }
}

bool MoveUpdateFocus(int& focus, std::size_t count, ui::NavMask fired)
{
    const auto prev_mask = ui::Bit(ui::NavKey::Up) | ui::Bit(ui::NavKey::Left);
    const auto next_mask = ui::Bit(ui::NavKey::Down) | ui::Bit(ui::NavKey::Right);
    if ((fired & prev_mask) != 0U)
    {
        focus = focus > 0 ? focus - 1 : static_cast<int>(count) - 1;
        return true;
    }
    if ((fired & next_mask) != 0U)
    {
        focus = focus + 1 < static_cast<int>(count) ? focus + 1 : 0;
        return true;
    }
    return false;
}

void ApplyUpdateNav(OverlayState& ov, const UpdateControls& controls)
{
    if (ov.nav_fired == 0U)
    {
        return;
    }
    if (controls.items.empty())
    {
        if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
        {
            DismissUpdateCard(ov);
        }
        return;
    }
    int& focus = ov.update.progress_visible && !ov.update.prompt_visible ? ov.update.progress_focus
                                                                         : ov.update.focused_button;
    const auto count = controls.items.size();
    focus = core::Clamp(focus, 0, static_cast<int>(count) - 1);
    if (MoveUpdateFocus(focus, count, ov.nav_fired))
    {
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        RunUpdateAction(ov, controls.items[static_cast<std::size_t>(focus)].action);
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        DismissUpdateCard(ov);
    }
}

void FlushLineWord(const ui::Canvas& c, float size, float max_w, std::vector<std::string>& lines,
                   std::string& line, std::string& word)
{
    if (word.empty())
    {
        return;
    }
    std::string next = line.empty() ? word : (line + ' ' + word);
    if (!line.empty() && c.Measure(next, size).x > max_w)
    {
        lines.push_back(c.Fit(line, size, max_w));
        line = std::move(word);
    }
    else
    {
        line = std::move(next);
    }
    word.clear();
}

std::vector<std::string> WrapLines(const ui::Canvas& c, std::string_view text, float size,
                                   float max_w)
{
    std::vector<std::string> lines;
    std::string line;
    std::string word;
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\n')
        {
            FlushLineWord(c, size, max_w, lines, line, word);
            if (ch == '\n')
            {
                lines.push_back(c.Fit(line, size, max_w));
                line.clear();
            }
            continue;
        }
        word.push_back(ch);
    }
    FlushLineWord(c, size, max_w, lines, line, word);
    if (!line.empty())
    {
        lines.push_back(c.Fit(line, size, max_w));
    }
    if (lines.size() > kMaxPromptNoteLines)
    {
        lines.resize(kMaxPromptNoteLines);
    }
    return lines;
}

ButtonRects LayoutButtons(const ui::Canvas& c, const UpdateControls& controls, float x0, float y0,
                          float max_w, float f)
{
    ButtonRects out;
    const float h = f * kActionHeightEm;
    const float gap = f * kActionGapEm;
    float x = x0;
    float y = y0;
    for (const UpdateControl& control : controls.items)
    {
        const float text_w = c.Measure(control.label, f * kSmallEm, true).x;
        const float want = std::max(text_w + (f * kActionPadEm), f * kActionMinWidthEm);
        const float w = std::min(max_w, want);
        if (x > x0 && x + w > x0 + max_w)
        {
            x = x0;
            y += h + gap;
        }
        out.rects.push_back({x, y, x + w, y + h});
        x += w + gap;
    }
    out.height = out.rects.empty() ? 0.0F : ((y - y0) + h);
    return out;
}

float PhaseFraction(UpdateUIPhase phase)
{
    switch (phase)
    {
    case UpdateUIPhase::Checking:
        return kProgressCheck;
    case UpdateUIPhase::Downloading:
        return kProgressDownload;
    case UpdateUIPhase::Verifying:
        return kProgressVerify;
    case UpdateUIPhase::Extracting:
        return kProgressExtract;
    case UpdateUIPhase::Applying:
        return kProgressApply;
    case UpdateUIPhase::Ready:
        return kProgressReady;
    case UpdateUIPhase::Failed:
        return kProgressFailed;
    case UpdateUIPhase::Idle:
        break;
    }
    return kProgressFailed;
}

std::string ProgressHeading(const OverlayState& ov)
{
    const UpdateUIStatus& status = ov.update.status;
    if (status.needs_restart)
    {
        return UpdateText(ov, "update.ready_heading", "Update Ready");
    }
    if (status.phase == UpdateUIPhase::Failed)
    {
        return UpdateText(ov, "update.failed_heading", "Update Failed");
    }
    return UpdateText(ov, "update.progress_heading", "Updating Breath of Fire III");
}

std::string PromptHeading(const OverlayState& ov)
{
    if (!ov.update.status.latest_version.empty())
    {
        return std::format("{} {}", UpdateText(ov, "update.available_heading", "Update Available"),
                           ov.update.status.latest_version);
    }
    return UpdateText(ov, "update.available_heading", "Update Available");
}

ui::StatusTone CardTone(const OverlayState& ov)
{
    const UpdateUIStatus& status = ov.update.status;
    if (status.phase == UpdateUIPhase::Failed)
    {
        return ui::StatusTone::Error;
    }
    if (status.needs_restart || status.applied)
    {
        return ui::StatusTone::Success;
    }
    return ui::StatusTone::Info;
}

std::string CardBadgeText(const OverlayState& ov)
{
    const UpdateUIStatus& status = ov.update.status;
    if (status.phase == UpdateUIPhase::Failed)
    {
        return UpdateText(ov, "update.status_failed", "Needs attention");
    }
    if (status.needs_restart || status.applied)
    {
        return UpdateText(ov, "update.status_ready", "Ready");
    }
    return UpdateText(ov, "update.status_available", "Available");
}

void DrawUpdatePromptBody(const ui::Canvas& c, const ui::Rect& body, OverlayState& ov,
                          const theme::UITheme& ui_theme, float f, float& y)
{
    const UpdateUIStatus& status = ov.update.status;
    DrawTextLine(c, body, y, PromptHeading(ov), f * kHeadingEm, ui_theme.accent, ui_theme, true,
                 "update-heading");
    if (!status.current_version.empty() || !status.latest_version.empty())
    {
        const std::string versions = std::format(
            "{} -> {}", status.current_version.empty() ? "current" : status.current_version,
            status.latest_version.empty() ? "latest" : status.latest_version);
        DrawTextLine(c, body, y, versions, f * kBodyEm, ui_theme.text_secondary, ui_theme, false,
                     "update-versions");
    }
    if (!status.release_title.empty())
    {
        DrawTextLine(c, body, y, status.release_title, f * kBodyEm, ui_theme.text_primary, ui_theme,
                     true, nullptr);
    }
    if (!status.release_notes.empty())
    {
        for (const std::string& line : WrapLines(c, status.release_notes, f * kSmallEm, body.W()))
        {
            DrawTextLine(c, body, y, line, f * kSmallEm, ui_theme.text_secondary, ui_theme, false,
                         nullptr);
        }
    }
}

void DrawUpdateProgressBody(const ui::Canvas& c, const ui::Rect& body, OverlayState& ov,
                            const theme::UITheme& ui_theme, float f, float& y)
{
    const UpdateUIStatus& status = ov.update.status;
    DrawTextLine(c, body, y, ProgressHeading(ov), f * kHeadingEm, ui_theme.accent, ui_theme, true,
                 "update-heading");
    const std::string summary = UpdateStatusSummary(ov);
    DrawTextLine(c, body, y, summary, f * kBodyEm, ui_theme.text_secondary, ui_theme, false,
                 "update-summary");
    if (!status.message.empty() && status.message != summary)
    {
        for (const std::string& line : WrapLines(c, status.message, f * kSmallEm, body.W()))
        {
            DrawTextLine(c, body, y, line, f * kSmallEm,
                         status.phase == UpdateUIPhase::Failed ? ui_theme.danger
                                                               : ui_theme.text_secondary,
                         ui_theme, false, nullptr);
        }
    }
    const float bar_h = f * kProgressHeightEm;
    const ui::Rect bar{body.x0, y + (f * kInfoGapEm), body.x1, y + (f * kInfoGapEm) + bar_h};
    ui::DrawProgressBar(c,
                        {.bar = bar,
                         .label = {},
                         .fraction = PhaseFraction(status.phase),
                         .font = f * kSmallEm,
                         .radius = bar_h * kHalf,
                         .alpha = 1.0F,
                         .indeterminate = false,
                         .probe_name = "update-progress"},
                        ui_theme);
    y = bar.y1 + (f * kGapEm);
}

void DrawUpdateButtons(const ui::Canvas& c, const ButtonRects& buttons,
                       const UpdateControls& controls, OverlayState& ov,
                       const theme::UITheme& ui_theme, float f, bool pointer_moved)
{
    const ui::InputState in = c.Input();
    const bool progress_mode = ov.update.progress_visible && !ov.update.prompt_visible;
    int& focus = progress_mode ? ov.update.progress_focus : ov.update.focused_button;
    for (std::size_t i = 0U; i < controls.items.size() && i < buttons.rects.size(); ++i)
    {
        const ui::Rect& rect = buttons.rects[i];
        const bool hovered = rect.Contains(in.mouse_pos);
        if (hovered && (pointer_moved || in.mouse_left_clicked))
        {
            focus = static_cast<int>(i);
        }
        const bool focused = std::cmp_equal(i, focus);
        const bool primary = controls.items[i].action == UpdateAction::UpdateNow ||
                             controls.items[i].action == UpdateAction::Restart;
        const std::string probe_name = std::format("update-action-{}", i);
        DrawActionButton(c,
                         {.rect = rect,
                          .label = controls.items[i].label,
                          .probe_name = probe_name,
                          .font = f * kSmallEm,
                          .radius = f * kRadiusEm,
                          .alpha = 1.0F,
                          .focused = focused,
                          .hovered = hovered,
                          .primary = primary,
                          .disabled = false},
                         ui_theme);
        if (hovered && in.mouse_left_clicked)
        {
            RunUpdateAction(ov, controls.items[i].action);
        }
    }
}

ui::Rect CardRect(const ui::Canvas& c, float f)
{
    const ui::Rect safe = c.Frame().Safe();
    const float margin = f * kPadEm;
    const float w = std::min(std::max(1.0F, safe.W() - (margin * kDouble)), c.Px(kCardMaxWidthPx));
    const float h = std::min(std::max(1.0F, safe.H() - (margin * kDouble)), c.Px(kCardMaxHeightPx));
    const float x0 = safe.x0 + ((safe.W() - w) * kHalf);
    const float y0 = safe.y0 + ((safe.H() - h) * kHalf);
    return {x0, y0, x0 + w, y0 + h};
}

} // namespace

bool UpdateCardVisible(const OverlayState& ov) noexcept
{
    return ov.update.prompt_visible || ov.update.progress_visible;
}

std::string UpdateStatusSummary(const OverlayState& ov)
{
    const UpdateUIStatus& status = ov.update.status;
    switch (status.phase)
    {
    case UpdateUIPhase::Checking:
        return "Checking for updates…";
    case UpdateUIPhase::Downloading:
        return "Downloading update…";
    case UpdateUIPhase::Verifying:
        return "Verifying checksum…";
    case UpdateUIPhase::Extracting:
        return "Extracting update files…";
    case UpdateUIPhase::Applying:
        return "Installing update…";
    case UpdateUIPhase::Ready:
        return status.needs_restart ? "Update ready — restart to apply" : "Update ready";
    case UpdateUIPhase::Failed:
        return status.message.empty() ? "Update failed" : status.message;
    case UpdateUIPhase::Idle:
        break;
    }
    if (status.up_to_date)
    {
        return status.latest_version.empty()
                   ? "Up to date"
                   : std::format("Up to date ({})", status.latest_version);
    }
    if (status.available)
    {
        return std::format("Update {} available", status.latest_version);
    }
    return "Not checked yet";
}

void BeginManualUpdateCheck(OverlayState& ov)
{
    if (!ov.cfg.update_check_async)
    {
        ov.update.status.phase = UpdateUIPhase::Failed;
        ov.update.status.message = "Update checks are not available in this build";
        return;
    }
    if (ov.cfg.update_check_async())
    {
        ov.update.manual_check_pending = true;
        ov.update.status.phase = UpdateUIPhase::Checking;
        ov.update.status.message = "Checking for updates…";
    }
}

void ShowUpdateStartFailure(OverlayState& ov, std::string message)
{
    ov.update.prompt_visible = false;
    ov.update.progress_visible = true;
    ov.update.progress_focus = 0;
    ov.update.status.phase = UpdateUIPhase::Failed;
    ov.update.status.message = std::move(message);
}

void RequestUpdateDownload(OverlayState& ov)
{
    if (!ov.cfg.update_download_async)
    {
        ShowUpdateStartFailure(ov, "Updates are not available in this build");
        return;
    }
    if (!ov.cfg.update_download_async())
    {
        ShowUpdateStartFailure(ov, "Could not start update download");
        return;
    }
    ov.update.prompt_visible = false;
    ov.update.progress_visible = true;
    ov.update.progress_focus = 0;
    ov.update.status.phase = UpdateUIPhase::Downloading;
    ov.update.status.message = "Downloading update…";
}

void RequestUpdateRestart(OverlayState& ov)
{
    if (!ov.update.status.needs_restart || !ov.cfg.update_restart)
    {
        return;
    }
    if (ov.cfg.update_restart())
    {
        ov.update.prompt_visible = false;
        ov.update.progress_visible = false;
    }
}

void DismissUpdateCard(OverlayState& ov)
{
    ov.update.prompt_visible = false;
    ov.update.progress_visible = false;
    ov.update.later_dismissed = true;
}

void SkipUpdateVersion(OverlayState& ov)
{
    if (ov.cfg.settings != nullptr && !ov.update.status.latest_version.empty())
    {
        ov.cfg.settings->update_skip_version = ov.update.status.latest_version;
        SaveCurrentSettings(ov);
    }
    DismissUpdateCard(ov);
}

void PollUpdate(OverlayState& ov)
{
    if (!ov.cfg.update_status)
    {
        return;
    }
    ov.update.status = ov.cfg.update_status();
    if (!ov.update.auto_check_started && !ov.update.later_dismissed && ov.cfg.settings != nullptr &&
        ov.cfg.settings->update_check_automatically && ov.cfg.update_check_async)
    {
        ov.update.auto_check_started = true;
        (void)ov.cfg.update_check_async();
    }
    const UpdateUIStatus& status = ov.update.status;
    if (ov.update.manual_check_pending && status.phase != UpdateUIPhase::Checking &&
        !status.available)
    {
        ov.update.manual_check_pending = false;
    }
    if (ov.update.prompt_visible || ov.update.progress_visible || !status.available ||
        status.up_to_date || status.applied || status.needs_restart || !SafeUpdateMoment(ov))
    {
        return;
    }
    const bool skipped =
        ov.cfg.settings != nullptr && ov.cfg.settings->update_skip_version == status.latest_version;
    if (ov.update.manual_check_pending || (!skipped && !ov.update.later_dismissed))
    {
        ov.update.prompt_visible = true;
        ov.update.focused_button = 0;
        ov.update.manual_check_pending = false;
    }
}

void DrawUpdateOverlay(OverlayState& ov)
{
    if (!UpdateCardVisible(ov) || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas c(ov.active_backend, CurrentFrame(ov));
    DrawUpdateOverlay(ov, c, nullptr);
}

void ClampUpdateFocus(OverlayState& ov, const UpdateControls& controls)
{
    if (controls.items.empty())
    {
        return;
    }
    const int max_focus = static_cast<int>(controls.items.size()) - 1;
    if (ov.update.progress_visible && !ov.update.prompt_visible)
    {
        ov.update.progress_focus = core::Clamp(ov.update.progress_focus, 0, max_focus);
        return;
    }
    ov.update.focused_button = core::Clamp(ov.update.focused_button, 0, max_focus);
}

void DrawUpdateFooter(const ui::Canvas& c, OverlayState& ov, const ui::Rect& footer,
                      const theme::UITheme& ui_theme, float f)
{
    ui::DrawFooterHintBar(c,
                          {.area = footer,
                           .font = f * kFooterFontEm,
                           .hint_font = f * kFooterFontEm,
                           .status_font = f * kFooterFontEm,
                           .alpha = 1.0F,
                           .pad = f * kFooterPadEm,
                           .hints = ui::kUpdateModalHints,
                           .status = UpdateStatusSummary(ov),
                           .probe_name = "update-footer",
                           .draw_box = true},
                          ActiveDevice(ov), ov.bindings, ui_theme);
}

void DrawUpdateOverlay(OverlayState& ov, const ui::Canvas& c, const theme::UITheme* theme_override)
{
    if (!UpdateCardVisible(ov))
    {
        return;
    }
    const UpdateControls controls = BuildUpdateControls(ov);
    ClampUpdateFocus(ov, controls);
    ApplyUpdateNav(ov, controls);
    const ui::InputState in = c.Input();
    const bool pointer_moved =
        in.mouse_pos.x != ov.update.pointer.x || in.mouse_pos.y != ov.update.pointer.y;
    ov.update.pointer = in.mouse_pos;
    const theme::UITheme ui_theme = theme_override != nullptr ? *theme_override : ActiveTheme(ov);
    const float f = c.Px(kFontPx);
    const ui::Rect card = CardRect(c, f);
    const float pad = f * kPadEm;
    const ui::Rect inner{card.x0 + pad, card.y0 + pad, card.x1 - pad, card.y1 - pad};
    const float footer_h = f * kFooterHeightEm;
    const ui::Rect footer{inner.x0, inner.y1 - footer_h, inner.x1, inner.y1};
    const ui::Rect body{inner.x0, inner.y0 + (f * kSmallEm * kDouble) + (f * kInfoGapEm), inner.x1,
                        footer.y0 - (f * kGapEm)};
    c.Fill(c.Frame().Window(), ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, kScrimAlpha)));
    ui::DrawThemedPanel(c, card, ui_theme, 1.0F, f * kRadiusEm);
    c.Note(ui::ProbeKind::Region, "update-card", card);
    DrawStatusBadge(c,
                    {.pos = {inner.x0, inner.y0},
                     .text = CardBadgeText(ov),
                     .tone = CardTone(ov),
                     .font = f * kSmallEm},
                    ui_theme);
    float y = body.y0;
    if (ov.update.prompt_visible)
    {
        DrawUpdatePromptBody(c, body, ov, ui_theme, f, y);
    }
    else
    {
        DrawUpdateProgressBody(c, body, ov, ui_theme, f, y);
    }
    const float button_y = std::max(y + (f * kGapEm), body.y0);
    const ButtonRects buttons = LayoutButtons(c, controls, inner.x0, button_y, inner.W(), f);
    DrawUpdateButtons(c, buttons, controls, ov, ui_theme, f, pointer_moved);
    DrawUpdateFooter(c, ov, footer, ui_theme, f);
}

} // namespace engine::overlay_detail
