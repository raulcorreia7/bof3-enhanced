#include "base/math.h"
#include "base/raii.h"
#include "engine/settings/options.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{
constexpr float kFontPx = 16.0F;
constexpr float kMarginEm = 1.4F;
constexpr float kPadEm = 1.2F;
constexpr float kGapEm = 1.0F;
constexpr float kCardMaxWidthPx = 1010.0F;
constexpr float kCardMaxHeightPx = 630.0F;
constexpr float kRadiusEm = 0.55F;
constexpr float kHeadingEm = 2.05F;
constexpr float kBodyEm = 1.0F;
constexpr float kSmallEm = 0.82F;
constexpr float kBadgeEm = 0.78F;
constexpr float kActionHeightEm = 2.75F;
constexpr float kActionPadEm = 2.4F;
constexpr float kActionMinWidthEm = 9.5F;
constexpr float kActionGapEm = 0.45F;
constexpr float kFooterHeightEm = 2.5F;
constexpr float kFooterFontEm = 0.86F;
constexpr float kPathHeightEm = 2.8F;
constexpr float kStatusPadEm = 0.9F;
constexpr float kStatusLineEm = 1.35F;
constexpr float kIntroMinHeightEm = 4.8F;
constexpr float kDropMinHeightEm = 2.8F;
constexpr float kDropMaxHeightEm = 8.0F;
constexpr float kRecentHeadingEm = 1.3F;
constexpr float kRecentItemMinEm = 2.8F;
constexpr float kRecentItemMaxEm = 4.6F;
constexpr float kRecentPadEm = 0.6F;
constexpr float kLineGapEm = 0.32F;
constexpr float kBadgeGapEm = 0.35F;
constexpr float kStatusLineGapEm = 0.3F;
constexpr float kStatusTextGapEm = 0.1F;
constexpr float kAccentBarEm = 0.22F;
constexpr float kFocusBorderPx = 2.0F;
constexpr float kWideThresholdPx = 600.0F;
constexpr float kLeftColumnFrac = 0.56F;
constexpr float kLeftColumnHeightFrac = 0.60F;
constexpr float kRecentGapEm = 0.45F;
constexpr float kBadgeHeightScale = 1.2F;
constexpr float kLabelDetailLineEm = 1.35F;
constexpr float kMinCardSizePx = 1.0F;
constexpr float kNoneScale = 0.0F;
constexpr std::uint64_t kSuccessHoldNs = 650000000ULL;
constexpr ui::Color4 kSuccessToneColor{0.596F, 0.765F, 0.475F, 1.0F};
constexpr ui::Color4 kWarningToneColor{0.898F, 0.753F, 0.482F, 1.0F};
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr std::size_t kMaxRecentDiscs = 4U;
constexpr std::size_t kMaxStatusLines = 2U;
constexpr unsigned char kAsciiPrintableMin = 0x20U;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

enum class PickerAction : std::uint8_t
{
    ChooseImage = 0,
    ChooseFolder,
    EnterPath,
    Play,
    TryAgain,
    OpenLog,
    Exit,
};

struct PickerControl
{
    PickerAction action = PickerAction::ChooseImage;
    std::size_t recent_index = 0U;
    std::string label;
    bool recent = false;
};

struct PickerControls
{
    std::vector<PickerControl> items;
    std::size_t action_count = 0U;
};

struct ButtonRows
{
    std::vector<ui::Rect> rects;
    float height = 0.0F;
};

struct PickerLayout
{
    ui::Rect card;
    ui::Rect left;
    ui::Rect right;
    ui::Rect intro;
    ui::Rect dropzone;
    ui::Rect status;
    ui::Rect path;
    ui::Rect footer;
    ui::Rect recent_area;
    std::vector<ui::Rect> action_rects;
    std::vector<ui::Rect> recent_rects;
};

std::string PickerText(const OverlayState& ov, std::string_view key, std::string_view fallback)
{
    const auto text = ov.localization.Text(key, fallback);
    return std::string(text);
}

void OnBootDialogResult(void* userdata, const char* const* filelist, int filter)
{
    (void)filter;
    auto* boot = static_cast<BootPromptState*>(userdata);
    if (boot == nullptr || filelist == nullptr || filelist[0] == nullptr)
    {
        return;
    }
    const std::scoped_lock lock(boot->dialog_mutex);
    boot->pending_path = filelist[0];
}

void SetPathInputActive(OverlayState& ov, bool active)
{
    ov.boot.editing_path = active;
    if (active)
    {
        ov.boot.path_input.clear();
    }
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(active);
    }
}

void PasteClipboardToBootPath(OverlayState& ov)
{
    const core::UniqueHandle<char, SDLFreeDeleter> clip(SDL_GetClipboardText());
    if (!clip)
    {
        return;
    }
    for (const char* p = clip.get(); *p != '\0'; ++p)
    {
        if (static_cast<unsigned char>(*p) >= kAsciiPrintableMin)
        {
            ov.boot.path_input.push_back(*p);
        }
    }
}

std::optional<std::string> StatusBadgeWords(BootValidationKind validation, const OverlayState& ov)
{
    switch (validation)
    {
    case BootValidationKind::Success:
        return PickerText(ov, "boot.status_ready", "Ready");
    case BootValidationKind::Error:
        return PickerText(ov, "boot.status_error", "Needs attention");
    case BootValidationKind::Warning:
        return PickerText(ov, "boot.status_warning", "Disc needed");
    case BootValidationKind::None:
        break;
    }
    return std::nullopt;
}

std::string ActionLabel(PickerAction action, const OverlayState& ov)
{
    switch (action)
    {
    case PickerAction::ChooseImage:
        return PickerText(ov, "boot.choose_image", "Choose Disc Image…");
    case PickerAction::ChooseFolder:
        return PickerText(ov, "boot.choose_folder", "Choose Folder…");
    case PickerAction::EnterPath:
        return PickerText(ov, "boot.enter_path", "Enter Path");
    case PickerAction::Play:
        return PickerText(ov, "boot.play", "Play");
    case PickerAction::TryAgain:
        return PickerText(ov, "boot.try_again", "Try Again");
    case PickerAction::OpenLog:
        return PickerText(ov, "boot.open_log", "Open Log");
    case PickerAction::Exit:
        break;
    }
    return PickerText(ov, "boot.exit", "Exit");
}

void AppendControl(PickerControls& controls, PickerAction action, const OverlayState& ov)
{
    controls.items.push_back(PickerControl{.action = action, .label = ActionLabel(action, ov)});
}

void AppendActionControls(PickerControls& controls, const OverlayState& ov)
{
    if (ov.boot.validation == BootValidationKind::Success)
    {
        AppendControl(controls, PickerAction::Play, ov);
        AppendControl(controls, PickerAction::Exit, ov);
    }
    else
    {
        AppendControl(controls, PickerAction::ChooseImage, ov);
        AppendControl(controls, PickerAction::ChooseFolder, ov);
        AppendControl(controls, PickerAction::EnterPath, ov);
        if (ov.boot.validation == BootValidationKind::Error && !ov.boot.attempted_path.empty())
        {
            AppendControl(controls, PickerAction::TryAgain, ov);
        }
        if (!ov.boot.log_path.empty())
        {
            AppendControl(controls, PickerAction::OpenLog, ov);
        }
        AppendControl(controls, PickerAction::Exit, ov);
    }
    controls.action_count = controls.items.size();
}

void AppendRecentControls(PickerControls& controls, const OverlayState& ov)
{
    for (std::size_t i = 0U; i < ov.boot.recent_discs.size() && i < kMaxRecentDiscs; ++i)
    {
        const BootDiscEntry& entry = ov.boot.recent_discs[i];
        controls.items.push_back(PickerControl{.action = PickerAction::ChooseImage,
                                               .recent_index = i,
                                               .label = entry.label,
                                               .recent = true});
    }
}

PickerControls BuildPickerControls(const OverlayState& ov)
{
    PickerControls controls;
    AppendActionControls(controls, ov);
    AppendRecentControls(controls, ov);
    return controls;
}

void OpenLogFolder(const OverlayState& ov)
{
    std::error_code ec;
    std::filesystem::path folder = ov.boot.log_path;
    if (!folder.empty() && !std::filesystem::is_directory(folder, ec))
    {
        folder = folder.parent_path();
    }
    if (folder.empty())
    {
        folder = ExecutableDir();
    }
    (void)frontend::OpenDirectoryUrl(folder);
}

void RunPickerAction(OverlayState& ov, PickerAction action)
{
    switch (action)
    {
    case PickerAction::ChooseImage:
        OpenDiscPickerDialog(ov, false);
        break;
    case PickerAction::ChooseFolder:
        OpenDiscPickerDialog(ov, true);
        break;
    case PickerAction::EnterPath:
        SetPathInputActive(ov, !ov.boot.editing_path);
        break;
    case PickerAction::Play:
        ov.boot.accepted = true;
        break;
    case PickerAction::TryAgain:
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = ov.boot.attempted_path;
        break;
    }
    case PickerAction::OpenLog:
        OpenLogFolder(ov);
        break;
    case PickerAction::Exit:
        DismissBootPrompt(ov);
        break;
    }
}

void RunPickerControl(OverlayState& ov, const PickerControl& control)
{
    if (control.recent)
    {
        if (control.recent_index >= ov.boot.recent_discs.size())
        {
            return;
        }
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = ov.boot.recent_discs[control.recent_index].path;
        return;
    }
    RunPickerAction(ov, control.action);
}

void ApplyPickerNav(OverlayState& ov, const PickerControls& controls)
{
    if (ov.boot.editing_path || controls.items.empty() || ov.nav_fired == 0U)
    {
        return;
    }
    int& focus = ov.boot.picker_focus;
    focus = core::Clamp(focus, 0, static_cast<int>(controls.items.size()) - 1);
    const auto prev_mask = ui::Bit(ui::NavKey::Up) | ui::Bit(ui::NavKey::Left);
    const auto next_mask = ui::Bit(ui::NavKey::Down) | ui::Bit(ui::NavKey::Right);
    if ((ov.nav_fired & prev_mask) != 0U)
    {
        focus = focus > 0 ? focus - 1 : static_cast<int>(controls.items.size()) - 1;
    }
    else if ((ov.nav_fired & next_mask) != 0U)
    {
        focus = focus + 1 < static_cast<int>(controls.items.size()) ? focus + 1 : 0;
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        RunPickerControl(ov, controls.items[static_cast<std::size_t>(focus)]);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        DismissBootPrompt(ov);
    }
}

void FlushStatusWord(const ui::Canvas& c, float size, float max_w, std::vector<std::string>& lines,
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

std::vector<std::string> WrapStatusLines(const ui::Canvas& c, std::string_view text, float size,
                                         float max_w)
{
    std::vector<std::string> lines;
    std::string line;
    std::string word;
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\n')
        {
            FlushStatusWord(c, size, max_w, lines, line, word);
            if (ch == '\n')
            {
                lines.push_back(c.Fit(line, size, max_w));
                line.clear();
            }
            continue;
        }
        word.push_back(ch);
    }
    FlushStatusWord(c, size, max_w, lines, line, word);
    if (!line.empty())
    {
        lines.push_back(c.Fit(line, size, max_w));
    }
    if (lines.size() > kMaxStatusLines)
    {
        lines.resize(kMaxStatusLines);
    }
    return lines;
}

ButtonRows LayoutActionButtons(const ui::Canvas& c, const PickerControls& controls, float x0,
                               float y0, float max_w, float f)
{
    ButtonRows out;
    const float h = f * kActionHeightEm;
    const float gap = f * kActionGapEm;
    float x = x0;
    float y = y0;
    for (std::size_t i = 0U; i < controls.action_count; ++i)
    {
        const std::string& label = controls.items[i].label;
        const float text_w = c.Measure(label, f * kSmallEm, true).x;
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

std::size_t VisibleRecentCount(const OverlayState& ov)
{
    return std::min(ov.boot.recent_discs.size(), kMaxRecentDiscs);
}

float StatusCardHeight(const std::vector<std::string>& lines, float f)
{
    const float pad = f * kStatusPadEm;
    const float badge_h = (f * kBadgeEm * kDouble) + (f * kBadgeGapEm);
    const float heading_h = f * kStatusLineEm;
    return (pad * kDouble) + badge_h + (f * kStatusLineGapEm) + heading_h +
           (static_cast<float>(lines.size()) * f * kStatusLineEm);
}

void LayoutPickerColumns(PickerLayout& lay, const ui::Canvas& c, float f)
{
    const ui::Rect safe = c.Frame().Safe();
    const float margin = f * kMarginEm;
    const float pad = f * kPadEm;
    const float gap = f * kGapEm;
    const float card_w =
        std::min(std::max(kMinCardSizePx, safe.W() - (margin * kDouble)), c.Px(kCardMaxWidthPx));
    const float card_h =
        std::min(std::max(kMinCardSizePx, safe.H() - (margin * kDouble)), c.Px(kCardMaxHeightPx));
    const float cx = safe.x0 + ((safe.W() - card_w) * kHalf);
    const float cy = safe.y0 + ((safe.H() - card_h) * kHalf);
    lay.card = {cx, cy, cx + card_w, cy + card_h};
    const float footer_h = f * kFooterHeightEm;
    lay.footer = {lay.card.x0 + pad, lay.card.y1 - pad - footer_h, lay.card.x1 - pad,
                  lay.card.y1 - pad};
    const ui::Rect body{lay.card.x0 + pad, lay.card.y0 + pad, lay.card.x1 - pad,
                        lay.footer.y0 - (gap * kHalf)};
    if (body.W() >= c.Px(kWideThresholdPx))
    {
        const float left_w = (body.W() - gap) * kLeftColumnFrac;
        lay.left = {body.x0, body.y0, body.x0 + left_w, body.y1};
        lay.right = {lay.left.x1 + gap, body.y0, body.x1, body.y1};
    }
    else
    {
        const float left_h = (body.H() - gap) * kLeftColumnHeightFrac;
        lay.left = {body.x0, body.y0, body.x1, body.y0 + left_h};
        lay.right = {body.x0, lay.left.y1 + gap, body.x1, body.y1};
    }
}

void LayoutPickerLeft(PickerLayout& lay, const ui::Canvas& c, const OverlayState& ov, float f,
                      const PickerControls& controls, const std::vector<std::string>& status_lines)
{
    const float gap = f * kGapEm;
    const float intro_h = f * kIntroMinHeightEm;
    lay.intro = {lay.left.x0, lay.left.y0, lay.left.x1, lay.left.y0 + intro_h};
    const ButtonRows rows =
        LayoutActionButtons(c, controls, lay.left.x0, lay.intro.y1, lay.left.W(), f);
    const float path_h = ov.boot.editing_path ? (f * kPathHeightEm) : kNoneScale;
    const float status_h = ov.boot.validation == BootValidationKind::None
                               ? kNoneScale
                               : StatusCardHeight(status_lines, f);
    const float non_drop = intro_h + rows.height + path_h + status_h;
    const float drop_h = std::clamp(lay.left.H() - non_drop - (gap * 3.0F), f * kDropMinHeightEm,
                                    f * kDropMaxHeightEm);
    lay.action_rects = rows.rects;
    const float action_y = lay.intro.y1 + gap;
    for (ui::Rect& r : lay.action_rects)
    {
        r.y0 += action_y - lay.intro.y1;
        r.y1 += action_y - lay.intro.y1;
    }
    float y = action_y + rows.height;
    lay.dropzone = {lay.left.x0, y + gap, lay.left.x1, y + gap + drop_h};
    y = lay.dropzone.y1;
    if (status_h > kNoneScale)
    {
        lay.status = {lay.left.x0, y + gap, lay.left.x1, y + gap + status_h};
        y = lay.status.y1;
    }
    if (path_h > kNoneScale)
    {
        lay.path = {lay.left.x0, y + gap, lay.left.x1, y + gap + path_h};
    }
}

void LayoutPickerRecent(PickerLayout& lay, const OverlayState& ov, float f)
{
    const std::size_t recent_count = VisibleRecentCount(ov);
    const float right_pad = f * kRecentPadEm;
    lay.recent_area = {lay.right.x0 + right_pad, lay.right.y0 + right_pad, lay.right.x1 - right_pad,
                       lay.right.y1 - right_pad};
    const float list_top = lay.recent_area.y0 + (f * (kRecentHeadingEm + kRecentPadEm));
    const float list_h = std::max(0.0F, lay.recent_area.y1 - list_top);
    if (recent_count == 0U || list_h <= 0.0F)
    {
        return;
    }
    const float item_gap = f * kRecentGapEm;
    const float item_h = std::clamp((list_h - (item_gap * static_cast<float>(recent_count - 1U))) /
                                        static_cast<float>(recent_count),
                                    f * kRecentItemMinEm, f * kRecentItemMaxEm);
    float item_y = list_top;
    for (std::size_t i = 0U; i < recent_count; ++i)
    {
        lay.recent_rects.push_back(
            {lay.recent_area.x0, item_y, lay.recent_area.x1, item_y + item_h});
        item_y += item_h + item_gap;
    }
}

PickerLayout LayoutPicker(const ui::Canvas& c, const OverlayState& ov, float f,
                          const PickerControls& controls,
                          const std::vector<std::string>& status_lines)
{
    PickerLayout lay;
    LayoutPickerColumns(lay, c, f);
    LayoutPickerLeft(lay, c, ov, f, controls, status_lines);
    LayoutPickerRecent(lay, ov, f);
    return lay;
}

void DrawPickerBackdrop(const ui::Canvas& c, const theme::UITheme& ui_theme)
{
    const ui::Rect window = c.Frame().Window();
    c.Fill(window, ui::Color(ui_theme.backdrop));
    const ui::Color4 top = ui_theme.rail;
    const ui::Color4 bottom = ui_theme.backdrop;
    c.FillMultiColor(window, ui::Color(top), ui::Color(top), ui::Color(bottom), ui::Color(bottom));
    const ui::Rect glow{c.Frame().Safe().x0, 0.0F, c.Frame().Safe().x1,
                        c.Frame().Safe().y0 + (c.Frame().Safe().H() * 0.32F)};
    c.FillMultiColor(glow, ui::Color(ui_theme.accent_tint), ui::Color(ui_theme.accent_tint),
                     ui::Color(ui::Color4{0.0F, 0.0F, 0.0F, 0.0F}),
                     ui::Color(ui::Color4{0.0F, 0.0F, 0.0F, 0.0F}));
}

void DrawTextLine(const ui::Canvas& c, const ui::Rect& area, float& y, std::string_view text,
                  float size, ui::Color4 color, const theme::UITheme& ui_theme, bool bold,
                  const char* probe)
{
    const std::string fitted = FitUIText(c, text, size, area.W(), ui_theme, bold);
    DrawUIText(c, {area.x0, y}, size, color, 1.0F, fitted, ui_theme, bold);
    if (probe != nullptr)
    {
        c.Note(ui::ProbeKind::Label, probe,
               {area.x0, y, area.x0 + MeasureUIText(c, fitted, size, ui_theme, bold).x,
                y + MeasureUIText(c, fitted, size, ui_theme, bold).y});
    }
    y += MeasureUIText(c, fitted, size, ui_theme, bold).y + (size * kLineGapEm);
}

void DrawPickerIntro(const ui::Canvas& c, const ui::Rect& area, const OverlayState& ov,
                     const theme::UITheme& ui_theme, float f)
{
    float y = area.y0;
    const std::string setup = PickerText(ov, "boot.setup_badge", "FIRST-RUN SETUP");
    DrawStatusBadge(
        c, {.pos = {area.x0, y}, .text = setup, .tone = ui::StatusTone::Info, .font = f * kBadgeEm},
        ui_theme);
    y += (f * kBadgeEm * kDouble) + (f * kBadgeGapEm);
    const std::string title = ov.boot.title.empty()
                                  ? PickerText(ov, "boot.default_title", "Breath of Fire III")
                                  : ov.boot.title;
    DrawTextLine(c, area, y, title, f * kHeadingEm, ui_theme.accent, ui_theme, true, "boot-title");
    const std::string requirement =
        PickerText(ov, "boot.requirement", "Bring your own USA PS1 disc (SLUS-00422).");
    DrawTextLine(c, area, y, requirement, f * kBodyEm, ui_theme.text_secondary, ui_theme, false,
                 "boot-requirement");
    const std::string subtitle =
        ov.boot.subtitle.empty()
            ? PickerText(ov, "boot.formats", "USA release • .cue, .bin, .iso, folder or BIN folder")
            : PickerText(
                  ov, "boot.requirement_serial",
                  std::format("{} • .cue, .bin, .iso, folder or BIN folder", ov.boot.subtitle));
    DrawTextLine(c, area, y, subtitle, f * kSmallEm, ui_theme.text_muted, ui_theme, false, nullptr);
}

void DrawPickerDropZone(const ui::Canvas& c, const ui::Rect& area, const OverlayState& ov,
                        const theme::UITheme& ui_theme, float f)
{
    const std::string title = ov.boot.drag_over
                                  ? PickerText(ov, "boot.drop_active", "Release to use this disc")
                                  : PickerText(ov, "boot.drop_title", "Drop your disc here");
    const std::string hint =
        PickerText(ov, "boot.drop_hint",
                   "USA .cue, .bin, .iso, extracted folder or BIN folder • click to browse");
    DrawDropZone(c,
                 {.zone = area,
                  .title = title,
                  .hint = hint,
                  .font = f,
                  .radius = f * kRadiusEm,
                  .alpha = 1.0F,
                  .drag_over = ov.boot.drag_over,
                  .disabled = false,
                  .probe_name = "dropzone"},
                 ui_theme);
    if (ov.boot.drag_over)
    {
        c.Border(area, ui::Color(ui_theme.accent), kFocusBorderPx, f * kRadiusEm);
        c.Note(ui::ProbeKind::Region, "drag-over", area);
    }
}

void DrawPickerPathBox(const ui::Canvas& c, const ui::Rect& box, const OverlayState& ov,
                       const theme::UITheme& ui_theme, float f)
{
    DrawUIBox(c, box, ui_theme, 1.0F, f * kRadiusEm, true);
    const std::string placeholder =
        PickerText(ov, "boot.path_placeholder",
                   "Paste a .cue, .bin, .iso or extracted folder path, then press Enter");
    const std::string display =
        ov.boot.path_input.empty() ? placeholder : (ov.boot.path_input + "_");
    const std::string fitted =
        FitUIText(c, display, f * kSmallEm, box.W() - (f * kDouble), ui_theme);
    DrawUIText(c,
               {box.x0 + (f * kHalf),
                box.y0 + ((box.H() - MeasureUIText(c, fitted, f * kSmallEm, ui_theme).y) * kHalf)},
               f * kSmallEm,
               ov.boot.path_input.empty() ? ui_theme.text_muted : ui_theme.text_primary, 1.0F,
               fitted, ui_theme);
    c.Note(ui::ProbeKind::Region, "boot-path", box);
}

ui::StatusTone ValidationTone(BootValidationKind validation) noexcept
{
    if (validation == BootValidationKind::Success)
    {
        return ui::StatusTone::Success;
    }
    if (validation == BootValidationKind::Error)
    {
        return ui::StatusTone::Error;
    }
    return ui::StatusTone::Warning;
}

ui::Color4 ValidationToneColor(ui::StatusTone tone, const theme::UITheme& ui_theme) noexcept
{
    if (tone == ui::StatusTone::Success)
    {
        return kSuccessToneColor;
    }
    if (tone == ui::StatusTone::Error)
    {
        return ui_theme.danger;
    }
    return kWarningToneColor;
}

void DrawPickerStatus(const ui::Canvas& c, const ui::Rect& area, const OverlayState& ov,
                      const std::vector<std::string>& lines, const theme::UITheme& ui_theme,
                      float f)
{
    if (area.Empty() || ov.boot.validation == BootValidationKind::None)
    {
        return;
    }
    const float pad = f * kStatusPadEm;
    const ui::StatusTone tone = ValidationTone(ov.boot.validation);
    const ui::Color4 tone_col = ValidationToneColor(tone, ui_theme);
    DrawUIBox(c, area, ui_theme, 1.0F, f * kRadiusEm, false);
    c.Fill({area.x0, area.y0, area.x0 + (f * kAccentBarEm), area.y1}, ui::Color(tone_col),
           f * kRadiusEm);
    const std::string words = StatusBadgeWords(ov.boot.validation, ov).value_or(std::string{});
    (void)DrawStatusBadge(
        c,
        {.pos = {area.x0 + pad, area.y0 + pad}, .text = words, .tone = tone, .font = f * kBadgeEm},
        ui_theme);
    float y = area.y0 + pad + (f * kBadgeEm * kDouble) + (f * kStatusTextGapEm);
    const std::string heading =
        ov.boot.validation_heading.empty() ? words : ov.boot.validation_heading;
    DrawTextLine(c, ui::Rect{area.x0 + pad, y, area.x1 - pad, area.y1}, y, heading, f * kBodyEm,
                 tone_col, ui_theme, true, "boot-status-heading");
    for (const std::string& line : lines)
    {
        DrawTextLine(c, ui::Rect{area.x0 + pad, y, area.x1 - pad, area.y1}, y, line, f * kSmallEm,
                     ui_theme.text_secondary, ui_theme, false, nullptr);
    }
    c.Note(ui::ProbeKind::Region, "validation-card", area);
}

void DrawPickerActions(const ui::Canvas& c, const PickerLayout& lay, const PickerControls& controls,
                       OverlayState& ov, const theme::UITheme& ui_theme, float f)
{
    const ui::InputState in = c.Input();
    for (std::size_t i = 0U; i < controls.action_count && i < lay.action_rects.size(); ++i)
    {
        const ui::Rect& rect = lay.action_rects[i];
        const bool focused = std::cmp_equal(i, ov.boot.picker_focus);
        const bool hovered = rect.Contains(in.mouse_pos);
        const bool primary = controls.items[i].action == PickerAction::Play ||
                             controls.items[i].action == PickerAction::ChooseImage;
        DrawActionButton(c,
                         {.rect = rect,
                          .label = controls.items[i].label,
                          .probe_name = {},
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
            ov.boot.picker_focus = static_cast<int>(i);
            RunPickerAction(ov, controls.items[i].action);
        }
    }
}

void DrawRecentBadge(const ui::Canvas& c, const ui::Rect& rect, bool exists,
                     const theme::UITheme& ui_theme, float f)
{
    const std::string text = exists ? "Found" : "Missing";
    const float size = f * kBadgeEm;
    const float w = MeasureStatusBadge(c, text, size);
    const float h = (MeasureUIText(c, text, size, ui_theme, true).y) + (size * kBadgeHeightScale);
    DrawStatusBadge(c,
                    {.pos = {rect.x1 - w, rect.y0},
                     .text = text,
                     .tone = exists ? ui::StatusTone::Success : ui::StatusTone::Warning,
                     .font = size},
                    ui_theme);
    (void)h;
}

void DrawRecentItem(const ui::Canvas& c, const ui::Rect& rect, const BootDiscEntry& entry,
                    std::size_t index, std::size_t control_index, const OverlayState& ov,
                    const theme::UITheme& ui_theme, float f)
{
    const ui::InputState in = c.Input();
    const bool focused = std::cmp_equal(control_index, ov.boot.picker_focus);
    const bool hovered = rect.Contains(in.mouse_pos);
    DrawUIBox(c, rect, ui_theme, 1.0F, f * kRadiusEm, focused || hovered);
    const float pad = f * kRecentPadEm;
    DrawRecentBadge(c, {rect.x1 - pad, rect.y1 - (f * kBadgeEm * kDouble)}, entry.exists, ui_theme,
                    f);
    const float max_w = rect.W() - (pad * kDouble) - (f * 5.2F);
    const std::string name = FitUIText(c, entry.label, f * kSmallEm, max_w, ui_theme, true);
    DrawUIText(c, {rect.x0 + pad, rect.y0 + pad}, f * kSmallEm, ui_theme.text_primary, 1.0F, name,
               ui_theme, true);
    c.Note(ui::ProbeKind::Label, name,
           {rect.x0 + pad, rect.y0 + pad,
            rect.x0 + pad + MeasureUIText(c, name, f * kSmallEm, ui_theme, true).x,
            rect.y0 + pad + (f * kSmallEm)});
    const std::string detail =
        FitUIText(c, entry.detail, f * kSmallEm, rect.W() - (pad * kDouble), ui_theme);
    DrawUIText(c, {rect.x0 + pad, rect.y0 + pad + (f * kSmallEm * kLabelDetailLineEm)},
               f * kSmallEm, ui_theme.text_secondary, 1.0F, detail, ui_theme);
    if (focused)
    {
        DrawFocusFrame(c, rect, ui_theme, 1.0F, f * kRadiusEm, true);
        c.Note(ui::ProbeKind::Region, "focus", rect);
    }
    c.Note(ui::ProbeKind::Region, std::format("recent-{}", index), rect);
}

void DrawPickerRecents(const ui::Canvas& c, const PickerLayout& lay, const PickerControls& controls,
                       OverlayState& ov, const theme::UITheme& ui_theme, float f)
{
    DrawUIBox(c, lay.recent_area, ui_theme, 1.0F, f * kRadiusEm, false);
    const float pad = f * kRecentPadEm;
    const std::string heading = PickerText(ov, "boot.recent_title", "Recent & Detected Discs");
    DrawSectionHeader(c,
                      {lay.recent_area.x0 + pad, lay.recent_area.y0, lay.recent_area.x1 - pad,
                       lay.recent_area.y0 + (f * kRecentHeadingEm)},
                      heading, f * kBodyEm, 0.0F, 1.0F, ui_theme, true, true);
    const std::size_t count = VisibleRecentCount(ov);
    if (count == 0U)
    {
        const ui::Rect empty{lay.recent_area.x0 + pad,
                             lay.recent_area.y0 + (f * kRecentHeadingEm) + pad,
                             lay.recent_area.x1 - pad, lay.recent_area.y1 - pad};
        DrawEmptyState(c,
                       {.area = empty,
                        .title = PickerText(ov, "boot.recent_empty", "No recent discs yet"),
                        .help = PickerText(ov, "boot.recent_empty_help",
                                           "Choose a disc or drop it here; it will be remembered."),
                        .font = f * kSmallEm},
                       ui_theme);
        return;
    }
    const ui::InputState in = c.Input();
    for (std::size_t i = 0U; i < count && i < lay.recent_rects.size(); ++i)
    {
        const std::size_t control_index = controls.action_count + i;
        const ui::Rect& rect = lay.recent_rects[i];
        DrawRecentItem(c, rect, ov.boot.recent_discs[i], i, control_index, ov, ui_theme, f);
        if (rect.Contains(in.mouse_pos) && in.mouse_left_clicked)
        {
            ov.boot.picker_focus = static_cast<int>(control_index);
            RunPickerControl(ov, controls.items[control_index]);
        }
    }
}

void DrawPickerFooter(const ui::Canvas& c, const ui::Rect& area, OverlayState& ov,
                      const theme::UITheme& ui_theme, float f)
{
    const std::string status =
        ov.boot.editing_path
            ? PickerText(ov, "boot.footer_path", "Enter confirms • Esc returns")
            : PickerText(ov, "boot.footer_status", "Mouse, keyboard or controller");
    DrawFooterHintBar(c,
                      {.area = area,
                       .font = f * kFooterFontEm,
                       .hint_font = f * kFooterFontEm,
                       .status_font = f * kFooterFontEm,
                       .alpha = 1.0F,
                       .pad = f * kRecentPadEm,
                       .hints = ui::kPickerHints,
                       .status = status,
                       .probe_name = "boot-footer",
                       .draw_box = true},
                      ActiveDevice(ov), ov.bindings, ui_theme);
}

} // namespace

void OpenDiscPickerDialog(OverlayState& ov, bool folder)
{
    if (folder)
    {
        SDL_ShowOpenFolderDialog(OnBootDialogResult, &ov.boot, ov.window, nullptr, false);
        return;
    }
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso"},
        {"All files", "*"},
    }};
    SDL_ShowOpenFileDialog(OnBootDialogResult, &ov.boot, ov.window, kFilters.data(),
                           static_cast<int>(kFilters.size()), nullptr, false);
}

void DismissBootPrompt(OverlayState& ov)
{
    SetPathInputActive(ov, false);
    ov.boot.drag_over = false;
    if (ov.boot.validation == BootValidationKind::Success && !ov.boot.validated_path.empty())
    {
        ov.boot.accepted = true;
        return;
    }
    ov.boot.dismissed = true;
}

bool TryAcceptPendingBootDisc(OverlayState& ov)
{
    std::filesystem::path candidate;
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        candidate = std::exchange(ov.boot.pending_path, {});
    }
    if (candidate.empty() || ov.boot.check == nullptr)
    {
        return false;
    }
    ov.boot.attempted_path = candidate;
    const std::string error = (*ov.boot.check)(candidate);
    if (error.empty())
    {
        ov.boot.validation = BootValidationKind::Success;
        ov.boot.picker_focus = 0;
        ov.boot.validated_path = candidate;
        ov.boot.validation_heading = PickerText(ov, "boot.success_heading", "Disc verified");
        ov.boot.validation_detail = std::format(
            "{} ({})",
            ov.boot.title.empty() ? PickerText(ov, "boot.default_title", "Breath of Fire III")
                                  : ov.boot.title,
            ov.boot.subtitle.empty()
                ? PickerText(ov, "boot.success_detail", "Supported disc recognized")
                : ov.boot.subtitle);
        ov.boot.message.clear();
        ov.boot.success_deadline_ns = SDL_GetTicksNS() + kSuccessHoldNs;
        SetPathInputActive(ov, false);
        ov.boot.drag_over = false;
        return false;
    }
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.picker_focus = 0;
    ov.boot.validated_path.clear();
    ov.boot.validation_heading = PickerText(ov, "boot.error_heading", "Could not use that disc");
    ov.boot.validation_detail = error;
    ov.boot.message = error;
    ov.boot.success_deadline_ns = 0U;
    ov.boot.drag_over = false;
    return false;
}

void AddRememberedRecent(OverlayState& ov, const Settings& settings)
{
    if (settings.disc.empty())
    {
        return;
    }
    std::error_code ec;
    ov.boot.recent_discs.push_back({.path = settings.disc,
                                    .label = PickerText(ov, "boot.remembered", "Remembered disc"),
                                    .detail = settings.disc.generic_string(),
                                    .exists = std::filesystem::exists(settings.disc, ec)});
}

bool HasRecentPath(const OverlayState& ov, const std::filesystem::path& path)
{
    return std::ranges::any_of(ov.boot.recent_discs,
                               [&](const BootDiscEntry& entry) { return entry.path == path; });
}

void AddCandidateRecents(OverlayState& ov, const Settings& settings)
{
    std::error_code ec;
    const auto candidates =
        DiscCandidates(settings, ExecutableDir(), std::filesystem::current_path(ec));
    static constexpr std::array<std::string_view, 2> kCandidateLabels = {
        "Next to executable",
        "Current folder",
    };
    std::size_t label_index = 0U;
    for (const std::filesystem::path& candidate : candidates)
    {
        if (candidate.empty() || candidate == settings.disc || HasRecentPath(ov, candidate))
        {
            continue;
        }
        const std::string fallback =
            label_index < kCandidateLabels.size()
                ? std::string(kCandidateLabels[label_index])
                : PickerText(ov, "boot.detected_other", "Detected location");
        const std::string key = label_index == 0U ? "boot.detected_exe" : "boot.detected_cwd";
        ov.boot.recent_discs.push_back({.path = candidate,
                                        .label = PickerText(ov, key, fallback),
                                        .detail = candidate.generic_string(),
                                        .exists = std::filesystem::exists(candidate, ec)});
        ++label_index;
    }
}

void SetInitialPickerValidation(OverlayState& ov)
{
    if (ov.boot.message.empty())
    {
        ov.boot.validation = BootValidationKind::None;
        return;
    }
    const bool missing_remembered = ov.boot.message.find("could not be found") != std::string::npos;
    const bool first_run = ov.boot.message.starts_with("No ");
    ov.boot.validation =
        missing_remembered || first_run ? BootValidationKind::Error : BootValidationKind::Warning;
    ov.boot.validation_heading =
        PickerText(ov, missing_remembered ? "boot.missing_heading" : "boot.initial_heading",
                   missing_remembered ? "Last disc could not be found" : "Disc needed");
    ov.boot.validation_detail = ov.boot.message;
}

void PopulateDiscPicker(OverlayState& ov, const machine::Game& game, const Settings* settings)
{
    (void)game;
    ov.boot.recent_discs.clear();
    if (settings != nullptr)
    {
        AddRememberedRecent(ov, *settings);
        AddCandidateRecents(ov, *settings);
    }
    SetInitialPickerValidation(ov);
}

void HandleDiscPickerKeyDown(OverlayState& ov, const SDL_KeyboardEvent& key)
{
    if (ov.boot_phase != BootPhase::Picker)
    {
        return;
    }
    if (ov.boot.editing_path)
    {
        if (key.key == SDLK_V && (key.mod & SDL_KMOD_CTRL) != 0U)
        {
            PasteClipboardToBootPath(ov);
        }
        return;
    }
    if (key.key == SDLK_ESCAPE)
    {
        DismissBootPrompt(ov);
    }
    else if (key.key == SDLK_F)
    {
        OpenDiscPickerDialog(ov, true);
    }
}

void HandleDiscPickerDrop(OverlayState& ov, const SDL_Event& event)
{
    if (ov.boot_phase != BootPhase::Picker)
    {
        return;
    }
    if (event.type == SDL_EVENT_DROP_BEGIN || event.type == SDL_EVENT_DROP_POSITION)
    {
        ov.boot.drag_over = true;
    }
    else if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr)
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = event.drop.data;
        ov.boot.drag_over = false;
    }
    else if (event.type == SDL_EVENT_DROP_COMPLETE)
    {
        ov.boot.drag_over = false;
    }
}

void StepDiscPickerTextInput(OverlayState& ov)
{
    if (!ov.boot.editing_path || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::TextInputEvent ev = ov.active_backend->ConsumeTextInput();
    if (ev.escape)
    {
        SetPathInputActive(ov, false);
        return;
    }
    if (ev.backspace && !ov.boot.path_input.empty())
    {
        ov.boot.path_input.pop_back();
    }
    for (const char ch : ev.text)
    {
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            ov.boot.path_input.push_back(ch);
        }
    }
    if (ev.enter && !ov.boot.path_input.empty())
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = ov.boot.path_input;
    }
}

void DrawDiscPickerFrame(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas c(ov.active_backend, CurrentFrame(ov));
    DrawDiscPickerFrame(ov, c);
}

void DrawDiscPickerFrame(OverlayState& ov, const ui::Canvas& c,
                         const theme::UITheme* theme_override)
{
    StepDiscPickerTextInput(ov);
    const PickerControls controls = BuildPickerControls(ov);
    if (!controls.items.empty())
    {
        ov.boot.picker_focus =
            core::Clamp(ov.boot.picker_focus, 0, static_cast<int>(controls.items.size()) - 1);
    }
    ApplyPickerNav(ov, controls);
    const theme::UITheme ui_theme = theme_override != nullptr ? *theme_override : ActiveTheme(ov);
    const ui::UIFrame frame = c.Frame();
    const float f = c.Px(kFontPx);
    const float pad = f * kPadEm;
    DrawPickerBackdrop(c, ui_theme);
    const ui::Rect safe = frame.Safe();
    const float margin = f * kMarginEm;
    const float card_w =
        std::min(std::max(1.0F, safe.W() - (margin * kDouble)), c.Px(kCardMaxWidthPx));
    const float left_w = (card_w - (pad * kDouble) - (f * kGapEm)) * 0.56F;
    const std::vector<std::string> status_lines =
        ov.boot.validation == BootValidationKind::None
            ? std::vector<std::string>{}
            : WrapStatusLines(c, ov.boot.validation_detail, f * kSmallEm,
                              std::max(1.0F, left_w - (f * kDouble)));
    const PickerLayout lay = LayoutPicker(c, ov, f, controls, status_lines);
    ui::DrawThemedPanel(c, lay.card, ui_theme, 1.0F, f * kRadiusEm);
    c.Note(ui::ProbeKind::Region, "boot-card", lay.card);
    DrawPickerIntro(c, lay.intro, ov, ui_theme, f);
    DrawPickerDropZone(c, lay.dropzone, ov, ui_theme, f);
    DrawPickerActions(c, lay, controls, ov, ui_theme, f);
    if (!lay.path.Empty())
    {
        DrawPickerPathBox(c, lay.path, ov, ui_theme, f);
    }
    if (!lay.status.Empty())
    {
        DrawPickerStatus(c, lay.status, ov, status_lines, ui_theme, f);
    }
    DrawPickerRecents(c, lay, controls, ov, ui_theme, f);
    DrawPickerFooter(c, lay.footer, ov, ui_theme, f);
    const ui::InputState in = c.Input();
    if (!ov.boot.drag_over && in.mouse_left_clicked && lay.dropzone.Contains(in.mouse_pos))
    {
        OpenDiscPickerDialog(ov, false);
    }
}

} // namespace engine::overlay_detail
