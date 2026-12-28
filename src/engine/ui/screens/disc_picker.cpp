#include "engine/core/fs/fs.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/events.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/window/host.h"
#include "engine/settings/options.h"
#include "engine/settings/paths.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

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
constexpr float kSheetMaxWidthPx = 760.0F;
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
constexpr unsigned char kUTF8ContinuationMask = 0xC0U;
constexpr unsigned char kUTF8ContinuationPrefix = 0x80U;

enum class PickerAction : std::uint8_t
{
    ChooseImage = 0,
    ChooseFolder,
    EnterPath,
    Play,
    TryAgain,
    OpenLog,
    Exit,
    Accessibility,
    ApplyPreset,
    ResetAccessibility,
    CloseAccessibility,
};

struct PickerControl
{
    PickerAction action = PickerAction::ChooseImage;
    std::size_t recent_index = 0U;
    int preset_index = -1;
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
    ov.boot.sub_view = active ? DiscPickerSubView::PathInput : DiscPickerSubView::Browse;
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
    const std::string clip = platform::HostOs().ClipboardText();
    if (clip.empty())
    {
        return;
    }
    for (const char ch : clip)
    {
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            ov.boot.path_input.push_back(ch);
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
    case PickerAction::Accessibility:
        return PickerText(ov, "boot.accessibility", "Accessibility");
    case PickerAction::ApplyPreset:
        break;
    case PickerAction::ResetAccessibility:
        return PickerText(ov, "boot.accessibility_reset", "Reset Accessibility Settings");
    case PickerAction::CloseAccessibility:
        return PickerText(ov, "boot.back", "Back");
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
        if (ov.cfg.host.settings != nullptr)
        {
            AppendControl(controls, PickerAction::Accessibility, ov);
        }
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
        if (ov.cfg.host.settings != nullptr)
        {
            AppendControl(controls, PickerAction::Accessibility, ov);
        }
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

PickerControls BuildAccessibilityControls(const OverlayState& ov)
{
    PickerControls controls;
    int preset_index = 0;
    for (const SettingPreset& preset : AccessibilityPresets())
    {
        controls.items.push_back(PickerControl{
            .action = PickerAction::ApplyPreset,
            .preset_index = preset_index++,
            .label = std::string(preset.label),
        });
    }
    AppendControl(controls, PickerAction::ResetAccessibility, ov);
    AppendControl(controls, PickerAction::CloseAccessibility, ov);
    controls.action_count = controls.items.size();
    return controls;
}

PickerControls BuildPickerControls(const OverlayState& ov)
{
    if (ov.boot.IsAccessibilityOpen())
    {
        return BuildAccessibilityControls(ov);
    }
    PickerControls controls;
    AppendActionControls(controls, ov);
    AppendRecentControls(controls, ov);
    return controls;
}

void SavePickerSettings(OverlayState& ov)
{
    if (ov.cfg.host.settings != nullptr && !ov.cfg.host.settings_file.empty())
    {
        (void)SaveSettings(ov.cfg.host.settings_file, *ov.cfg.host.settings,
                           ov.cfg.host.launch_overrides);
    }
}

void SetAccessibilitySheet(OverlayState& ov, bool open)
{
    if (open)
    {
        if (ov.cfg.host.settings == nullptr)
        {
            return;
        }
        if (ov.boot.IsEditingPath())
        {
            SetPathInputActive(ov, false);
        }
        if (!ov.boot.IsAccessibilityOpen())
        {
            ov.boot.accessibility_return_focus = ov.boot.picker_focus;
            ov.boot.sub_view = DiscPickerSubView::Accessibility;
        }
        ov.boot.picker_focus = 0;
        ov.boot.accessibility_status.clear();
        return;
    }
    ov.boot.sub_view = DiscPickerSubView::Browse;
    ov.boot.picker_focus = ov.boot.accessibility_return_focus;
}

void ApplyPickerAccessibilityPreset(OverlayState& ov, int index)
{
    if (ov.cfg.host.settings == nullptr || index < 0)
    {
        return;
    }
    const auto presets = AccessibilityPresets();
    const auto idx = static_cast<std::size_t>(index);
    if (idx >= presets.size())
    {
        return;
    }
    ui::ApplySettingPreset(presets[idx], *ov.cfg.host.settings);
    SavePickerSettings(ov);
    ov.boot.accessibility_status = std::format("{} applied", presets[idx].label);
}

void ResetPickerAccessibility(OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.accessibility || !spec.preset_tags.empty())
        {
            ui::ResetSettingToDefault(spec, *ov.cfg.host.settings);
        }
    }
    SavePickerSettings(ov);
    ov.boot.accessibility_status =
        PickerText(ov, "boot.accessibility_reset_done", "Accessibility settings reset to defaults");
}

void OpenLogFolder(const OverlayState& ov)
{
    std::filesystem::path folder = ov.boot.log_path;
    if (!folder.empty() && !core::fs::IsDirectory(folder))
    {
        folder = folder.parent_path();
    }
    if (folder.empty())
    {
        folder = ExecutableDir();
    }
    (void)platform::OpenDirectoryURL(folder);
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
        SetPathInputActive(ov, !ov.boot.IsEditingPath());
        break;
    case PickerAction::Play:
        ov.boot.outcome = BootOutcome::Accepted;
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
    case PickerAction::Accessibility:
        SetAccessibilitySheet(ov, true);
        break;
    case PickerAction::ApplyPreset:
        break;
    case PickerAction::ResetAccessibility:
        ResetPickerAccessibility(ov);
        break;
    case PickerAction::CloseAccessibility:
        SetAccessibilitySheet(ov, false);
        break;
    }
}

void RunPickerControl(OverlayState& ov, const PickerControl& control)
{
    if (control.action == PickerAction::ApplyPreset)
    {
        ApplyPickerAccessibilityPreset(ov, control.preset_index);
        return;
    }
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

bool MovePickerFocus(int& focus, std::size_t count, ui::NavMask fired)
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

void DismissOrClosePickerSheet(OverlayState& ov)
{
    if (ov.boot.IsAccessibilityOpen())
    {
        SetAccessibilitySheet(ov, false);
    }
    else
    {
        DismissBootPrompt(ov);
    }
}

void ApplyPickerNav(OverlayState& ov, const PickerControls& controls)
{
    if (ov.boot.IsEditingPath() || controls.items.empty() || ov.nav_fired == 0U)
    {
        return;
    }
    int& focus = ov.boot.picker_focus;
    const auto count = controls.items.size();
    focus = core::math::Clamp(focus, 0, static_cast<int>(count) - 1);
    if (MovePickerFocus(focus, count, ov.nav_fired))
    {
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        RunPickerControl(ov, controls.items[static_cast<std::size_t>(focus)]);
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        DismissOrClosePickerSheet(ov);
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
    (void)c;
    const float gap = f * kGapEm;
    const float intro_h = f * kIntroMinHeightEm;
    lay.intro = {lay.left.x0, lay.left.y0, lay.left.x1, lay.left.y0 + intro_h};
    const ButtonRows rows =
        LayoutActionButtons(c, controls, lay.left.x0, lay.intro.y1, lay.left.W(), f);
    const float path_h = ov.boot.IsEditingPath() ? (f * kPathHeightEm) : kNoneScale;
    const float status_h = ov.boot.validation == BootValidationKind::None
                               ? kNoneScale
                               : StatusCardHeight(status_lines, f);
    const float action_y = lay.intro.y1 + gap;
    lay.action_rects = rows.rects;
    for (ui::Rect& r : lay.action_rects)
    {
        r.y0 += action_y - lay.intro.y1;
        r.y1 += action_y - lay.intro.y1;
    }
    const float action_end = action_y + rows.height;
    const int lower_blocks = 1 + (status_h > kNoneScale ? 1 : 0) + (path_h > kNoneScale ? 1 : 0);
    const float fixed =
        intro_h + gap + rows.height + (gap * static_cast<float>(lower_blocks)) + status_h + path_h;
    const float min_drop = f * kDropMinHeightEm;
    const float max_drop = f * kDropMaxHeightEm;
    const float available_drop = lay.left.H() - fixed;
    const bool show_drop = available_drop >= min_drop;
    const float drop_h = show_drop ? std::min(max_drop, available_drop) : kNoneScale;
    float y = action_end;
    if (show_drop)
    {
        y += gap;
        lay.dropzone = {lay.left.x0, y, lay.left.x1, y + drop_h};
        y = lay.dropzone.y1;
    }
    if (status_h > kNoneScale)
    {
        y += gap;
        lay.status = {lay.left.x0, y, lay.left.x1, y + status_h};
        y = lay.status.y1;
    }
    if (path_h > kNoneScale)
    {
        y += gap;
        lay.path = {lay.left.x0, y, lay.left.x1, y + path_h};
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
    const float fit_h = (list_h - (item_gap * static_cast<float>(recent_count - 1U))) /
                        static_cast<float>(recent_count);
    if (fit_h <= 0.0F)
    {
        return;
    }
    const float min_h = std::min(f * kRecentItemMinEm, fit_h);
    const float item_h = core::math::Clamp(fit_h, min_h, f * kRecentItemMaxEm);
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

void DrawPickerBackdrop(const ui::Canvas& c, const ui::UITheme& ui_theme)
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
                  float size, ui::Color4 color, const ui::UITheme& ui_theme, bool bold,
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
                     const ui::UITheme& ui_theme, float f)
{
    float y = area.y0;
    const std::string setup = PickerText(ov, "boot.setup_badge", "FIRST-RUN SETUP");
    DrawStatusBadge(
        c, {.pos = {area.x0, y}, .text = setup, .tone = ui::StatusTone::Info, .font = f * kBadgeEm},
        ui_theme);
    y += (f * kBadgeEm * kDouble) + (f * kBadgeGapEm);
    const std::string title =
        ov.boot.title.empty() ? PickerText(ov, "boot.default_title", "Game") : ov.boot.title;
    DrawTextLine(c, area, y, title, f * kHeadingEm, ui_theme.accent, ui_theme, true, "boot-title");
    const std::string requirement =
        ov.boot.subtitle.empty()
            ? PickerText(ov, "boot.requirement", "Select your disc image.")
            : PickerText(ov, "boot.requirement",
                         std::format("Select your disc ({}).", ov.boot.subtitle));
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
                        const ui::UITheme& ui_theme, float f)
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

std::string FitPathTail(const ui::Canvas& c, std::string_view text, float size, float max_w,
                        const ui::UITheme& ui_theme)
{
    if (MeasureUIText(c, text, size, ui_theme).x <= max_w)
    {
        return std::string(text);
    }
    std::string prefix = "...";
    if (MeasureUIText(c, prefix, size, ui_theme).x >= max_w)
    {
        return prefix;
    }
    std::vector<std::size_t> starts;
    starts.reserve(text.size());
    for (std::size_t i = 1U; i < text.size(); ++i)
    {
        if ((static_cast<unsigned char>(text[i]) & kUTF8ContinuationMask) !=
            kUTF8ContinuationPrefix)
        {
            starts.push_back(i);
        }
    }
    starts.push_back(text.size());
    std::string candidate;
    candidate.reserve(prefix.size() + text.size());
    std::size_t lo = 0U;
    std::size_t hi = starts.size();
    while (lo < hi)
    {
        const std::size_t mid = lo + ((hi - lo) / 2U);
        candidate = prefix;
        candidate.append(text.substr(starts[mid]));
        if (MeasureUIText(c, candidate, size, ui_theme).x <= max_w)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1U;
        }
    }
    if (lo >= starts.size() || starts[lo] >= text.size())
    {
        return prefix;
    }
    candidate = prefix;
    candidate.append(text.substr(starts[lo]));
    return candidate;
}

void DrawPickerPathBox(const ui::Canvas& c, const ui::Rect& box, const OverlayState& ov,
                       const ui::UITheme& ui_theme, float f)
{
    DrawUIBox(c, box, ui_theme, 1.0F, f * kRadiusEm, true);
    const float pad_x = f * kRecentPadEm;
    const float label_size = f * kBadgeEm;
    const float input_size = f * kSmallEm;
    const std::string label = PickerText(ov, "boot.path_label", "Disc path");
    const std::string fitted_label = FitUIText(
        c, label, label_size, std::max(0.0F, box.W() - (pad_x * kDouble)), ui_theme, true);
    const ui::Vec2 label_extent = MeasureUIText(c, fitted_label, label_size, ui_theme, true);
    const float label_y = box.y0 + (f * 0.18F);
    DrawUIText(c, {box.x0 + pad_x, label_y}, label_size, ui_theme.text_secondary, 1.0F,
               fitted_label, ui_theme, true);
    c.Note(ui::ProbeKind::Label, "boot-path-label",
           {box.x0 + pad_x, label_y, box.x0 + pad_x + label_extent.x, label_y + label_extent.y});
    const std::string display =
        (ov.boot.path_input.empty() ? std::string{} : ov.boot.path_input) + "_";
    const std::string fitted =
        FitPathTail(c, display, input_size, std::max(1.0F, box.W() - (pad_x * kDouble)), ui_theme);
    const float input_y = label_y + label_extent.y + (f * 0.08F);
    DrawUIText(c, {box.x0 + pad_x, input_y}, input_size, ui_theme.text_primary, 1.0F, fitted,
               ui_theme);
    c.Note(ui::ProbeKind::Region, "boot-path", box);
    c.Note(ui::ProbeKind::Region, "focus", box);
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

ui::Color4 ValidationToneColor(ui::StatusTone tone, const ui::UITheme& ui_theme) noexcept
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
                      const std::vector<std::string>& lines, const ui::UITheme& ui_theme, float f)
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
                       OverlayState& ov, const ui::UITheme& ui_theme, float f, bool pointer_moved)
{
    const ui::InputState in = c.Input();
    for (std::size_t i = 0U; i < controls.action_count && i < lay.action_rects.size(); ++i)
    {
        const ui::Rect& rect = lay.action_rects[i];
        const bool hovered = rect.Contains(in.mouse_pos);
        if (!ov.boot.IsEditingPath() && hovered && (pointer_moved || in.mouse_left_clicked))
        {
            ov.boot.picker_focus = static_cast<int>(i);
        }
        const bool focused = !ov.boot.IsEditingPath() && std::cmp_equal(i, ov.boot.picker_focus);
        const bool primary = controls.items[i].action == PickerAction::Play ||
                             controls.items[i].action == PickerAction::ChooseImage;
        const std::string probe_name = std::format("picker-action-{}", i);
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
            RunPickerControl(ov, controls.items[i]);
        }
    }
}

void DrawRecentBadge(const ui::Canvas& c, const ui::Rect& rect, bool exists, const OverlayState& ov,
                     const ui::UITheme& ui_theme, float f)
{
    const std::string text =
        exists ? PickerText(ov, "boot.found", "Found") : PickerText(ov, "boot.missing", "Missing");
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
                    const ui::UITheme& ui_theme, float f)
{
    const ui::InputState in = c.Input();
    const bool focused = std::cmp_equal(control_index, ov.boot.picker_focus);
    const bool hovered = rect.Contains(in.mouse_pos);
    DrawUIBox(c, rect, ui_theme, 1.0F, f * kRadiusEm, focused || hovered);
    const float pad = f * kRecentPadEm;
    DrawRecentBadge(c, {rect.x1 - pad, rect.y1 - (f * kBadgeEm * kDouble)}, entry.exists, ov,
                    ui_theme, f);
    const float max_w = std::max(f, rect.W() - (pad * kDouble) - (f * 5.2F));
    const std::string name = FitUIText(c, entry.label, f * kSmallEm, max_w, ui_theme, true);
    DrawUIText(c, {rect.x0 + pad, rect.y0 + pad}, f * kSmallEm, ui_theme.text_primary, 1.0F, name,
               ui_theme, true);
    c.Note(ui::ProbeKind::Label, name,
           {rect.x0 + pad, rect.y0 + pad,
            rect.x0 + pad + MeasureUIText(c, name, f * kSmallEm, ui_theme, true).x,
            rect.y0 + pad + (f * kSmallEm)});
    const std::string detail = FitUIText(c, entry.detail, f * kSmallEm, max_w, ui_theme);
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
                       OverlayState& ov, const ui::UITheme& ui_theme, float f, bool pointer_moved)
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
        const bool hovered = rect.Contains(in.mouse_pos);
        if (hovered && !ov.boot.IsEditingPath() && (pointer_moved || in.mouse_left_clicked))
        {
            ov.boot.picker_focus = static_cast<int>(control_index);
        }
        DrawRecentItem(c, rect, ov.boot.recent_discs[i], i, control_index, ov, ui_theme, f);
        if (hovered && in.mouse_left_clicked && control_index < controls.items.size())
        {
            RunPickerControl(ov, controls.items[control_index]);
        }
    }
}

void DrawPickerFooter(const ui::Canvas& c, const ui::Rect& area, OverlayState& ov,
                      const ui::UITheme& ui_theme, float f)
{
    const bool editing = ov.boot.IsEditingPath();
    const bool success = ov.boot.validation == BootValidationKind::Success;
    std::span<const ui::HintSpec> hints = ui::kPickerHints;
    std::string status = PickerText(ov, "boot.footer_status", "Mouse, keyboard or controller");
    if (editing)
    {
        hints = ui::kPickerPathHints;
        status = PickerText(ov, "boot.footer_path", "Type or paste a disc path");
    }
    else if (success)
    {
        hints = ui::kPickerSuccessHints;
        status = PickerText(ov, "boot.footer_ready", "Valid disc ready");
    }
    DrawFooterHintBar(c,
                      {.area = area,
                       .font = f * kFooterFontEm,
                       .hint_font = f * kFooterFontEm,
                       .status_font = f * kFooterFontEm,
                       .alpha = 1.0F,
                       .pad = f * kRecentPadEm,
                       .hints = hints,
                       .status = status,
                       .probe_name = "boot-footer",
                       .draw_box = true},
                      ActiveDevice(ov), ov.bindings, ui_theme);
}

struct AccessibilitySheetLayout
{
    std::string title;
    std::vector<std::string> help_lines;
    ButtonRows rows;
    ui::Rect card;
    float pad = 0.0F;
    float gap = 0.0F;
    float title_size = 0.0F;
    float help_size = 0.0F;
    float footer_h = 0.0F;
};

AccessibilitySheetLayout LayoutAccessibilitySheet(const ui::Canvas& c, const OverlayState& ov,
                                                  const PickerControls& controls,
                                                  const ui::UITheme& ui_theme, float f)
{
    AccessibilitySheetLayout lay;
    const ui::UIFrame frame = c.Frame();
    const float margin = f * kMarginEm;
    lay.pad = f * kPadEm;
    lay.gap = f * kGapEm;
    const ui::Rect safe = frame.Safe();
    const float card_w =
        std::min(std::max(1.0F, safe.W() - (margin * kDouble)), c.Px(kSheetMaxWidthPx));
    const float inner_w = std::max(1.0F, card_w - (lay.pad * kDouble));
    lay.title = PickerText(ov, "boot.accessibility_title", "Accessibility");
    const std::string help =
        PickerText(ov, "boot.accessibility_help",
                   "Choose a comfort preset for this setup; you can change it and related "
                   "settings later in Settings > Accessibility.");
    lay.help_lines = WrapStatusLines(c, help, f * kSmallEm, inner_w);
    lay.title_size = f * kHeadingEm;
    const float title_step = MeasureUIText(c, lay.title, lay.title_size, ui_theme, true).y +
                             (lay.title_size * kLineGapEm);
    lay.help_size = f * kSmallEm;
    const float help_step =
        MeasureUIText(c, "Ag", lay.help_size, ui_theme).y + (lay.help_size * kLineGapEm);
    lay.rows = LayoutActionButtons(c, controls, 0.0F, 0.0F, inner_w, f);
    lay.footer_h = f * kFooterHeightEm;
    const float wanted_h = lay.pad + title_step +
                           (static_cast<float>(lay.help_lines.size()) * help_step) + lay.gap +
                           lay.rows.height + lay.gap + lay.footer_h + lay.pad;
    const float max_h = std::max(1.0F, safe.H() - (margin * kDouble));
    const float card_h = std::min(wanted_h, max_h);
    const float card_x0 = safe.x0 + ((safe.W() - card_w) * kHalf);
    const float card_y0 = safe.y0 + ((safe.H() - card_h) * kHalf);
    lay.card = {card_x0, card_y0, card_x0 + card_w, card_y0 + card_h};
    return lay;
}

void DrawAccessibilitySheetFooter(const ui::Canvas& c, OverlayState& ov, const ui::Rect& footer,
                                  const ui::UITheme& ui_theme, float f)
{
    const std::string status =
        ov.boot.accessibility_status.empty()
            ? PickerText(ov, "boot.accessibility_footer", "Changes save automatically")
            : ov.boot.accessibility_status;
    DrawFooterHintBar(c,
                      {.area = footer,
                       .font = f * kFooterFontEm,
                       .hint_font = f * kFooterFontEm,
                       .status_font = f * kFooterFontEm,
                       .alpha = 1.0F,
                       .pad = f * kRecentPadEm,
                       .hints = ui::kPickerSheetHints,
                       .status = status,
                       .probe_name = "accessibility-footer",
                       .draw_box = true},
                      ActiveDevice(ov), ov.bindings, ui_theme);
}

void DrawAccessibilitySheet(const ui::Canvas& c, OverlayState& ov, const ui::UITheme& ui_theme,
                            const PickerControls& controls, float f, bool pointer_moved)
{
    const AccessibilitySheetLayout sheet = LayoutAccessibilitySheet(c, ov, controls, ui_theme, f);
    DrawPickerBackdrop(c, ui_theme);
    ui::DrawThemedPanel(c, sheet.card, ui_theme, 1.0F, f * kRadiusEm);
    c.Note(ui::ProbeKind::Region, "accessibility-card", sheet.card);
    float y = sheet.card.y0 + sheet.pad;
    DrawTextLine(c, {sheet.card.x0 + sheet.pad, y, sheet.card.x1 - sheet.pad, sheet.card.y1}, y,
                 sheet.title, sheet.title_size, ui_theme.accent, ui_theme, true,
                 "accessibility-heading");
    for (const std::string& line : sheet.help_lines)
    {
        DrawTextLine(c, {sheet.card.x0 + sheet.pad, y, sheet.card.x1 - sheet.pad, sheet.card.y1}, y,
                     line, sheet.help_size, ui_theme.text_secondary, ui_theme, false, nullptr);
    }
    y += sheet.gap;
    PickerLayout lay;
    lay.action_rects = sheet.rows.rects;
    for (ui::Rect& rect : lay.action_rects)
    {
        rect = {rect.x0 + sheet.card.x0 + sheet.pad, rect.y0 + y,
                rect.x1 + sheet.card.x0 + sheet.pad, rect.y1 + y};
    }
    DrawPickerActions(c, lay, controls, ov, ui_theme, f, pointer_moved);
    y += sheet.rows.height + sheet.gap;
    const ui::Rect footer{
        sheet.card.x0 + sheet.pad, std::min(y, sheet.card.y1 - sheet.footer_h - sheet.pad),
        sheet.card.x1 - sheet.pad, std::min(y + sheet.footer_h, sheet.card.y1 - sheet.pad)};
    DrawAccessibilitySheetFooter(c, ov, footer, ui_theme, f);
}

} // namespace

void OpenDiscPickerDialog(OverlayState& ov, bool folder)
{
    if (folder)
    {
        platform::HostOs().ShowOpenFolderDialog(OnBootDialogResult, &ov.boot, ov.window, nullptr,
                                                false);
        return;
    }
    static constexpr std::array<platform::FileDialogFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso"},
        {"All files", "*"},
    }};
    platform::HostOs().ShowOpenFileDialog(OnBootDialogResult, &ov.boot, ov.window, kFilters,
                                          nullptr, false);
}

void DismissBootPrompt(OverlayState& ov)
{
    if (ov.boot.IsAccessibilityOpen())
    {
        SetAccessibilitySheet(ov, false);
        return;
    }
    SetPathInputActive(ov, false);
    ov.boot.drag_over = false;
    if (ov.boot.validation == BootValidationKind::Success && !ov.boot.validated_path.empty())
    {
        ov.boot.outcome = BootOutcome::Accepted;
        return;
    }
    ov.boot.outcome = BootOutcome::Dismissed;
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
            ov.boot.title.empty() ? PickerText(ov, "boot.default_title", "Game") : ov.boot.title,
            ov.boot.subtitle.empty()
                ? PickerText(ov, "boot.success_detail", "Supported disc recognized")
                : ov.boot.subtitle);
        ov.boot.message.clear();
        ov.boot.success_deadline_ns = platform::HostOs().TicksNs() + kSuccessHoldNs;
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
    ov.boot.recent_discs.push_back({.path = settings.disc,
                                    .label = PickerText(ov, "boot.remembered", "Remembered disc"),
                                    .detail = settings.disc.generic_string(),
                                    .exists = core::fs::Exists(settings.disc)});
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
                                        .exists = core::fs::Exists(candidate)});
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

void PopulateDiscPicker(OverlayState& ov, const runtime::Game& game, const Settings* settings)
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

void HandleDiscPickerKeyDown(OverlayState& ov, const platform::KeyEventData& key)
{
    if (ov.boot_phase != BootPhase::Picker || ov.boot.IsAccessibilityOpen())
    {
        return;
    }
    if (ov.boot.IsEditingPath())
    {
        if (key.key == platform::KeyCode::V && platform::HasKeyMod(key.mod, platform::KeyMod::Ctrl))
        {
            PasteClipboardToBootPath(ov);
        }
        return;
    }
    if (key.key == platform::KeyCode::Escape)
    {
        DismissBootPrompt(ov);
    }
    else if (key.key == platform::KeyCode::F)
    {
        OpenDiscPickerDialog(ov, true);
    }
}

void SetDiscPickerPathInput(OverlayState& ov, bool active)
{
    SetPathInputActive(ov, active);
}

void HandleDiscPickerPathPad(OverlayState& ov, std::uint16_t fired)
{
    if (!ov.boot.IsEditingPath())
    {
        return;
    }
    if ((fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        SetPathInputActive(ov, false);
        return;
    }
    if ((fired & ui::Bit(ui::NavKey::Confirm)) != 0U && !ov.boot.path_input.empty())
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = ov.boot.path_input;
    }
}

void HandleDiscPickerDrop(OverlayState& ov, const platform::HostEvent& event)
{
    if (ov.boot_phase != BootPhase::Picker)
    {
        return;
    }
    if (event.type == platform::HostEventType::DropBegin ||
        event.type == platform::HostEventType::DropPosition)
    {
        ov.boot.drag_over = true;
    }
    else if (event.type == platform::HostEventType::DropFile && event.text != nullptr)
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = event.text;
        ov.boot.drag_over = false;
    }
    else if (event.type == platform::HostEventType::DropComplete)
    {
        ov.boot.drag_over = false;
    }
}

void StepDiscPickerTextInput(OverlayState& ov)
{
    if (!ov.boot.IsEditingPath() || ov.active_backend == nullptr)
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

void ClampPickerFocus(OverlayState& ov, const PickerControls& controls)
{
    if (controls.items.empty())
    {
        return;
    }
    ov.boot.picker_focus =
        core::math::Clamp(ov.boot.picker_focus, 0, static_cast<int>(controls.items.size()) - 1);
}

void DrawPickerMainFrame(OverlayState& ov, const ui::Canvas& c, const ui::UITheme& ui_theme,
                         float f, const PickerControls& controls, const ui::InputState& in,
                         bool pointer_moved)
{
    const ui::UIFrame frame = c.Frame();
    const float pad = f * kPadEm;
    DrawPickerBackdrop(c, ui_theme);
    const ui::Rect safe = frame.Safe();
    const float margin = f * kMarginEm;
    const float gap = f * kGapEm;
    const float card_w =
        std::min(std::max(1.0F, safe.W() - (margin * kDouble)), c.Px(kCardMaxWidthPx));
    const float body_w = std::max(1.0F, card_w - (pad * kDouble));
    const float left_w =
        body_w >= c.Px(kWideThresholdPx) ? ((body_w - gap) * kLeftColumnFrac) : body_w;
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
    DrawPickerActions(c, lay, controls, ov, ui_theme, f, pointer_moved);
    if (!lay.path.Empty())
    {
        DrawPickerPathBox(c, lay.path, ov, ui_theme, f);
    }
    if (!lay.status.Empty())
    {
        DrawPickerStatus(c, lay.status, ov, status_lines, ui_theme, f);
    }
    DrawPickerRecents(c, lay, controls, ov, ui_theme, f, pointer_moved);
    DrawPickerFooter(c, lay.footer, ov, ui_theme, f);
    if (!ov.boot.drag_over && !ov.boot.IsEditingPath() && in.mouse_left_clicked &&
        lay.dropzone.Contains(in.mouse_pos))
    {
        OpenDiscPickerDialog(ov, false);
    }
}

void DrawDiscPickerFrame(OverlayState& ov, const ui::Canvas& c, const ui::UITheme* theme_override)
{
    StepDiscPickerTextInput(ov);
    const bool sheet_before = ov.boot.IsAccessibilityOpen();
    const PickerControls controls = BuildPickerControls(ov);
    ClampPickerFocus(ov, controls);
    ApplyPickerNav(ov, controls);
    const ui::InputState in = c.Input();
    const bool pointer_moved =
        in.mouse_pos.x != ov.boot.picker_pointer.x || in.mouse_pos.y != ov.boot.picker_pointer.y;
    ov.boot.picker_pointer = in.mouse_pos;
    if (theme_override == nullptr)
    {
        EnsureSkinAtlasLoaded(ov);
    }
    const ui::UITheme ui_theme = theme_override != nullptr ? *theme_override : ActiveTheme(ov);
    const float f = c.Px(kFontPx);
    if (ov.boot.IsAccessibilityOpen())
    {
        const PickerControls sheet_controls = BuildPickerControls(ov);
        ClampPickerFocus(ov, sheet_controls);
        DrawAccessibilitySheet(c, ov, ui_theme, sheet_controls, f, pointer_moved);
        return;
    }
    const PickerControls main_controls = sheet_before ? BuildPickerControls(ov) : controls;
    if (sheet_before)
    {
        ClampPickerFocus(ov, main_controls);
    }
    DrawPickerMainFrame(ov, c, ui_theme, f, main_controls, in, pointer_moved);
}

} // namespace ui::detail
