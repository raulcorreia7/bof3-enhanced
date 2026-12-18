#include "base/log.h"
#include "base/math.h"
#include "engine/feature_flags.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "platform/window/host.h"
#include "ui/screens/console.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

constexpr int kPercentStep = 5;
constexpr int kStickMaxPercent = 95;
constexpr int kTriggerMinPercent = 5;

void AddLanguageRow(OverlayState& ov, std::vector<ui::Row>& rows)
{
    if (ov.cfg.vanilla || ov.cfg.languages.empty() || !ov.cfg.language_index ||
        !ov.cfg.select_language)
    {
        return;
    }
    constexpr std::string_view kLabel = "Language";
    const auto translated = ov.localization.Text("action.language.label", kLabel);
    auto label =
        translated == kLabel ? std::string(kLabel) : std::format("{} / {}", kLabel, translated);
    const auto help = ov.localization.Text(
        "action.language.help",
        "Change the menu language. Game dialogue stays in its original language.");
    rows.push_back(ui::Choice(
        std::move(label), ov.cfg.languages, ov.cfg.language_index,
        [&ov](int index)
        {
            if (!ov.cfg.select_language(index))
            {
                PushToast(ov, "Could not change language", theme::kDanger);
            }
        },
        std::string(help)));
}

[[maybe_unused]] ui::Row MakeRewindRow(OverlayState& ov, Settings& st)
{
    auto detail = [&ov, &st]() -> std::string
    {
        if (!st.rewind_enabled)
        {
            return std::string(ov.localization.Text("value.off", "Off"));
        }
        const std::size_t frames = RewindFrameCount(ov);
        if (frames == 0U)
        {
            return std::string(ov.localization.Text("value.empty", "Empty"));
        }
        constexpr float kMinWholeSecondThreshold = 0.5F;
        const float sec = RewindBufferedSeconds(ov);
        if (sec < kMinWholeSecondThreshold)
        {
            return "<1s";
        }
        return std::format("{:.0f}s", sec);
    };
    if (!st.rewind_enabled)
    {
        return LocalizeAction(ov.localization, "action.rewind",
                              ui::Action(
                                  "Rewind Timeline",
                                  [&ov, &st]
                                  {
                                      st.rewind_enabled = true;
                                      SaveCurrentSettings(ov);
                                  },
                                  std::move(detail),
                                  "Rewind history is currently off. Enable rewind recording now?",
                                  "Scrub backward through recent gameplay frames."));
    }
    return LocalizeAction(
        ov.localization, "action.rewind",
        ui::Action(
            "Rewind Timeline", [&ov] { DispatchCommand(ov, OverlayCommand::OpenRewind); },
            std::move(detail), {}, "Scrub backward through recent gameplay frames."));
}

[[maybe_unused]] void AppendQuickSlotRows(OverlayState& ov, std::vector<ui::Row>& rows)
{
    rows.push_back(LocalizeAction(ov.localization, "action.quick_save",
                                  ui::Action(
                                      "Quick Save",
                                      [&ov]
                                      {
                                          DoSaveSlot(ov, ov.active_slot);
                                          CloseAllMenus(ov);
                                      },
                                      [&ov]
                                      {
                                          return std::format(
                                              "{} {}", ov.localization.Text("value.slot", "Slot"),
                                              ov.active_slot);
                                      },
                                      {}, "Save immediately to the active quick slot.")));
    rows.push_back(LocalizeAction(
        ov.localization, "action.quick_load",
        ui::Action(
            "Quick Load",
            [&ov]
            {
                const auto idx = static_cast<std::size_t>(ov.active_slot - 1);
                if (!ov.slots[idx].summary.occupied)
                {
                    PushToast(ov, std::format("Slot {} is empty", ov.active_slot),
                              ActiveTheme(ov).accent);
                    return;
                }
                DoLoadSlot(ov, ov.active_slot);
            },
            [&ov] { return SlotDetail(ov, ov.active_slot); }, {},
            "Load the active quick save slot, also one saved in an earlier session of this "
            "build.")));
}

void AppendQuickActions(OverlayState& ov, [[maybe_unused]] Settings& st, std::vector<ui::Row>& rows)
{
    if constexpr (engine::kSaveStatesEnabled)
    {
        rows.push_back(ui::Header("Save & Rewind"));
        AppendQuickSlotRows(ov, rows);
        rows.push_back(MakeSubRow(ov, "Save States", ui::SubViewKind::SaveStates, {},
                                  "Open the 2x5 save-state grid to load, save, or delete slots."));
        if (ov.cfg.open_card_save)
        {
            rows.push_back(
                LocalizeAction(ov.localization, "action.card_save", MakeCommandRow(ov, kCardSave)));
        }
        rows.push_back(MakeRewindRow(ov, st));
    }
    else if (ov.cfg.open_card_save)
    {
        rows.push_back(ui::Header("Save"));
        rows.push_back(
            LocalizeAction(ov.localization, "action.card_save", MakeCommandRow(ov, kCardSave)));
    }
    rows.push_back(ui::Header("Extras"));
}

bool IsSettingModified(const SettingSpec& spec, const Settings& st)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        return spec.get_bool(st) != spec.default_bool;
    }
    if ((spec.type == SettingType::Choice || spec.type == SettingType::IntRange) &&
        spec.get_int != nullptr)
    {
        return spec.get_int(st) != spec.default_int;
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        return std::fabs(spec.get_float(st) - spec.default_float) > kMinVisibleAlpha;
    }
    if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        return !spec.get_string_list(st).empty();
    }
    return false;
}

std::string SectionModifiedSummary(const Settings& st, std::string_view section)
{
    int modified = 0;
    int total = 0;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section != section || spec.menu_page == SettingPage::None ||
            !HasRealChoice(spec, st))
        {
            continue;
        }
        ++total;
        if (IsSettingModified(spec, st))
        {
            ++modified;
        }
    }
    return modified > 0 ? std::format("{} of {} on", modified, total) : std::string();
}

void AppendGameplayEnhancedRows(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.rows.push_back(ui::Header("General"));
    AddLanguageRow(ov, t.rows);
    AppendSettingById(t.rows, st, "qol.message_speed", false);
    AppendSettingById(t.rows, st, "qol.fast_forward_speed", false);
    t.rows.push_back(ui::Header("Gameplay Options"));
    t.rows.push_back(MakeSubRow(
        ov, "Game Fixes", ui::SubViewKind::GameFixes,
        [&st] { return SectionModifiedSummary(st, "fixes"); },
        "Optional corrections for original game bugs."));
    t.rows.push_back(MakeSubRow(
        ov, "Quality of Life", ui::SubViewKind::QualityOfLife,
        [&st] { return SectionModifiedSummary(st, "qol"); },
        "Fast-forward, text speed, loading, movement and startup options."));
    t.rows.push_back(MakeSubRow(
        ov, "Cheats", ui::SubViewKind::Boosters,
        [&st] { return SectionModifiedSummary(st, "cheats"); },
        "Rewards, combat & survival, skills, field & shops, minigames and level locks."));
    if (HasPartyEditor(ov))
    {
        t.rows.push_back(MakeSubRow(
            ov, "Party Editor", ui::SubViewKind::PartyEditor, {},
            "Edit character levels, base stats, Masters, and move skills to the Skill Note."));
    }
    t.rows.push_back(ui::Header("Saves"));
    AddCategory(ov, st, t, ui::SubViewKind::RecoverySettings, "Autosave & Rewind",
                "Automatic saves, suspend and rewind history.");
    t.rows.push_back(MakeSubRow(
        ov, "Memory Cards", ui::SubViewKind::MemoryCards,
        [&st] { return st.memcard_slot1.empty() ? std::string("card1.mcr") : st.memcard_slot1; },
        "Manage PS1 memory card images."));
}

std::vector<std::pair<unsigned, unsigned>> CollectWindowResolutions(const Settings& st)
{
    static constexpr std::array<std::pair<unsigned, unsigned>, 13> kStandardRes = {{
        {640U, 480U},
        {960U, 720U},
        {1280U, 720U},
        {1280U, 800U},
        {1280U, 960U},
        {1440U, 1080U},
        {1600U, 900U},
        {1920U, 1080U},
        {1920U, 1200U},
        {2560U, 1080U},
        {2560U, 1440U},
        {3440U, 1440U},
        {3840U, 2160U},
    }};
    std::vector<std::pair<unsigned, unsigned>> dims;
    const auto [max_w, max_h] = frontend::AppendWindowModes(dims);
    for (const auto& [w, h] : kStandardRes)
    {
        if (max_w == 0U || (w <= max_w && h <= max_h))
        {
            dims.emplace_back(w, h);
        }
    }
    if (st.window_width > 0U && st.window_height > 0U)
    {
        dims.emplace_back(st.window_width, st.window_height);
    }
    std::ranges::sort(dims);
    dims.erase(std::ranges::unique(dims).begin(), dims.end());
    return dims;
}

int FindResolutionIndex(const std::vector<std::pair<unsigned, unsigned>>& available,
                        const Settings& st) noexcept
{
    for (std::size_t i = 0; i < available.size(); ++i)
    {
        if (available[i].first == st.window_width && available[i].second == st.window_height)
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

ui::Row WindowResolutionRow(OverlayState& ov, Settings& st)
{
    std::vector<std::pair<unsigned, unsigned>> available;
    std::vector<std::string> labels;
    const auto dims = CollectWindowResolutions(st);
    available.reserve(dims.size() + 1U);
    labels.reserve(dims.size() + 1U);
    available.emplace_back(0U, 0U);
    labels.emplace_back("Auto (Monitor Native)");
    for (const auto& [w, h] : dims)
    {
        available.emplace_back(w, h);
        labels.push_back(std::format("{}x{}", w, h));
    }

    return ui::Choice(
        "Window Resolution", std::move(labels),
        [&st, available] { return FindResolutionIndex(available, st); },
        [&ov, &st, available](int idx)
        {
            if (idx < 0 || !std::cmp_less(idx, available.size()))
            {
                return;
            }
            const auto [w, h] = available[static_cast<std::size_t>(idx)];
            st.window_width = w;
            st.window_height = h;
            if (ov.window != nullptr && !st.fullscreen && w > 0U && h > 0U)
            {
                frontend::SetHostWindowSizeInPixels(static_cast<int>(w), static_cast<int>(h));
            }
        },
        "Output window size. Auto (Monitor Native) adapts to the active display.");
}

}

void AddPlayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr CmdRowSpec kResume{"Resume", OverlayCommand::Resume, "",
                                        "Return immediately to the game."};
    static constexpr CmdRowSpec kReturnTitle{
        "Return to Title", OverlayCommand::ReturnToTitle,
        "Return to the title screen? Unsaved progress is lost.",
        "Reboot the game to its title screen."};
    static constexpr CmdRowSpec kSoftReset{
        "Soft Reset", OverlayCommand::SoftReset,
        "Restart the console from boot? Unsaved progress is lost.",
        "Restart the emulated console from boot."};
    static constexpr CmdRowSpec kExit{"Exit Game", OverlayCommand::ExitGame, "Exit the game?",
                                      "Close the port and return to the desktop."};
    const bool locked = AssistsLocked(ov);
    t.rows.push_back(LocalizeAction(ov.localization, "action.resume", MakeCommandRow(ov, kResume)));
    if (!locked)
    {
        AppendQuickActions(ov, st, t.rows);
    }
    if (!ov.cfg.vanilla)
    {
        static constexpr CmdRowSpec kGuide{
            "Pocket Guide", OverlayCommand::TogglePocketGuide, "",
            "Open the built-in BOF3 Pocket Codex and local guides reader."};
        t.rows.push_back(
            LocalizeAction(ov.localization, "action.pocket_guide", MakeCommandRow(ov, kGuide)));
    }
    if (CanManageMods(ov))
    {
        t.rows.push_back(MakeSubRow(
            ov, "Mods", ui::SubViewKind::Mods,
            [&ov]
            {
                return ov.localization.HasTranslations()
                           ? std::to_string(ov.cfg.mod_count())
                           : std::format("{} installed", ov.cfg.mod_count());
            },
            "Enable or disable external .pk4 mod packs."));
    }
    static constexpr CmdRowSpec kShot{"Screenshot", OverlayCommand::TakeScreenshot, "",
                                      "Capture a clean screenshot of the game viewport."};
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.screenshot", MakeCommandRow(ov, kShot)));
    t.rows.push_back(ui::Header("Leave Game"));
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.return_title", MakeCommandRow(ov, kReturnTitle)));
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.soft_reset", MakeCommandRow(ov, kSoftReset)));
    t.rows.push_back(LocalizeAction(ov.localization, "action.exit", MakeCommandRow(ov, kExit)));
}

void AddGameplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool locked = AssistsLocked(ov);
    if (!locked)
    {
        AppendGameplayEnhancedRows(ov, st, t);
    }
    t.rows.push_back(ui::Header("More Options"));
    AppendSettingById(t.rows, st, "audio.pause_on_focus_loss", locked);
    AppendSettingById(t.rows, st, "gameplay.developer_mode", locked);
    t.rows.push_back(LocalizeAction(ov.localization, "action.reset_all",
                                    ui::Action(
                                        "Reset All Settings", [&ov] { ResetAllSettings(ov); }, {},
                                        "Reset every setting and binding to the defaults?",
                                        "Restore all port settings and bindings to defaults.")));
}

void AddDisplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(ui::Header("Screen"));
    AppendSettingById(t.rows, st, "video.look_preset", vanilla);
    AppendSettingById(t.rows, st, "video.fullscreen", vanilla);
    t.rows.push_back(WindowResolutionRow(ov, st));
    AppendSettingById(t.rows, st, "video.internal_res", vanilla);
    AppendSettingById(t.rows, st, "video.aspect", vanilla);
    AppendSettingById(t.rows, st, "video.widescreen", vanilla);
    AppendSettingById(t.rows, st, "video.vsync", vanilla);
    t.rows.push_back(ui::Header("Fine-Tuning"));
    AddCategory(ov, st, t, ui::SubViewKind::TextureSettings, "Rendering & Textures",
                "Geometry precision, motion smoothing, anti-aliasing and texture scaling.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayFilters, "Screen Filters",
                "Output scaling filter, post anti-aliasing and display effects.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayExperimental, "Experimental",
                "Reactive lighting, sprite shadows, light shafts and atmosphere.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayColor, "Color & Sync",
                "VSync, dithering, color depth and FMV chroma smoothing.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayHud, "HUD & Accessibility",
                "Performance HUD, position, opacity, input display and flash reduction.");
    t.rows.push_back(LocalizeAction(
        ov.localization, "action.reset_display",
        ui::Action(
            "Reset Display Settings", [&ov]
            { ResetSettingsPage(ov, SettingPage::Display, "Display settings reset to defaults"); },
            {}, "Reset every Display setting to its default?")));
}

void AddSoundTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(ui::Header("Volume"));
    AppendSettingById(t.rows, st, "audio.volume", vanilla);
    AppendSettingById(t.rows, st, "audio.muted", vanilla);
    AppendSettingById(t.rows, st, "audio.music_volume", vanilla);
    AppendSettingById(t.rows, st, "audio.sfx_volume", vanilla);
    const std::size_t out_hdr = t.rows.size();
    t.rows.push_back(ui::Header("Output"));
    const bool has_out = AppendSettingsById(
        t.rows, st, {"audio.device", "audio.latency", "audio.low_pass", "audio.character"}, vanilla,
        &ov.dynamic_choices);
    if (!has_out)
    {
        t.rows.resize(out_hdr);
    }
    const std::size_t beh_hdr = t.rows.size();
    t.rows.push_back(ui::Header("Behavior"));
    const bool has_beh = AppendSettingsById(
        t.rows, st, {"qol.fast_forward_audio", "audio.mute_on_focus_loss"}, vanilla);
    if (!has_beh)
    {
        t.rows.resize(beh_hdr);
    }
    t.rows.push_back(LocalizeAction(
        ov.localization, "action.reset_sound",
        ui::Action(
            "Reset Sound Settings", [&ov]
            { ResetSettingsPage(ov, SettingPage::Sound, "Sound settings reset to defaults"); }, {},
            "Reset every Sound setting to its default?")));
}

void AddStickSliders(OverlayState& ov, std::vector<ui::Row>& rows)
{
    struct StickSliderSpec
    {
        const char* label;
        float StickConfig::* field;
        int lo;
        const char* help;
    };

    static constexpr std::array<StickSliderSpec, 4> kStickSliders = {{
        {"Left Stick Dead Zone", &StickConfig::left_deadzone, 0,
         "Inner dead zone for movement stick input."},
        {"Diagonal Threshold", &StickConfig::left_diagonal, 0,
         "Off-axis threshold for 8-way diagonal detection."},
        {"Camera Stick Dead Zone", &StickConfig::right_deadzone, 0,
         "Inner dead zone for right-stick L1/R1 camera turn."},
        {"Trigger Threshold", &StickConfig::trigger_threshold, kTriggerMinPercent,
         "Press depth required to trigger L2/R2."},
    }};
    for (const StickSliderSpec& s : kStickSliders)
    {
        float& val = ov.bindings.sticks.*s.field;
        rows.push_back(ui::Slider(
            s.label, s.lo, kStickMaxPercent, kPercentStep, "%",
            [&val] { return static_cast<int>(std::lround(val * kPercentF)); },
            [&val, &ov](int p)
            {
                val = static_cast<float>(p) / kPercentF;
                ov.bindings_dirty = true;
            },
            s.help));
    }
}

void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.rows.push_back(ui::Header("Remap"));
    t.rows.push_back(MakeSubRow(ov, "Controller", ui::SubViewKind::GamepadBindings, {},
                                "Remap controller buttons and chords."));
    t.rows.push_back(MakeSubRow(ov, "Keyboard", ui::SubViewKind::KeyboardBindings, {},
                                "Remap keyboard keys and shortcuts."));
    if (!ov.cfg.vanilla)
    {
        t.rows.push_back(MakeSubRow(ov, "Quick Wheel", ui::SubViewKind::RadialSlots, {},
                                    "Assign quick commands and cheats to the 6 wheel slots."));
    }
    t.rows.push_back(ui::Header("Options"));
    AppendSettingRows(t.rows, st, SettingPage::Controls, SettingTier::Basic, ov.cfg.vanilla);
    t.rows.push_back(MakeSubRow(ov, "Sticks & Triggers", ui::SubViewKind::StickSettings, {},
                                "Tune dead zones, diagonals and trigger thresholds."));
    t.rows.push_back(LocalizeAction(ov.localization, "action.reset_controls",
                                    ui::Action(
                                        "Reset Controls", [&ov] { ResetBindings(ov); }, {},
                                        "Reset all key and button bindings to their defaults?",
                                        "Restore default gamepad and keyboard bindings.")));
}

void AddDeveloperTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr std::array<const char*, 4> kLogNames = {"error", "warn", "info", "debug"};
    static constexpr CmdRowSpec kConsole{"Open Console (~)", OverlayCommand::OpenConsole, "",
                                         "Open the live log and command console."};
    t.rows.push_back(MakeCommandRow(ov, kConsole));
    t.rows.push_back(ui::Choice(
        "Log Level", {"Error", "Warn", "Info", "Debug"},
        [] { return static_cast<int>(core::Log::GetLevel()); },
        [&st](int idx)
        {
            const auto lvl = static_cast<core::LogLevel>(core::Clamp(idx, 0, 3));
            core::Log::SetLevel(lvl);
            st.log_level = kLogNames[static_cast<std::size_t>(lvl)];
        },
        "Set runtime log verbosity immediately."));
    AppendSettingRows(t.rows, st, SettingPage::Developer, SettingTier::Basic, false);
    t.rows.push_back(ui::Action(
        "Open Config Folder", [&ov] { OpenConfigFolder(ov); }, {}, {},
        "Open the folder containing bof3.toml and saves."));
    t.rows.push_back(ui::Action(
        "Run Diagnostics",
        [&ov]
        {
            OpenConsole(ov);
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        },
        {}, {}, "Open console and print current runtime diagnostic status."));
}

}
