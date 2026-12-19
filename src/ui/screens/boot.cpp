#include "base/log.h"
#include "base/math.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>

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

namespace engine
{
namespace
{
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kFontPx = 16.0F;
constexpr float kPadEm = 1.5F;
constexpr float kMarginPx = 12.0F;
constexpr float kHintHeightEm = 2.4F;
constexpr float kCardWidthFrac = 0.72F;
constexpr float kCardMinWidthPx = 340.0F;
constexpr float kCardMaxWidthPx = 580.0F;
constexpr float kButtonHeightEm = 2.4F;
constexpr float kButtonPadXEm = 1.8F;
constexpr float kButtonRowGapEm = 0.5F;
constexpr float kButtonColGapEm = 0.6F;
constexpr float kHeadingFontEm = 1.5F;
constexpr float kHeadingStepEm = 1.9F;
constexpr float kSubtitleFontEm = 0.9F;
constexpr float kSubtitleStepEm = 1.3F;
constexpr float kBodyLineHeightEm = 1.2F;
constexpr float kBodyLineStepEm = 1.35F;
constexpr float kCardRadiusEm = 0.6F;
constexpr float kAccentBarPx = 3.0F;
constexpr float kButtonRadiusEm = 0.4F;
constexpr float kFooterHintFontEm = 0.9F;
constexpr float kBootStickThreshold = 0.37F;
constexpr float kMaxBootDt = 0.1F;

struct BootButton
{
    const char* label;
    void (*run)(OverlayState&);
};

void DismissBoot(OverlayState& ov)
{
    overlay_detail::DismissBootPrompt(ov);
}

std::vector<BootButton> BootButtons(const OverlayState& ov)
{
    if (ov.boot_phase == BootPhase::CrashRecovery)
    {
        std::vector<BootButton> out;
        if (ov.boot.crash_can_resume)
        {
            out.push_back({"Resume Before Crash", [](OverlayState& s) { s.boot.accepted = true; }});
        }
        out.push_back({"Open Crash Folder", [](OverlayState& s)
                       {
                           if (!s.boot.crash_folder.empty())
                           {
                               (void)frontend::OpenDirectoryUrl(s.boot.crash_folder);
                           }
                       }});
        out.push_back({"Dismiss", DismissBoot});
        return out;
    }
    std::vector<BootButton> out;
    if (!ov.boot.log_path.empty())
    {
        out.push_back({"Copy Log Path", [](OverlayState& s)
                       {
                           if (s.active_backend != nullptr)
                           {
                               SDL_SetClipboardText(s.boot.log_path.c_str());
                           }
                       }});
    }
    out.push_back({"Close", DismissBoot});
    return out;
}

void FlushWrappedWord(const ui::Canvas& c, float size, float max_w, std::vector<std::string>& lines,
                      std::string& line, std::string& word)
{
    if (word.empty())
    {
        return;
    }
    std::string next = line.empty() ? word : (line + ' ' + word);
    if (!line.empty() && c.Measure(next, size).x > max_w)
    {
        lines.push_back(std::move(line));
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
            FlushWrappedWord(c, size, max_w, lines, line, word);
            if (ch == '\n')
            {
                lines.push_back(std::move(line));
                line.clear();
            }
            continue;
        }
        word += ch;
    }
    FlushWrappedWord(c, size, max_w, lines, line, word);
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    for (std::string& l : lines)
    {
        l = c.Fit(l, size, max_w);
    }
    return lines;
}

struct BootButtonLayout
{
    std::vector<ui::Rect> rects;
    float height = 0.0F;
};

BootButtonLayout LayoutBootButtons(const ui::Canvas& c, std::span<const BootButton> buttons,
                                   float f, float inner)
{
    const float btn_h = f * kButtonHeightEm;
    BootButtonLayout out;
    float bx = 0.0F;
    float by = 0.0F;
    for (const BootButton& b : buttons)
    {
        const float w = std::min(inner, c.Measure(b.label, f, true).x + (f * kButtonPadXEm));
        if (bx > 0.0F && bx + w > inner)
        {
            bx = 0.0F;
            by += btn_h + (f * kButtonRowGapEm);
        }
        out.rects.push_back({bx, by, bx + w, by + btn_h});
        bx += w + (f * kButtonColGapEm);
    }
    out.height = by + btn_h;
    return out;
}

float DrawBootCardText(const ui::Canvas& c, const ui::Rect& card, float pad, float inner, float f,
                       std::string_view heading, std::string_view subtitle,
                       std::span<const std::string> lines)
{
    float y = card.y0 + pad;
    c.Text(ui::Vec2(card.x0 + pad, y), f * kHeadingFontEm, ui::Color(theme::kTextPrimary),
           c.Fit(heading, f * kHeadingFontEm, inner, true), true);
    y += f * kHeadingStepEm;
    if (!subtitle.empty())
    {
        c.Text(ui::Vec2(card.x0 + pad, y), f * kSubtitleFontEm, ui::Color(theme::kTextSecondary),
               c.Fit(subtitle, f * kSubtitleFontEm, inner));
        y += f * kSubtitleStepEm;
    }
    for (const std::string& l : lines)
    {
        c.Text(ui::Vec2(card.x0 + pad, y), f, ui::Color(theme::kTextPrimary), l);
        c.Note(ui::ProbeKind::Label, "boot-line",
               ui::Rect{card.x0 + pad, y, card.x0 + pad + c.Measure(l, f).x,
                        y + (f * kBodyLineHeightEm)});
        y += f * kBodyLineStepEm;
    }
    return y + f;
}

void DrawBootButtons(const ui::Canvas& c, OverlayState& ov, float x0, float y0, float f,
                     std::span<const BootButton> buttons, std::span<const ui::Rect> btn_rects,
                     const theme::UITheme& ui_theme)
{
    const ui::InputState in = c.Input();
    for (std::size_t i = 0; i < buttons.size(); ++i)
    {
        const ui::Rect r{x0 + btn_rects[i].x0, y0 + btn_rects[i].y0, x0 + btn_rects[i].x1,
                         y0 + btn_rects[i].y1};
        const bool is_sel = std::cmp_equal(i, ov.boot.focused_btn);
        const bool hot = r.Contains(in.mouse_pos);
        c.Fill(r, ui::Color(hot || is_sel ? ui_theme.card_active : ui_theme.card),
               f * kButtonRadiusEm);
        if (is_sel)
        {
            ui::DrawFocusFrame(c, r, ui_theme, 1.0F, f * kButtonRadiusEm, true);
            c.Note(ui::ProbeKind::Region, "focus", r);
        }
        else
        {
            c.Border(r, ui::Color(ui_theme.border), 1.0F, f * kButtonRadiusEm);
        }
        const ui::Vec2 t = c.Measure(buttons[i].label, f, true);
        const float tx = r.x0 + ((r.W() - t.x) * kHalf);
        const float ty = r.y0 + ((r.H() - t.y) * kHalf);
        c.Text(ui::Vec2(tx, ty), f, ui::Color(ui_theme.text_primary), buttons[i].label, true);
        c.Note(ui::ProbeKind::Label, buttons[i].label, ui::Rect{tx, ty, tx + t.x, ty + t.y});
        if (hot && in.mouse_left_clicked)
        {
            buttons[i].run(ov);
        }
    }
}

void AddBootNavKey(ui::NavMask& dst, bool active, ui::NavKey key)
{
    if (active)
    {
        dst = static_cast<ui::NavMask>(dst | ui::Bit(key));
    }
}

ui::NavMask PollBootKeyboard()
{
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    const auto down = [&](SDL_Scancode sc)
    { return keys != nullptr && static_cast<int>(sc) < count && keys[sc]; };
    ui::NavMask kb = 0U;
    AddBootNavKey(kb, down(SDL_SCANCODE_UP) || down(SDL_SCANCODE_W), ui::NavKey::Up);
    AddBootNavKey(kb, down(SDL_SCANCODE_DOWN) || down(SDL_SCANCODE_S), ui::NavKey::Down);
    AddBootNavKey(kb, down(SDL_SCANCODE_LEFT) || down(SDL_SCANCODE_A), ui::NavKey::Left);
    AddBootNavKey(kb, down(SDL_SCANCODE_RIGHT) || down(SDL_SCANCODE_D), ui::NavKey::Right);
    AddBootNavKey(kb, down(SDL_SCANCODE_RETURN) || down(SDL_SCANCODE_SPACE), ui::NavKey::Confirm);
    AddBootNavKey(kb, down(SDL_SCANCODE_ESCAPE) || down(SDL_SCANCODE_BACKSPACE), ui::NavKey::Back);
    return kb;
}

ui::NavMask PollBootPad(const PadDeviceState& snap, bool& saw_pad)
{
    const auto btn = [&snap](PadToken t) { return snap.buttons[static_cast<std::size_t>(t)]; };
    ui::NavMask pad = 0U;
    AddBootNavKey(pad, btn(PadToken::DpadUp) || snap.left_y < -kBootStickThreshold, ui::NavKey::Up);
    AddBootNavKey(pad, btn(PadToken::DpadDown) || snap.left_y > kBootStickThreshold,
                  ui::NavKey::Down);
    AddBootNavKey(pad, btn(PadToken::DpadLeft) || snap.left_x < -kBootStickThreshold,
                  ui::NavKey::Left);
    AddBootNavKey(pad, btn(PadToken::DpadRight) || snap.left_x > kBootStickThreshold,
                  ui::NavKey::Right);
    AddBootNavKey(pad, btn(PadToken::South), ui::NavKey::Confirm);
    AddBootNavKey(pad, btn(PadToken::East), ui::NavKey::Back);
    saw_pad = pad != 0U;
    return pad;
}

ui::NavMask PollBootNav(const PadDeviceState& snap, bool& saw_pad)
{
    return static_cast<ui::NavMask>(PollBootKeyboard() | PollBootPad(snap, saw_pad));
}

void StepBootLoopNav(OverlayState& ov, const PadDeviceState& pad)
{
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const float dt = ov.last_tick_ns == 0U ? 0.0F
                                           : std::min(static_cast<float>(now_ns - ov.last_tick_ns) /
                                                          static_cast<float>(SDL_NS_PER_SECOND),
                                                      kMaxBootDt);
    ov.last_tick_ns = now_ns;
    if (ov.boot.editing_path)
    {
        ov.nav_fired = 0U;
        bool saw_pad = false;
        const ui::NavMask pad_nav = PollBootPad(pad, saw_pad);
        if (saw_pad)
        {
            ov.last_input_gamepad = true;
        }
        const auto held = static_cast<ui::NavMask>(
            pad_nav & (ui::Bit(ui::NavKey::Confirm) | ui::Bit(ui::NavKey::Back)));
        const ui::NavMask fired = ov.nav.Update(held, dt);
        if (fired != 0U)
        {
            overlay_detail::HandleDiscPickerPathPad(ov, fired);
        }
        return;
    }
    bool saw_pad = false;
    const ui::NavMask held = PollBootNav(pad, saw_pad);
    if (saw_pad)
    {
        ov.last_input_gamepad = true;
    }
    ov.nav_fired = ov.nav.Update(held, dt);
}

ui::Rect LayoutBootCardRect(const ui::UIFrame& frame, float margin, float hint_h, float pad,
                            float f, float card_w, float head_h, float btn_h,
                            std::vector<std::string>& lines)
{
    const float avail_h =
        frame.Safe().H() - hint_h - (margin * kDouble) - (pad * kDouble) - head_h - btn_h - f;
    const auto max_lines =
        static_cast<std::size_t>(std::max(1.0F, avail_h / (f * kBodyLineStepEm)));
    if (lines.size() > max_lines)
    {
        lines.resize(max_lines);
    }
    const float card_h = (pad * kDouble) + head_h +
                         (static_cast<float>(lines.size()) * f * kBodyLineStepEm) + f + btn_h;
    const ui::Rect safe = frame.Safe();
    const float top = safe.y0 + std::max(margin, (safe.H() - hint_h - card_h) * kHalf);
    const float left = safe.x0 + ((safe.W() - card_w) * kHalf);
    return {left, top, left + card_w, top + card_h};
}

void HandleBootKeyDown(OverlayState& ov, const SDL_KeyboardEvent& key)
{
    if (ov.boot_phase == BootPhase::Picker)
    {
        overlay_detail::HandleDiscPickerKeyDown(ov, key);
        return;
    }
    if (key.key == SDLK_ESCAPE)
    {
        DismissBoot(ov);
    }
    else if (key.key == SDLK_F && ov.boot_phase == BootPhase::CrashRecovery &&
             !ov.boot.crash_folder.empty())
    {
        (void)frontend::OpenDirectoryUrl(ov.boot.crash_folder);
    }
}

void StepBootButtonNav(OverlayState& ov, std::span<const BootButton> buttons)
{
    if (buttons.empty())
    {
        return;
    }
    const int max_b = static_cast<int>(buttons.size()) - 1;
    ov.boot.focused_btn = core::Clamp(ov.boot.focused_btn, 0, max_b);
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Left)) != 0U)
    {
        ov.boot.focused_btn = std::max(0, ov.boot.focused_btn - 1);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Right)) != 0U)
    {
        ov.boot.focused_btn = std::min(max_b, ov.boot.focused_btn + 1);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        buttons[static_cast<std::size_t>(ov.boot.focused_btn)].run(ov);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        DismissBoot(ov);
    }
}

void ResetBootPromptFields(OverlayState& ov)
{
    ov.boot.title.clear();
    ov.boot.subtitle.clear();
    ov.boot.message.clear();
    ov.boot.log_path.clear();
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path.clear();
    }
    ov.boot.attempted_path.clear();
    ov.boot.validated_path.clear();
    ov.boot.check = nullptr;
    ov.boot.focused_btn = 0;
    ov.boot.picker_focus = 0;
    ov.boot.picker_pointer = {-1.0F, -1.0F};
    ov.boot.accessibility_open = false;
    ov.boot.accessibility_return_focus = 0;
    ov.boot.accessibility_status.clear();
    ov.boot.editing_path = false;
    ov.boot.drag_over = false;
    ov.boot.path_input.clear();
    ov.boot.validation_heading.clear();
    ov.boot.validation_detail.clear();
    ov.boot.validation = BootValidationKind::None;
    ov.boot.success_deadline_ns = 0U;
    ov.boot.recent_discs.clear();
    ov.boot.accepted = false;
    ov.boot.dismissed = false;
    ov.boot.crash_can_resume = false;
    ov.boot.crash_folder.clear();
}

std::string BootPickerMessage(const machine::Game& game, std::string_view message)
{
    return message.empty()
               ? std::format("Select your {} ({}, {}) .cue, raw .bin or extracted BIN "
                             "folder to begin.\nChoose a file below, drag and drop it onto this "
                             "window, or enter a path.",
                             game.title, game.region, game.serial)
               : std::string(message);
}

bool RunBootModal(const machine::Game& game, BootPhase phase, std::string title,
                  std::string message, std::string log_path, const DiscCheck* check,
                  const Settings* settings, Settings* editable_settings = nullptr,
                  std::filesystem::path settings_file = {})
{
    frontend::SetHeadlessMode(false);
    const std::string win_title(game.title);
    frontend::SetWindowTitle(win_title.c_str());
    CSDLInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.game = &game;
    cfg.input = &input;
    cfg.settings = editable_settings;
    cfg.settings_file = std::move(settings_file);
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ResetBootPromptFields(ov);
    ov.boot_phase = phase;
    ov.boot.title = std::move(title);
    ov.boot.subtitle = std::format("{} ({})", game.region, game.serial);
    ov.boot.message = std::move(message);
    ov.boot.log_path = std::move(log_path);
    ov.boot.check = check;
    if (phase == BootPhase::Picker)
    {
        overlay_detail::PopulateDiscPicker(ov, game, settings);
    }
    while (!ov.boot.accepted && !ov.boot.dismissed && !frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        (void)input.PollRouter();
        StepBootLoopNav(ov, input.GamepadState());
        if (phase == BootPhase::Picker && ov.boot.validation == BootValidationKind::Success &&
            !ov.boot.accessibility_open && !ov.boot.editing_path &&
            SDL_GetTicksNS() >= ov.boot.success_deadline_ns)
        {
            ov.boot.accepted = true;
            break;
        }
        if (phase == BootPhase::Picker)
        {
            (void)overlay_detail::TryAcceptPendingBootDisc(ov);
        }
        frontend::PresentPausedFrame();
    }
    return ov.boot.accepted;
}

} // namespace

namespace overlay_detail
{

void HandleBootSDLEvent(OverlayState& ov, const SDL_Event& event)
{
    if (ov.boot_phase == BootPhase::Picker)
    {
        HandleDiscPickerDrop(ov, event);
    }
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        HandleBootKeyDown(ov, event.key);
    }
    if (ov.gpu_ready && ov.active_backend != nullptr)
    {
        ov.active_backend->ProcessEvent(event);
    }
}

void DrawBootCardFrame(OverlayState& ov, std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    if (ov.boot_phase == BootPhase::Picker)
    {
        DrawDiscPickerFrame(ov);
        return;
    }
    const ui::UIFrame frame = CurrentFrame(ov);
    const ui::Canvas c(ov.active_backend, frame);
    const float f = c.Px(kFontPx);
    const float pad = f * kPadEm;
    const float margin = c.Px(kMarginPx);
    c.Fill(frame.Window(), ui::Color(theme::kBackdropOpaque));
    const float hint_h = f * kHintHeightEm;
    const float card_w = std::min(frame.Safe().W() - (margin * kDouble),
                                  core::Clamp(frame.Safe().W() * kCardWidthFrac,
                                              c.Px(kCardMinWidthPx), c.Px(kCardMaxWidthPx)));
    const float inner = card_w - (pad * kDouble);
    auto lines = WrapLines(c, message, f, inner);
    const std::vector<BootButton> buttons = BootButtons(ov);
    StepBootButtonNav(ov, buttons);
    const BootButtonLayout btn_layout = LayoutBootButtons(c, buttons, f, inner);
    const float head_h = (f * kHeadingStepEm) + (subtitle.empty() ? 0.0F : f * kSubtitleStepEm);
    const ui::Rect card =
        LayoutBootCardRect(frame, margin, hint_h, pad, f, card_w, head_h, btn_layout.height, lines);
    const theme::UITheme ui_theme = ActiveTheme(ov);
    ui::DrawThemedPanel(c, card, ui_theme, 1.0F, f * kCardRadiusEm);
    if (!ui_theme.HasSkin())
    {
        const bool warn_bar = is_fatal || ov.boot_phase == BootPhase::CrashRecovery;
        c.Fill(ui::Rect{card.x0, card.y0, card.x1, card.y0 + c.Px(kAccentBarPx)},
               ui::Color(warn_bar ? theme::kDanger : ui_theme.accent));
    }
    c.Note(ui::ProbeKind::Region, "boot", card);
    const float body_end = DrawBootCardText(c, card, pad, inner, f, heading, subtitle, lines);
    DrawBootButtons(c, ov, card.x0 + pad, body_end, f, buttons, btn_layout.rects, ui_theme);
    const ui::Rect safe = frame.Safe();
    const ui::Rect hints{safe.x0 + margin, safe.y1 - margin - hint_h, safe.x1 - margin,
                         safe.y1 - margin};
    const std::span<const ui::HintSpec> spec =
        is_fatal ? std::span<const ui::HintSpec>(ui::kFatalHints)
                 : std::span<const ui::HintSpec>(ui::kPickerHints);
    ui::DrawHints(c, hints, f * kFooterHintFontEm, spec, ov.bindings, ActiveDevice(ov));
    c.Note(ui::ProbeKind::Region, "boot-footer", hints);
}

} // namespace overlay_detail

bool RunBootDiscPicker(const machine::Game& game, std::string_view message, const DiscCheck& check,
                       const Settings* settings)
{
    return RunBootModal(game, BootPhase::Picker, std::string(game.title),
                        BootPickerMessage(game, message), {}, &check, settings);
}

void RunBootFatal(const machine::Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path)
{
    (void)RunBootModal(game, BootPhase::Fatal, std::format("{} cannot start", game.title),
                       std::string(sentence), log_path.string(), nullptr, nullptr);
}

CrashRecoveryChoice OverlayController::RunCrashRecovery(std::string_view summary,
                                                        const std::filesystem::path& crash_folder,
                                                        const std::filesystem::path& resume_zip,
                                                        bool can_resume)
{
    if (!m_state || !m_state->installed)
    {
        return CrashRecoveryChoice::Dismiss;
    }
    OverlayState& ov = *m_state;
    ResetBootPromptFields(ov);
    ov.boot_phase = BootPhase::CrashRecovery;
    ov.boot.title = "Crash Detected";
    ov.boot.subtitle = resume_zip.empty()
                           ? "Previous session ended unexpectedly"
                           : std::format("Bundle saved: {}", resume_zip.filename().string());
    ov.boot.message = summary.empty()
                          ? "The previous session ended unexpectedly. You can resume from the last "
                            "backup or open the crash folder to share the bundle."
                          : std::string(summary);
    ov.boot.crash_can_resume = can_resume;
    ov.boot.crash_folder = crash_folder;
    while (!ov.boot.accepted && !ov.boot.dismissed && !frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        if (ov.cfg.input != nullptr)
        {
            (void)ov.cfg.input->PollRouter();
        }
        StepBootLoopNav(ov, overlay_detail::ActivePadState(ov));
        frontend::PresentPausedFrame();
    }
    return ov.boot.accepted ? CrashRecoveryChoice::Resume : CrashRecoveryChoice::Dismiss;
}

std::string WrongDiscSentence(const std::optional<std::string>& found, const machine::Game& game,
                              std::string_view reason)
{
    if (!found)
    {
        return std::format("This is not a PlayStation disc. Drop your {} ({}, {}) "
                           "disc image or its extracted folder.",
                           game.title, game.region, game.serial);
    }
    if (*found != game.serial)
    {
        return std::format("This is {}, but this build plays {} ({}, {}). Drop "
                           "that disc instead.",
                           *found, game.title, game.region, game.serial);
    }
    return std::format("This disc is not the supported release ({}): {}. It may be damaged; make "
                       "the image again.",
                       game.serial, reason);
}

std::filesystem::path ExecutableDir()
{
    return frontend::ExecutableDir();
}

bool IsPortableMode()
{
    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    const std::filesystem::path exe_dir = frontend::ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    return frontend::ResolveConfigDir(config_name);
}

bool AskForDisc(const machine::Game& game, std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file, Settings* settings)
{
    return !frontend::IsWindowlessVideoDriver() &&
           RunBootModal(game, BootPhase::Picker, std::string(game.title),
                        BootPickerMessage(game, message), {}, &check, settings, settings,
                        settings_file);
}

void ShowFatal(const machine::Game& game, std::string_view sentence)
{
    const auto log = core::Log::Path();
    if (!frontend::IsWindowlessVideoDriver() &&
        std::string_view(frontend::GetGpuDriverName()) != "none")
    {
        RunBootFatal(game, sentence, log);
        return;
    }
    std::string text(sentence);
    if (!log.empty())
    {
        text += "\n\nDetails are in " + log.string();
    }
    frontend::ShowHostErrorDialog(game.title, text);
}

} // namespace engine
