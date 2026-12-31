#include "engine/cheats/cheats.h"
#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/log/log.h"
#include "engine/core/log/log_core.h"
#include "engine/core/math/math.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/input/keybindings.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/window/host.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/mod_menu_contributor.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/feedback.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

bool HasGameSession(const OverlayState& ov) noexcept
{
    const auto* game = ov.cfg.host.game;
    if (!game || !game->read_scene_state)
    {
        return true;
    }
    const auto phase = game->read_scene_state().phase;
    return phase == ScenePhase::Gameplay || phase == ScenePhase::InGameMenu ||
           phase == ScenePhase::DevRoom;
}

namespace
{

constexpr int kPercentStep = 5;
constexpr int kStickMaxPercent = 95;
constexpr int kTriggerMinPercent = 5;

constexpr int kMenuOrderRoot = 0;
constexpr int kMenuOrderAccessibility = 5;
constexpr int kMenuOrderFirst = 10;
constexpr int kMenuOrderModStore = 15;
constexpr int kMenuOrderSecond = 20;
constexpr int kMenuOrderGuides = 25;
constexpr int kMenuOrderThird = 30;
constexpr int kMenuOrderDiagnostics = 35;
constexpr int kMenuOrderFourth = 40;
constexpr int kMenuOrderFifth = 50;
constexpr int kMenuOrderSixth = 60;
constexpr int kMenuOrderSearch = 1000;
constexpr int kTabOrderPlay = 0;
constexpr int kTabOrderGameplay = 1;
constexpr int kTabOrderDisplay = 2;
constexpr int kTabOrderAudio = 3;
constexpr int kTabOrderControls = 4;
constexpr int kTabOrderSystem = 5;
constexpr std::size_t kTabIconPlay = 6U;
constexpr std::size_t kTabIconGameplay = 9U;
constexpr std::size_t kTabIconDisplay = 10U;
constexpr std::size_t kTabIconAudio = 15U;
constexpr std::size_t kTabIconControls = 8U;
constexpr std::size_t kTabIconSystem = 14U;

std::vector<const SettingSpec*> GroupSpecs(std::string_view group)
{
    std::vector<const SettingSpec*> specs;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_group == group)
        {
            specs.push_back(&spec);
        }
    }
    std::ranges::sort(specs,
                      [](const SettingSpec* a, const SettingSpec* b)
                      {
                          if (a->menu_order != b->menu_order)
                          {
                              return a->menu_order < b->menu_order;
                          }
                          return a->id < b->id;
                      });
    return specs;
}

bool SettingVisibleInGroup(const SettingSpec& spec, std::string_view group,
                           const ui::MenuContext& context)
{
    if (spec.menu_page == SettingPage::None || spec.menu_group != group)
    {
        return false;
    }
    return ui::EvaluateSettingVisibility(spec, context.settings, context.conditions,
                                         context.choices);
}

bool HasVisibleSettingsForGroup(std::string_view group, const ui::MenuContext& context)
{
    return std::ranges::any_of(SettingsTable(), [&](const SettingSpec& spec)
                               { return SettingVisibleInGroup(spec, group, context); });
}

} // namespace

void LinkIfVisible(ui::PageBuilder& builder, ui::MenuContext& context, std::string_view page_id,
                   std::string label, std::function<std::string()> detail)
{
    if (const ui::PageRegistry* registry = builder.Registry(); registry != nullptr)
    {
        if (const ui::PageSpec* spec = registry->FindPage(page_id);
            spec != nullptr && registry->IsPageVisible(*spec, context))
        {
            builder.LinkPage(page_id, std::move(label), std::move(detail));
        }
    }
}

namespace
{

ui::Row MakeRewindRow(OverlayState& ov, Settings& st)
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

void AppendQuickSlotRows(OverlayState& ov, ui::PageBuilder& builder)
{
    ui::Row save = LocalizeAction(ov.localization, "action.quick_save",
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
                                      {}, "Save immediately to the active quick slot."));
    save.id = "action.quick_save";
    builder.Add(std::move(save));
    if (!ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary.occupied)
    {
        return;
    }
    ui::Row load = LocalizeAction(
        ov.localization, "action.quick_load",
        ui::Action(
            "Quick Load", [&ov] { DoLoadSlot(ov, ov.active_slot); },
            [&ov] { return SlotDetail(ov, ov.active_slot); }, {},
            "Load the active quick save slot, also one saved in an earlier session of this "
            "build."));
    load.id = "action.quick_load";
    builder.Add(std::move(load));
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
    const auto [max_w, max_h] = platform::AppendWindowModes(dims);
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

void ApplyWindowResolution(OverlayState& ov, Settings& st,
                           const std::vector<std::pair<unsigned, unsigned>>& available, int idx)
{
    if (idx < 0 || !std::cmp_less(idx, available.size()))
    {
        return;
    }
    const auto [w, h] = available[static_cast<std::size_t>(idx)];
    st.window_width = w;
    st.window_height = h;
    if (ov.window && !st.fullscreen && w > 0U && h > 0U)
    {
        platform::SetHostWindowSizeInPixels(static_cast<int>(w), static_cast<int>(h));
    }
}

void AddWindowResolutionRow(OverlayState& ov, Settings& st, ui::PageBuilder& builder)
{
    if (st.fullscreen)
    {
        return;
    }
    const std::vector<std::pair<unsigned, unsigned>> dims = CollectWindowResolutions(st);
    std::vector<std::pair<unsigned, unsigned>> available;
    std::vector<std::string> labels;
    available.reserve(dims.size() + 1U);
    labels.reserve(dims.size() + 1U);
    available.emplace_back(0U, 0U);
    labels.emplace_back("Auto (Monitor Native)");
    for (const auto& [w, h] : dims)
    {
        available.emplace_back(w, h);
        labels.push_back(std::format("{}x{}", w, h));
    }
    ui::Row row = ui::Choice(
        "Window Resolution", std::move(labels),
        [available, &st] { return FindResolutionIndex(available, st); },
        [&ov, &st, available](int idx) { ApplyWindowResolution(ov, st, available, idx); },
        "Output window size. Auto (Monitor Native) adapts to the active display.");
    row.id = "video.window_resolution";
    builder.Add(std::move(row));
}

} // namespace

void AppendSchemaSettings(ui::PageBuilder& builder, ui::MenuContext& context,
                          std::string_view page_id)
{
    (void)context;
    const std::vector<const SettingSpec*> specs = GroupSpecs(page_id);
    std::string_view current_section;
    bool grouped = false;
    for (const SettingSpec* spec : specs)
    {
        if (spec->menu_section != current_section)
        {
            builder.EndGroup();
            current_section = spec->menu_section;
            grouped = !current_section.empty();
            if (grouped)
            {
                builder.Group(std::string(current_section),
                              "group:" + std::string(page_id) + ":" + std::string(current_section));
            }
        }
        (void)builder.Setting(spec->id);
    }
    builder.EndGroup();
    builder.FlushAdvanced();
}

namespace
{

void AddResetSectionRow(ui::PageBuilder& builder, ui::MenuContext& context,
                        std::string_view page_id, std::string_view title)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    const std::string group_id(page_id);
    const std::string label_str(title);
    ui::Row reset = ui::Action(
        "Reset " + label_str, [&ov, group_id, label_str]
        { ResetSettingsGroup(ov, group_id, label_str + " settings reset to defaults"); }, {},
        "Reset all " + label_str + " settings to their defaults?",
        "Restore settings in this section to defaults.");
    reset.id = "action:reset_" + group_id;
    builder.Add(std::move(reset));
}

void BuildSchemaPage(ui::PageBuilder& builder, ui::MenuContext& context, std::string_view page_id,
                     std::string_view title)
{
    AppendSchemaSettings(builder, context, page_id);
    AddResetSectionRow(builder, context, page_id, title);
    builder.ModifiedFilter();
}

void AppendPlaySaveRows(OverlayState& ov, Settings& st, ui::PageBuilder& builder)
{
    if (core::kSaveStatesEnabled)
    {
        builder.Group("Save & Rewind", "group:save_rewind");
        AppendQuickSlotRows(ov, builder);
        builder.LinkPage("play.save_states");
        if (!st.rewind_enabled || RewindFrameCount(ov) > 0U)
        {
            ui::Row rewind = MakeRewindRow(ov, st);
            rewind.id = "action.rewind";
            builder.Add(std::move(rewind));
        }
    }
    else
    {
        builder.Group("Save", "group:save");
    }
    if (ov.cfg.host.open_card_save && HasGameSession(ov))
    {
        ui::Row card =
            LocalizeAction(ov.localization, "action.card_save", MakeCommandRow(ov, kCardSave));
        card.id = "action.card_save";
        builder.Add(std::move(card));
    }
    builder.EndGroup();
}

void AppendPlayExtras(OverlayState& ov, Settings& st, ui::PageBuilder& builder)
{
    builder.Group(std::string(ov.localization.Text("group.extras", "Extras")), "group:extras");
    builder.LinkPage(
        "play.memory_cards", {},
        [&st] { return st.memcard_slot1.empty() ? std::string("card1.mcr") : st.memcard_slot1; });
    builder.EndGroup();
}

void AppendLocalizedCommand(ui::PageBuilder& builder, OverlayState& ov, std::string_view action_id,
                            const CmdRowSpec& command, std::string row_id)
{
    ui::Row row = LocalizeAction(ov.localization, action_id, MakeCommandRow(ov, command));
    row.id = std::move(row_id);
    builder.Add(std::move(row));
}

void BuildPlayPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    Settings& st = *context.settings;
    static constexpr CmdRowSpec kResume{"Resume", OverlayCommand::Resume, "",
                                        "Return immediately to the game."};
    static constexpr CmdRowSpec kReturnTitle{
        "Return to Title", OverlayCommand::ReturnToTitle,
        "Return to the title screen? Unsaved progress is lost.",
        "Reboot the game to its title screen."};
    static constexpr CmdRowSpec kSoftReset{
        "Soft Reset", OverlayCommand::SoftReset,
        "Restart the game from the beginning? Unsaved progress is lost.",
        "Restart the game from the opening boot screen."};
    static constexpr CmdRowSpec kExit{"Exit Game", OverlayCommand::ExitGame, "Exit the game?",
                                      "Close the port and return to the desktop."};
    static constexpr CmdRowSpec kShot{"Screenshot", OverlayCommand::TakeScreenshot, "",
                                      "Capture a clean screenshot of the game viewport."};
    AppendLocalizedCommand(builder, ov, "action.resume", kResume, "action:resume");
    if (!AssistsLocked(ov))
    {
        AppendPlaySaveRows(ov, st, builder);
        AppendPlayExtras(ov, st, builder);
    }
    AppendLocalizedCommand(builder, ov, "action.screenshot", kShot, "action:screenshot");
    ui::Row header =
        ui::Header(std::string(ov.localization.Text("group.leave_game", "Leave Game")));
    header.id = "group:leave_game";
    builder.Add(std::move(header));
    if (HasGameSession(ov))
    {
        AppendLocalizedCommand(builder, ov, "action.return_title", kReturnTitle,
                               "action:return_title");
    }
    AppendLocalizedCommand(builder, ov, "action.soft_reset", kSoftReset, "action:soft_reset");
    AppendLocalizedCommand(builder, ov, "action.exit", kExit, "action:exit");
}

bool MatchesGroupPrefix(std::string_view menu_group, std::string_view page_id) noexcept
{
    if (menu_group == page_id)
    {
        return true;
    }
    return !page_id.empty() && menu_group.starts_with(page_id) &&
           menu_group.size() > page_id.size() && menu_group[page_id.size()] == '.';
}

bool SettingInSummary(const SettingSpec& spec, std::string_view page_id, bool cheat_only) noexcept
{
    if (cheat_only)
    {
        return spec.cheat && spec.visible_when != "never";
    }
    return MatchesGroupPrefix(spec.menu_group, page_id) && spec.visible_when != "never" &&
           (spec.type != SettingType::Choice || spec.choices.size() > 1U);
}

std::string SchemaModifiedSummary(const Settings* settings, std::string_view page_id,
                                  bool cheat_only)
{
    if (settings == nullptr)
    {
        return {};
    }
    int modified = 0;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (SettingInSummary(spec, page_id, cheat_only) && ui::IsSettingModified(spec, *settings))
        {
            ++modified;
        }
    }
    return modified > 0 ? std::format("{} modified", modified) : std::string();
}

} // namespace

void LinkWithModifiedSummary(ui::PageBuilder& builder, ui::MenuContext& context,
                             std::string_view page_id, bool cheat_only)
{
    const Settings* settings_view = context.settings;
    const std::string group_key = cheat_only ? std::string{} : std::string(page_id);
    LinkIfVisible(builder, context, page_id, {}, [settings_view, group_key, cheat_only]
                  { return SchemaModifiedSummary(settings_view, group_key, cheat_only); });
}

namespace
{

std::string SticksModifiedSummary(const OverlayState* ov)
{
    if (ov == nullptr)
    {
        return {};
    }
    constexpr float kStickEps = 0.001F;
    const StickConfig defaults{};
    const StickConfig& cur = ov->bindings.sticks;
    int modified = 0;
    modified += static_cast<int>(std::fabs(cur.left_deadzone - defaults.left_deadzone) > kStickEps);
    modified += static_cast<int>(std::fabs(cur.left_diagonal - defaults.left_diagonal) > kStickEps);
    modified +=
        static_cast<int>(std::fabs(cur.right_deadzone - defaults.right_deadzone) > kStickEps);
    modified +=
        static_cast<int>(std::fabs(cur.trigger_threshold - defaults.trigger_threshold) > kStickEps);
    return modified > 0 ? std::format("{} modified", modified) : std::string();
}

constexpr std::array<std::string_view, 7> kLevelLockCharNames = {
    "Ryu", "Nina", "Garr", "Teepo", "Rei", "Momo", "Peco",
};

} // namespace

std::string ActivePresetSummaryLabel(std::string_view setting_id, const Settings& settings)
{
    const SettingSpec* spec = FindSetting(setting_id);
    if (spec == nullptr || spec->choices.empty() || spec->get_int == nullptr)
    {
        return "Custom";
    }
    const int idx = ChoiceIndexForValue(*spec, spec->get_int(settings));
    return std::string(spec->choices[static_cast<std::size_t>(idx)].label);
}

namespace
{
void AppendPresetSummaryPill(ui::PageBuilder& builder, std::string id, std::string title,
                             std::string_view setting_id, const Settings& settings,
                             std::string help)
{
    const std::string preset_label = ActivePresetSummaryLabel(setting_id, settings);
    ui::Row pill = ui::Header(std::move(title));
    pill.id = std::move(id);
    pill.help = std::move(help);
    pill.badges.push_back(preset_label);
    builder.Add(std::move(pill));
}

void AppendGameplayOptionsGroup(ui::PageBuilder& builder, ui::MenuContext& context,
                                OverlayState& ov)
{
    builder.Group("Gameplay Options", "group:gameplay_options");
    LinkWithModifiedSummary(builder, context, "gameplay.pacing");
    if constexpr (core::kSaveStatesEnabled)
    {
        if (HasVisibleSettingsForGroup("gameplay.recovery", context))
        {
            LinkWithModifiedSummary(builder, context, "gameplay.recovery");
        }
    }
    LinkWithModifiedSummary(builder, context, "gameplay.balance", true);
    LinkWithModifiedSummary(builder, context, "gameplay.rewards", true);
    LinkIfVisible(builder, context, "gameplay.party_tools");
    if (HasPartyEditor(ov))
    {
        LinkIfVisible(builder, context, "gameplay.party_editor");
    }
    builder.EndGroup();
}

void BuildGameplayPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    if (!AssistsLocked(ov))
    {
        AppendPresetSummaryPill(builder, "gameplay.preset_pill", "Active Gameplay Preset",
                                "gameplay.mode_preset", *context.settings,
                                "Current gameplay profile detected from active options.");
        builder.Group("General", "group:general");
        (void)builder.Setting("gameplay.mode_preset");
        (void)builder.Setting("qol.message_speed");
        (void)builder.Setting("qol.fast_forward_speed");
        (void)builder.Setting("qol.battle_fast_forward");
        (void)builder.Setting("gameplay.master_alert");
        (void)builder.Setting("audio.pause_on_focus_loss");
        builder.EndGroup();
        AppendGameplayOptionsGroup(builder, context, ov);
    }
    else
    {
        builder.Group("More Options", "group:more_options");
        (void)builder.Setting("gameplay.master_alert");
        (void)builder.Setting("audio.pause_on_focus_loss");
        builder.EndGroup();
    }
    ui::Row reset = LocalizeAction(
        ov.localization, "action.reset_gameplay",
        ui::Action(
            "Reset Gameplay Settings",
            [&ov] { ResetSettingsGroup(ov, "gameplay", "Gameplay settings reset to defaults"); },
            {}, "Reset every Gameplay setting to its default?",
            "Restore settings on this page to defaults."));
    reset.id = "action:reset_gameplay";
    reset.badges.emplace_back("Page");
    builder.Add(std::move(reset));
    builder.ModifiedFilter();
}

void BuildDisplayPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    Settings& st = *context.settings;
    AppendPresetSummaryPill(builder, "display.preset_pill", "Active Look Preset",
                            "video.look_preset", st,
                            "Current visual preset detected from active display options.");
    builder.Group("Look", "group:look");
    (void)builder.Setting("video.look_preset");
    builder.EndGroup();
    builder.Group("Window", "group:window");
    (void)builder.Setting("video.fullscreen");
    AddWindowResolutionRow(ov, st, builder);
    (void)builder.Setting("video.vsync");
    (void)builder.Setting("video.frame_limit");
    builder.EndGroup();
    builder.Group("Resolution", "group:resolution");
    (void)builder.Setting("video.internal_res");
    (void)builder.Setting("video.aspect");
    (void)builder.Setting("video.widescreen");
    builder.EndGroup();
    builder.Group("Fine-Tuning", "group:fine_tuning");
    LinkWithModifiedSummary(builder, context, "display.rendering");
    LinkWithModifiedSummary(builder, context, "display.atmosphere");
    LinkWithModifiedSummary(builder, context, "display.fx");
    LinkWithModifiedSummary(builder, context, "display.color");
    LinkWithModifiedSummary(builder, context, "display.hud");
    builder.EndGroup();
    AppendGpuCapabilityRow(builder);
    ui::Row reset = LocalizeAction(
        ov.localization, "action.reset_display",
        ui::Action(
            "Reset Display Settings",
            [&ov] { ResetSettingsGroup(ov, "display", "Display settings reset to defaults"); }, {},
            "Reset every Display setting to its default?"));
    reset.id = "action:reset_display";
    reset.badges.emplace_back("Page");
    builder.Add(std::move(reset));
    builder.ModifiedFilter();
}

void BuildAudioPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    if (context.settings != nullptr)
    {
        AppendPresetSummaryPill(builder, "audio.preset_pill", "Active Sound DSP Preset",
                                "audio.preset", *context.settings,
                                "Current DSP preset detected from active audio options.");
    }
    AppendSchemaSettings(builder, context, "audio");
    ui::Row reset =
        LocalizeAction(ov.localization, "action.reset_sound",
                       ui::Action(
                           "Reset Audio Settings", [&ov]
                           { ResetSettingsGroup(ov, "audio", "Audio settings reset to defaults"); },
                           {}, "Reset every Audio setting to its default?"));
    reset.id = "action:reset_sound";
    reset.badges.emplace_back("Page");
    builder.Add(std::move(reset));
    builder.ModifiedFilter();
}

void BuildControlsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("Bindings & Wheel", "group:bindings_wheel");
    LinkIfVisible(builder, context, "controls.gamepad");
    LinkIfVisible(builder, context, "controls.keyboard");
    LinkWithModifiedSummary(builder, context, "controls.radial");
    LinkIfVisible(builder, context, "controls.sticks", {},
                  [ov_ptr = context.overlay] { return SticksModifiedSummary(ov_ptr); });
    if (context.conditions.touch_first)
    {
        LinkWithModifiedSummary(builder, context, "controls.touch");
    }
    builder.EndGroup();
    builder.Group("Prompts & Input", "group:prompts_input");
    (void)builder.Setting("gameplay.glyph_style");
    (void)builder.Setting("gameplay.turbo_confirm");
    builder.EndGroup();
    builder.Group("Rumble & Feedback", "group:rumble_feedback");
    (void)builder.Setting("feedback.preset");
    (void)builder.Setting("gameplay.vibration_strength");
    (void)builder.Setting("gameplay.vibration_combat");
    (void)builder.Setting("gameplay.vibration_field");
    (void)builder.Setting("gameplay.vibration_ui");
    (void)builder.Setting("gameplay.screen_shake");
    (void)builder.Setting("feedback.audio_ducking");
    if (ov.cfg.host.test_feedback)
    {
        ui::Row test_row = ui::Action(
            "Test Vibration", [&ov] { ov.cfg.host.test_feedback(); }, {}, "",
            "Play a short test pulse on the active controller.");
        test_row.id = "action:test_vibration";
        builder.Add(std::move(test_row));
    }
    builder.EndGroup();
    builder.FlushAdvanced();
    ui::Row reset = LocalizeAction(ov.localization, "action.reset_controls",
                                   ui::Action(
                                       "Reset Controls", [&ov] { ResetBindings(ov); }, {},
                                       "Reset all key and button bindings to their defaults?",
                                       "Restore default gamepad and keyboard bindings."));
    reset.id = "action:reset_controls";
    builder.Add(std::move(reset));
    builder.ModifiedFilter();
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
        ui::Row row = ui::Slider(
            s.label, s.lo, kStickMaxPercent, kPercentStep, "%",
            [&val] { return static_cast<int>(std::lround(val * kPercentF)); },
            [&val, &ov](int p)
            {
                val = static_cast<float>(p) / kPercentF;
                ov.bindings_dirty = true;
            },
            s.help);
        row.id = "stick:" + std::string(s.label);
        rows.push_back(std::move(row));
    }
}

void BuildControlsSticksPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    AddStickSliders(ov, builder.Rows());
    ui::Row reset = ui::Action(
        "Reset Stick Tuning",
        [&ov]
        {
            ov.bindings.sticks = StickConfig{};
            ov.bindings_dirty = true;
            PushToast(ov, "Stick tuning reset to defaults", ActiveTheme(ov).accent);
        },
        {}, "Reset stick dead zones and trigger threshold to defaults?",
        "Restore default analog stick and trigger thresholds.");
    reset.id = "action:reset_controls.sticks";
    builder.Add(std::move(reset));
}

struct ExperimentalSection
{
    std::string_view name;
    std::vector<const SettingSpec*> specs;
};

std::vector<ExperimentalSection> GroupExperimentalSections()
{
    const std::vector<const SettingSpec*> specs = GroupSpecs("display.atmosphere");
    std::vector<ExperimentalSection> groups;
    for (const SettingSpec* spec : specs)
    {
        auto it = std::ranges::find(groups, spec->menu_section, &ExperimentalSection::name);
        if (it == groups.end())
        {
            groups.push_back({spec->menu_section, {}});
            it = std::prev(groups.end());
        }
        it->specs.push_back(spec);
    }
    return groups;
}

bool IsCollapsibleExperimentalSection(std::string_view name)
{
    static constexpr std::array<std::string_view, 3> kCollapsibleSections = {
        "Lighting & Shadows", "Time & Weather", "Color & Surfaces"};
    return std::ranges::contains(kCollapsibleSections, name);
}

std::string_view AtmosphereSectionSlug(std::string_view section_name) noexcept
{
    if (section_name == "Lighting & Shadows")
    {
        return "lighting_shadows";
    }
    if (section_name == "Time & Weather")
    {
        return "time_weather";
    }
    if (section_name == "Color & Surfaces")
    {
        return "color_surfaces";
    }
    return {};
}

void AppendAtmosphereResetRow(ui::PageBuilder& builder, ui::MenuContext& context,
                              std::string_view section_name)
{
    const std::string_view slug = AtmosphereSectionSlug(section_name);
    if (context.overlay == nullptr || context.settings == nullptr || slug.empty())
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    const std::string name_str(section_name);
    ui::Row reset = ui::Action(
        "Reset " + name_str,
        [&ov, name_str]
        {
            ResetSettingsSection(ov, "display.atmosphere", name_str,
                                 name_str + " settings reset to defaults");
        },
        {}, "Reset all " + name_str + " settings to their defaults?",
        "Restore settings in this group to defaults.");
    reset.id = "action:reset_display.atmosphere." + std::string(slug);
    builder.Add(std::move(reset));
}

} // namespace

void AppendGpuCapabilityRow(ui::PageBuilder& builder)
{
    const platform::gfx::GpuFeatureCapabilities caps = platform::gfx::QueryGpuFeatureCapabilities();
    std::string detail =
        std::format("Tier: {} ({})", platform::gfx::GpuFeatureTierName(caps.tier), caps.driver);
    ui::Row row = ui::Action(
        "GPU Feature Tier", [] {}, [detail] { return detail; }, {},
        "Detected runtime GPU capability tier. Unsupported depth, HDR, or compute effects "
        "disable automatically.");
    row.id = "info:gpu_feature_tier";
    row.enabled = false;
    if (!caps.supports_scene_depth_mrt)
    {
        row.badges.emplace_back("No Depth MRT");
    }
    if (!caps.supports_hdr_float)
    {
        row.badges.emplace_back("No HDR Float");
    }
    if (!caps.supports_compute)
    {
        row.badges.emplace_back("No Compute");
    }
    if (caps.tier == platform::gfx::GpuFeatureTier::Basic)
    {
        row.badges.emplace_back("Basic Fallback");
    }
    builder.Add(std::move(row));
}

namespace
{

void AppendExperimentalGroup(ui::PageBuilder& builder, ui::MenuContext& context,
                             const ExperimentalSection& group)
{
    if (!IsCollapsibleExperimentalSection(group.name))
    {
        for (const SettingSpec* spec : group.specs)
        {
            (void)builder.Setting(spec->id);
        }
        return;
    }
    static constexpr std::array<std::string_view, 1> kDefaultOpenSections = {"Lighting & Shadows"};
    const bool default_open = std::ranges::contains(kDefaultOpenSections, group.name);
    const std::string key = "display.atmosphere:section:" + std::string(group.name);
    const bool open =
        context.expander_open ? context.expander_open(key, default_open) : default_open;
    const std::size_t count = group.specs.size();
    std::string count_label = std::format("{} {}", count, count == 1U ? "setting" : "settings");
    builder.Expander(std::string(group.name), key, default_open, {},
                     [label = std::move(count_label)] { return label; });
    if (!open)
    {
        return;
    }
    for (const SettingSpec* spec : group.specs)
    {
        (void)builder.Setting(spec->id);
    }
    AppendAtmosphereResetRow(builder, context, group.name);
}

void PreviewSpell(const Settings& st)
{
    constexpr std::uint16_t kFireSpell = 93U;
    constexpr std::int16_t kStageX = 236;
    constexpr std::int16_t kStageY = 168;
    constexpr std::uint8_t kSpellPower = 96U;
    constexpr int kSampleLevel = 1;
    const int level = std::max(kSampleLevel, st.spell_particles);
    const FeedbackEvent cast{.cue = FeedbackCueID::SpellCast,
                             .spell_id = kFireSpell,
                             .power = kSpellPower,
                             .origin_x = kStageX,
                             .origin_y = kStageY};
    DispatchVisualFeedbackEvent(cast, level, st.battle_modern_fx, st.experimental_spell_aura_mode);
    const FeedbackEvent impact{.cue = FeedbackCueID::SpellImpact,
                               .style = kFeedbackFlagSevere,
                               .spell_id = kFireSpell,
                               .power = kSpellPower,
                               .screen_x = kStageX,
                               .screen_y = kStageY};
    DispatchVisualFeedbackEvent(impact, level, std::max(st.battle_modern_fx, st.spell_impact_fx),
                                st.experimental_spell_aura_mode);
    if (st.combat_particles > 0)
    {
        const FeedbackEvent hit{
            .cue = FeedbackCueID::OutgoingCrit, .screen_x = kStageX, .screen_y = kStageY};
        DispatchVisualFeedbackEvent(hit, st.combat_particles, st.battle_modern_fx);
    }
    if (st.status_aura_fx > 0)
    {
        FieldEnvironment sample{};
        sample.region = SceneBattle;
        sample.combatant_count = 1U;
        sample.combatants[0].screen_x = kStageX;
        sample.combatants[0].screen_y = kStageY;
        sample.combatants[0].aura_flags = SceneAuraActive | SceneAuraDragonForm;
        EmitSustainedBattleAuras(sample, st.status_aura_fx, sample.frame,
                                 st.experimental_spell_aura_mode);
    }
}

platform::gfx::ParticleKind PreviewWeatherKind(int weather)
{
    using platform::gfx::ParticleKind;
    const auto choices = FindSetting("video.weather")->choices;
    const auto it = std::ranges::find(choices, weather, &ChoiceOption::value);
    const auto name = it == choices.end() ? std::string_view{} : it->config_name;
    if (name == "snow" || name == "blizzard")
    {
        return ParticleKind::Snow;
    }
    if (name == "rain" || name == "storm" || name == "showers" || name == "drizzle")
    {
        return ParticleKind::Rain;
    }
    if (name == "sandstorm")
    {
        return ParticleKind::DesertSand;
    }
    if (name == "leaves")
    {
        return ParticleKind::LeafPetal;
    }
    if (name == "embers")
    {
        return ParticleKind::Ember;
    }
    return name == "fireflies" ? ParticleKind::Firefly : ParticleKind::ChrysmSparkle;
}

void PreviewWeather(const Settings& st)
{
    constexpr float kStageCenter = 0.73F;
    constexpr float kStageSpread = 0.23F;
    constexpr float kSkyHeight = 0.30F;
    constexpr std::size_t kParticlesPerLevel = 32U;
    constexpr float kMoteSize = 1.8F;
    constexpr int kSampleLevel = 1;
    constexpr std::uint32_t kEmberTint = 0xFF802FU;
    constexpr std::uint32_t kFireflyTint = 0xFFF06AU;
    constexpr std::uint32_t kNeutralTint = 0xFFFFFFU;
    const auto level = static_cast<std::size_t>(std::max(kSampleLevel, st.ambient_particles));
    const auto kind = PreviewWeatherKind(st.weather);
    const auto color = kind == platform::gfx::ParticleKind::Ember     ? kEmberTint
                       : kind == platform::gfx::ParticleKind::Firefly ? kFireflyTint
                                                                      : kNeutralTint;
    platform::gfx::EmitParticles({.kind = kind,
                                  .count = kParticlesPerLevel * level,
                                  .origin_x = kStageCenter,
                                  .origin_y = kSkyHeight,
                                  .spread_x = kStageSpread,
                                  .spread_y = kStageSpread,
                                  .size = kMoteSize,
                                  .color_rgb = color});
}

void AddBurst(PageBuilder& builder, MenuContext& context, bool spell)
{
    if (!context.overlay || !context.settings || context.conditions.vanilla)
    {
        return;
    }
    auto& ov = *context.overlay;
    auto& st = *context.settings;
    auto row = Action(
        spell ? "Preview Spell Burst" : "Preview Particle & Weather Burst",
        [&ov, &st, spell]
        {
            StartLivePreview(ov);
            if (spell)
            {
                PreviewSpell(st);
            }
            else
            {
                PreviewWeather(st);
            }
        },
        {}, {}, "Play a single sample in the scene. Uses low intensity when particles are off.");
    row.id = spell ? "preview.spell" : "preview.weather";
    if (st.reduced_motion || st.flash_reduction)
    {
        row.enabled = false;
        row.help = "Preview unavailable with Reduced Motion or Flash Reduction.";
    }
    builder.Add(std::move(row));
}

void BuildVisualFxPage(PageBuilder& builder, MenuContext& context)
{
    AddBurst(builder, context, true);
    BuildSchemaPage(builder, context, "display.fx", "Visual FX");
}

void BuildExperimentalPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    AddBurst(builder, context, false);
    for (const ExperimentalSection& group : GroupExperimentalSections())
    {
        AppendExperimentalGroup(builder, context, group);
    }
    builder.FlushAdvanced();
    AddResetSectionRow(builder, context, "display.atmosphere", "Atmosphere");
    AppendGpuCapabilityRow(builder);
    builder.ModifiedFilter();
}

ui::Row LevelLockCharacterRow(Settings& st, std::size_t idx)
{
    const unsigned bit = 1U << static_cast<unsigned>(idx);
    const std::string_view name = kLevelLockCharNames[idx];
    ui::Row row = ui::Choice(
        "Level Lock: " + std::string(name), {"Off", "On"},
        [&st, bit] { return (static_cast<unsigned>(st.cheats.level_lock) & bit) != 0U ? 1 : 0; },
        [&st, bit](int locked)
        {
            const auto cur = static_cast<unsigned>(st.cheats.level_lock);
            st.cheats.level_lock = static_cast<int>(locked != 0 ? (cur | bit) : (cur & ~bit));
        },
        "Hold " + std::string(name) +
            "'s EXP at next level - 1 until unlocked so you can wait for Masters.");
    row.id = "cheats.level_lock." + std::string(name);
    return row;
}

void BuildCheatsLevelLockPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr ||
        AssistsLocked(*context.overlay))
    {
        return;
    }
    Settings& st = *context.settings;
    constexpr unsigned kAllLevelLockMask = 0xFFU;
    ui::Row all = ui::Choice(
        "Level Lock (All)", {"Off", "On"},
        [&st]
        {
            return (static_cast<unsigned>(st.cheats.level_lock) & kAllLevelLockMask) ==
                           kAllLevelLockMask
                       ? 1
                       : 0;
        },
        [&st](int locked)
        { st.cheats.level_lock = locked != 0 ? static_cast<int>(kAllLevelLockMask) : 0; },
        "Hold EXP at next level - 1 for all party members until Masters are unlocked.");
    all.id = "cheats.level_lock.all";
    builder.Add(std::move(all));
    for (std::size_t idx = 0U; idx < kLevelLockCharNames.size(); ++idx)
    {
        builder.Add(LevelLockCharacterRow(st, idx));
    }
}

void BuildCheatsPartyActionsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || AssistsLocked(*context.overlay))
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    static constexpr std::array<CmdRowSpec, 2> kBoosterCmds = {{
        {"Restore Party HP / AP", OverlayCommand::RestoreParty, "",
         "Refill active party members' HP and AP immediately."},
        {"Grant Max Zenny", OverlayCommand::GrantMaxZenny, "",
         "Set party Zenny to the maximum value."},
    }};
    for (std::size_t i = 0U; i < kBoosterCmds.size(); ++i)
    {
        ui::Row row = MakeCommandRow(ov, kBoosterCmds[i]);
        row.id = std::format("action:party_action_{}", i);
        builder.Add(std::move(row));
    }
}

void BuildPartyToolsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr ||
        AssistsLocked(*context.overlay))
    {
        return;
    }
    if (HasPartyEditor(*context.overlay))
    {
        builder.Group("Editor", "group:party_editor");
        LinkIfVisible(builder, context, "gameplay.party_editor");
        builder.EndGroup();
    }
    builder.Group("Party & Progression", "group:party_progression");
    (void)builder.Setting("cheats.party_change_anywhere");
    builder.EndGroup();
    builder.Group("Level Lock", "group:level_lock");
    BuildCheatsLevelLockPage(builder, context);
    builder.EndGroup();
    if (HasGameSession(*context.overlay))
    {
        builder.Group("Quick Party Actions", "group:party_actions");
        BuildCheatsPartyActionsPage(builder, context);
        builder.EndGroup();
    }
}

} // namespace

void BuildGuidesPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay && !context.conditions.vanilla)
    {
        AppendLocalizedCommand(
            builder, *context.overlay, "action.pocket_guide",
            {context.page_id == "system.guides" ? "Open Pocket Guide" : "Guides & Pocket Guide",
             OverlayCommand::TogglePocketGuide, "",
             "Read the Pocket Codex or a local guide from the guides folder."},
            "action.pocket_guide");
    }
}

namespace
{

ui::PageSpec SchemaPage(std::string id, std::string tab_id, std::string parent_id,
                        std::string label_key, std::string title, std::string help_key,
                        std::string help, int order, bool advanced_disclosure,
                        std::function<bool(const ui::MenuContext&)> visible = {})
{
    ui::PageSpec spec;
    spec.id = std::move(id);
    spec.tab_id = std::move(tab_id);
    spec.parent_id = std::move(parent_id);
    spec.label_key = std::move(label_key);
    spec.title = std::move(title);
    spec.help_key = std::move(help_key);
    spec.help = std::move(help);
    spec.layout = ui::PageLayoutKind::List;
    spec.order = order;
    spec.advanced_disclosure = advanced_disclosure;
    spec.visible = std::move(visible);
    const std::string page_id = spec.id;
    const std::string page_title = spec.title;
    spec.build = [page_id, page_title](ui::PageBuilder& builder, ui::MenuContext& context)
    { BuildSchemaPage(builder, context, page_id, page_title); };
    return spec;
}

using PageBuildFn = void (*)(ui::PageBuilder&, ui::MenuContext&);

void AddTab(ui::PageRegistry& registry, std::string id, std::string label_key, std::string title,
            std::string help_key, std::string help, std::size_t icon, int order)
{
    std::string root_page = id;
    registry.AddTab(ui::TabSpec{
        .id = std::move(id),
        .label_key = std::move(label_key),
        .title = std::move(title),
        .help_key = std::move(help_key),
        .help = std::move(help),
        .root_page = std::move(root_page),
        .icon_id = icon,
        .order = order,
    });
}

void AddRootPage(ui::PageRegistry& registry, std::string id, std::string title, PageBuildFn build)
{
    const std::string tab_id = id;
    registry.AddPage(ui::PageSpec{
        .id = std::move(id),
        .tab_id = tab_id,
        .title = std::move(title),
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderRoot,
        .build = build,
    });
}

std::function<bool(const ui::MenuContext&)> GroupVisible(const char* group, bool require_unlocked)
{
    return [group, require_unlocked](const ui::MenuContext& context)
    {
        return (!require_unlocked || !context.conditions.assists_locked) &&
               HasVisibleSettingsForGroup(group, context);
    };
}

void RegisterTabs(ui::PageRegistry& registry)
{
    AddTab(registry, "play", "tab.play.label", "Play", "tab.play.help",
           "Resume, take a screenshot, reset or exit.", kTabIconPlay, kTabOrderPlay);
    AddTab(registry, "gameplay", "tab.game.label", "Gameplay", "tab.game.help",
           "Pacing, saves, balance, scaling, rewards and party tools.", kTabIconGameplay,
           kTabOrderGameplay);
    AddTab(registry, "display", "tab.display.label", "Display", "tab.display.help",
           "Fullscreen, look preset, widescreen, rendering, filters and HUD.", kTabIconDisplay,
           kTabOrderDisplay);
    AddTab(registry, "audio", "tab.audio.label", "Audio", "tab.audio.help",
           "Volume sliders, output device, latency and focus audio behavior.", kTabIconAudio,
           kTabOrderAudio);
    AddTab(registry, "controls", "tab.controls.label", "Controls", "tab.controls.help",
           "Button prompt style, bindings, stick tuning and radial slots.", kTabIconControls,
           kTabOrderControls);
    AddTab(registry, "system", "tab.system.label", "System", "tab.system.help",
           "Accessibility, mods, language, guides, updates, diagnostics and developer.",
           kTabIconSystem, kTabOrderSystem);
}

void RegisterPlayPages(ui::PageRegistry& registry)
{
    AddRootPage(registry, "play", "Play", BuildPlayPage);
    registry.AddPage(ui::PageSpec{
        .id = "play.save_states",
        .tab_id = "play",
        .parent_id = "play",
        .label_key = "submenu.save_states.label",
        .title = "Save States",
        .help_key = "submenu.save_states.help",
        .help = "Open the 2x5 save-state grid to load, save, or delete slots.",
        .layout = ui::PageLayoutKind::Grid,
        .order = kMenuOrderFirst,
        .visible = [](const ui::MenuContext& context)
        { return core::kSaveStatesEnabled && !context.conditions.assists_locked; },
        .build = BuildSaveStatesPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "play.memory_cards",
        .tab_id = "play",
        .parent_id = "play",
        .label_key = "submenu.memory_cards.label",
        .title = "Memory Cards",
        .help_key = "submenu.memory_cards.help",
        .help = "Manage PS1 memory card images.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderSecond,
        .visible = [](const ui::MenuContext& context)
        { return !context.conditions.assists_locked; },
        .build = BuildMemoryCardsPage,
    });
}

void RegisterGameplayBalancePages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "gameplay.balance",
        .tab_id = "gameplay",
        .parent_id = "gameplay",
        .title = "Balance & Scaling",
        .help = "Scaling preset, curve, Dragon Trial difficulty, and focused tuning submenus.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderThird,
        .visible = GroupVisible("gameplay.balance", true),
        .build =
            [](ui::PageBuilder& builder, ui::MenuContext& context)
        {
            AppendSchemaSettings(builder, context, "gameplay.balance");
            builder.Group("Focused Tuning", "group:balance_tuning");
            LinkWithModifiedSummary(builder, context, "gameplay.balance.stats");
            LinkWithModifiedSummary(builder, context, "gameplay.balance.enemies");
            LinkWithModifiedSummary(builder, context, "gameplay.balance.survival");
            builder.EndGroup();
            AddResetSectionRow(builder, context, "gameplay.balance", "Balance & Scaling");
            builder.ModifiedFilter();
        },
    });
    registry.AddPage(SchemaPage(
        "gameplay.balance.stats", "gameplay", "gameplay.balance", "", "Stat & Combat Formulas", "",
        "Magic, healing, skill, crit, turn speed and battle regen scaling.", kMenuOrderFirst, true,
        GroupVisible("gameplay.balance.stats", true)));
    registry.AddPage(SchemaPage(
        "gameplay.balance.enemies", "gameplay", "gameplay.balance", "", "Encounters & Bosses", "",
        "Experimental area level bands, boss scaling modes and enemy packs.", kMenuOrderSecond,
        true, GroupVisible("gameplay.balance.enemies", true)));
    registry.AddPage(SchemaPage(
        "gameplay.balance.survival", "gameplay", "gameplay.balance", "", "Survival, AP & RNG", "",
        "Post-battle recovery, AP costs, damage caps, escape and RNG.", kMenuOrderThird, true,
        GroupVisible("gameplay.balance.survival", true)));
}

void RegisterGameplayPages(ui::PageRegistry& registry)
{
    AddRootPage(registry, "gameplay", "Gameplay", BuildGameplayPage);
    registry.AddPage(
        SchemaPage("gameplay.pacing", "gameplay", "gameplay", "", "Pacing & QoL", "",
                   "Fast-forward, loading, movement, startup and optional retail bug fixes.",
                   kMenuOrderFirst, true, GroupVisible("gameplay.pacing", true)));
    registry.AddPage(
        SchemaPage("gameplay.recovery", "gameplay", "gameplay", "submenu.recovery.label",
                   "Saves & Recovery", "submenu.recovery.help",
                   "Automatic saves, suspend and rewind history.", kMenuOrderSecond, true,
                   [](const ui::MenuContext& context)
                   {
                       return core::kSaveStatesEnabled && !context.conditions.assists_locked &&
                              HasVisibleSettingsForGroup("gameplay.recovery", context);
                   }));
    RegisterGameplayBalancePages(registry);
    registry.AddPage(SchemaPage("gameplay.rewards", "gameplay", "gameplay", "",
                                "Rewards, Skills & World", "",
                                "EXP, Zenny, drops, skills, Masters, encounters, shops and "
                                "minigames.",
                                kMenuOrderFourth, true, GroupVisible("gameplay.rewards", true)));
    registry.AddPage(ui::PageSpec{
        .id = "gameplay.party_tools",
        .tab_id = "gameplay",
        .parent_id = "gameplay",
        .title = "Party Tools",
        .help = "Per-character level locks, quick party restore and currency tools.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFifth,
        .visible = [](const ui::MenuContext& context)
        { return !context.conditions.assists_locked; },
        .build = BuildPartyToolsPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "gameplay.party_editor",
        .tab_id = "gameplay",
        .parent_id = "gameplay",
        .label_key = "submenu.party_editor.label",
        .title = "Party Editor",
        .help_key = "submenu.party_editor.help",
        .help = "Edit character levels, base stats, Masters, and move skills to the Skill Note.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderSixth,
        .visible = [](const ui::MenuContext& context)
        { return context.overlay != nullptr && HasPartyEditor(*context.overlay); },
        .build = BuildPartyEditorPage,
    });
}

void BuildRenderingPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    const std::vector<const SettingSpec*> specs = GroupSpecs("display.rendering");
    std::string_view current_section;
    for (const SettingSpec* spec : specs)
    {
        if (spec->menu_section != current_section)
        {
            builder.EndGroup();
            current_section = spec->menu_section;
            if (!current_section.empty())
            {
                builder.Group(std::string(current_section),
                              "group:display.rendering:" + std::string(current_section));
            }
        }
        (void)builder.Setting(spec->id);
    }
    builder.EndGroup();
    builder.FlushAdvanced();
    AddResetSectionRow(builder, context, "display.rendering", "Rendering & Anti-Aliasing");
    builder.ModifiedFilter();
}

void RegisterDisplayPages(ui::PageRegistry& registry)
{
    AddRootPage(registry, "display", "Display", BuildDisplayPage);
    registry.AddPage(ui::PageSpec{
        .id = "display.rendering",
        .tab_id = "display",
        .parent_id = "display",
        .label_key = "submenu.textures.label",
        .title = "Rendering & Anti-Aliasing",
        .help_key = "submenu.textures.help",
        .help = "Texture scaling and filtering, edge smoothing, screen filters, and motion.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFirst,
        .advanced_disclosure = true,
        .visible = GroupVisible("display.rendering", false),
        .build = BuildRenderingPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "display.atmosphere",
        .tab_id = "display",
        .parent_id = "display",
        .label_key = "submenu.display_atmosphere.label",
        .title = "Atmosphere & Lighting",
        .help_key = "submenu.display_atmosphere.help",
        .help = "Scene presets, lighting, shadows, time, weather and surfaces.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderSecond,
        .advanced_disclosure = false,
        .visible = GroupVisible("display.atmosphere", false),
        .build = BuildExperimentalPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "display.fx",
        .tab_id = "display",
        .parent_id = "display",
        .title = "Visual FX",
        .help = "Preview spell bursts, combat particles and auras.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderThird,
        .visible = GroupVisible("display.fx", false),
        .build = BuildVisualFxPage,
    });
    registry.AddPage(SchemaPage("display.color", "display", "display",
                                "submenu.display_color.label", "Color & HDR",
                                "submenu.display_color.help",
                                "Dithering, color depth, chroma smoothing, HDR, tone mapping, "
                                "bloom and opening movie.",
                                kMenuOrderFourth, true, GroupVisible("display.color", false)));
    registry.AddPage(SchemaPage("display.hud", "display", "display", "submenu.display_hud.label",
                                "HUD & Overlays", "submenu.display_hud.help",
                                "Performance HUD, position, opacity, UI font, UI scale, input "
                                "display and info panel.",
                                kMenuOrderFifth, true, GroupVisible("display.hud", false)));
}

void RegisterBindingPage(ui::PageRegistry& registry, const char* id, const char* label_key,
                         const char* title, const char* help_key, const char* help, int order,
                         bool gamepad)
{
    registry.AddPage(ui::PageSpec{
        .id = id,
        .tab_id = "controls",
        .parent_id = "controls",
        .label_key = label_key,
        .title = title,
        .help_key = help_key,
        .help = help,
        .layout = ui::PageLayoutKind::List,
        .order = order,
        .build = [gamepad](ui::PageBuilder& builder, ui::MenuContext& context)
        { BuildBindingsPage(builder, context, gamepad); },
    });
}

void RegisterControlWidgetPages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "controls.sticks",
        .tab_id = "controls",
        .parent_id = "controls",
        .label_key = "submenu.stick_tuning.label",
        .title = "Sticks & Triggers",
        .help_key = "submenu.stick_tuning.help",
        .help = "Tune dead zones, diagonals and trigger thresholds.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFourth,
        .build = BuildControlsSticksPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "controls.radial",
        .tab_id = "controls",
        .parent_id = "controls",
        .label_key = "submenu.radial_slots.label",
        .title = "Quick Wheel",
        .help_key = "submenu.radial_slots.help",
        .help = "Assign quick commands and cheats to the 6 wheel slots.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFifth,
        .visible = [](const ui::MenuContext& context) { return !context.conditions.vanilla; },
        .build = [](ui::PageBuilder& builder, ui::MenuContext& context)
        { BuildSchemaPage(builder, context, "controls.radial", "Quick Wheel"); },
    });
}

void RegisterControlsPages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "controls",
        .tab_id = "controls",
        .title = "Controls",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderRoot,
        .advanced_disclosure = true,
        .build = BuildControlsPage,
    });
    registry.AddPage(SchemaPage("controls.touch", "controls", "controls", "", "Touch Controls", "",
                                "Customize virtual touch gamepad layout, stick, and haptics.",
                                kMenuOrderFifth, false, [](const ui::MenuContext& context)
                                { return context.conditions.touch_first; }));
    RegisterBindingPage(registry, "controls.gamepad", "submenu.gamepad_bindings.label",
                        "Controller", "submenu.gamepad_bindings.help",
                        "Remap controller buttons and chords.", kMenuOrderSecond, true);
    RegisterBindingPage(registry, "controls.keyboard", "submenu.keyboard_bindings.label",
                        "Keyboard", "submenu.keyboard_bindings.help",
                        "Remap keyboard keys and shortcuts.", kMenuOrderThird, false);
    RegisterControlWidgetPages(registry);
}

void RegisterAudioPage(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "audio",
        .tab_id = "audio",
        .title = "Audio",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderRoot,
        .advanced_disclosure = true,
        .build = BuildAudioPage,
    });
}

void RegisterSystemModPages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "system.accessibility",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Accessibility Presets",
        .help = "Vision, hearing and motor presets with links to accessibility settings.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderAccessibility,
        .build = BuildAccessibilityPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "system.mods",
        .tab_id = "system",
        .parent_id = "system",
        .label_key = "submenu.mods.label",
        .title = "Mods",
        .help_key = "submenu.mods.help",
        .help = "Manage .zip packs and legacy .pk4 archives.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFirst,
        .apply_changes_on_action = false,
        .visible = [](const ui::MenuContext& context)
        { return context.conditions.mods_manageable; },
        .build = BuildModsPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "system.mod_store",
        .tab_id = "system",
        .parent_id = "system",
        .label_key = "submenu.mod_store.label",
        .title = "Mod Store",
        .help_key = "submenu.mod_store.help",
        .help = "Browse and install verified mod packs from GitHub and custom sources.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderModStore,
        .apply_changes_on_action = false,
        .visible = [](const ui::MenuContext& context)
        { return context.conditions.mods_manageable && context.conditions.mod_store; },
        .build = BuildModStorePage,
    });
}

void RegisterSystemLanguagePages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "system.languages",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Language & Packs",
        .help = "Choose the menu language and see installed language pack information.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderSecond,
        .visible = [](const ui::MenuContext& context) { return context.conditions.language; },
        .build = BuildLanguagesPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "system.guides",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Guides & Pocket Guide",
        .help = "Open the built-in BOF3 Pocket Codex and local guides reader.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderGuides,
        .visible = [](const ui::MenuContext& context) { return !context.conditions.vanilla; },
        .build = BuildGuidesPage,
    });
}

void RegisterSystemContentPages(ui::PageRegistry& registry)
{
    RegisterSystemModPages(registry);
    RegisterSystemLanguagePages(registry);
}

void RegisterUtilityPages(ui::PageRegistry& registry)
{
    registry.AddPage(ui::PageSpec{
        .id = "system.developer",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Developer",
        .help = "Debug rendering, audio output and developer tools.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderFourth,
        .visible = [](const ui::MenuContext& context) { return context.conditions.developer; },
        .build = BuildDeveloperPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = std::string(kSearchPageID),
        .label_key = "search.title",
        .title = "Search Settings",
        .help_key = "search.help",
        .help = "Search settings by name, description, synonym or configuration key.",
        .layout = ui::PageLayoutKind::Search,
        .order = kMenuOrderSearch,
        .build = BuildSearchPage,
    });
}

void RegisterSystemToolPages(ui::PageRegistry& registry)
{
    constexpr int kAchievementsOrderOffset = 5;
    registry.AddPage(ui::PageSpec{
        .id = "system.achievements",
        .tab_id = "system",
        .parent_id = "system",
        .title = "RetroAchievements",
        .help = "Configure RetroAchievements account status, Hardcore integrity, and toasts.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderThird - kAchievementsOrderOffset,
        .visible =
            [](const ui::MenuContext& context)
        {
            return core::kRetroAchievementsEnabled && !context.conditions.vanilla &&
                   context.overlay && context.overlay->cfg.host.achievements_status;
        },
        .build = BuildAchievementsPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "system.updates",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Updates",
        .help = "Show the installed version and configure verified launcher updates.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderThird,
        .visible = [](const ui::MenuContext&) { return core::kUpdaterEnabled; },
        .build = BuildUpdatesPage,
    });
    registry.AddPage(ui::PageSpec{
        .id = "system.diagnostics",
        .tab_id = "system",
        .parent_id = "system",
        .title = "Diagnostics",
        .help = "Logging, console, config folder and developer mode.",
        .layout = ui::PageLayoutKind::List,
        .order = kMenuOrderDiagnostics,
        .build = BuildDiagnosticsPage,
    });
    RegisterUtilityPages(registry);
}

void RegisterSystemPages(ui::PageRegistry& registry)
{
    AddRootPage(registry, "system", "System", BuildSystemPage);
    RegisterSystemContentPages(registry);
    RegisterSystemToolPages(registry);
}

ui::PageRegistry BuildBaseRegistry()
{
    ui::PageRegistry registry;
    RegisterTabs(registry);
    RegisterPlayPages(registry);
    RegisterGameplayPages(registry);
    RegisterDisplayPages(registry);
    RegisterAudioPage(registry);
    RegisterControlsPages(registry);
    RegisterSystemPages(registry);
    return registry;
}

const ui::PageRegistry& BaseRegistry()
{
    static const ui::PageRegistry s_registry = BuildBaseRegistry();
    return s_registry;
}

} // namespace

ui::PageRegistry BuildOverlayPageRegistry(OverlayState& ov, ui::MenuContext& context)
{
    ui::PageRegistry registry = BaseRegistry();
    if (CanManageMods(ov))
    {
        ui::ModMenuContributor contributor(ov);
        contributor.Contribute(context, registry);
    }
    return registry;
}

ui::MenuContext MakeNavigationContext(OverlayState& ov, Settings& fallback)
{
    ui::MenuContext context;
    context.settings = ov.cfg.host.settings != nullptr ? ov.cfg.host.settings : &fallback;
    context.localization = &ov.localization;
    context.choices = &ov.dynamic_choices;
    context.overlay = &ov;
    context.conditions.vanilla = ov.cfg.host.vanilla;
    context.conditions.assists_locked = AssistsLocked(ov);
    context.conditions.developer =
        ov.cfg.host.settings != nullptr && ov.cfg.host.settings->developer_mode;
    context.conditions.save_states = core::kSaveStatesEnabled;
    context.conditions.mods_manageable = CanManageMods(ov);
    context.conditions.mod_store = (ov.cfg.mods.store_refresh || ov.cfg.mods.store_refresh_async) &&
                                   (ov.cfg.mods.store_install || ov.cfg.mods.store_install_async);
    context.conditions.party_editor = HasPartyEditor(ov);
    context.conditions.language = !ov.cfg.host.vanilla && !ov.cfg.host.languages.empty() &&
                                  ov.cfg.host.language_index && ov.cfg.host.select_language;
    context.conditions.open_card_save = ov.cfg.host.open_card_save && HasGameSession(ov);
    const int dmode = context.settings->cheats.difficulty_scaling_mode;
    context.conditions.dragon_trial_mode = dmode == runtime::kDifficultyModeDragonTrial;
    context.conditions.enemy_level_mode = dmode == runtime::kDifficultyModeEnemyLevel;
    context.conditions.difficulty_scaling_active = dmode != runtime::kDifficultyModeOff;
    context.conditions.touch_first =
        platform::input::IsTouchFirstPlatform() || ov.cfg.host.initial_surface == "controls.touch";
    return context;
}

std::vector<ui::PageFrame> BuildNavigationFrames(const ui::PageRegistry& registry,
                                                 std::string_view page_id,
                                                 const std::vector<ui::PageFrame>& existing,
                                                 std::string_view focus_row)
{
    const std::vector<std::string> chain = registry.ParentChain(page_id);
    std::vector<ui::PageFrame> next;
    next.reserve(chain.size());
    for (std::size_t i = 0; i < chain.size(); ++i)
    {
        ui::PageFrame frame;
        frame.page_id = chain[i];
        for (const ui::PageFrame& old_frame : existing)
        {
            if (old_frame.page_id == frame.page_id)
            {
                frame = old_frame;
                break;
            }
        }
        if (i + 1U == chain.size() && !focus_row.empty())
        {
            frame.focus_key = std::string(focus_row);
        }
        next.push_back(std::move(frame));
    }
    return next;
}

void PushGlobalNavigationPage(ui::MenuState& menu, std::string_view page_id,
                              std::string_view focus_row)
{
    std::vector<ui::PageFrame>& frames = menu.FramesFor(menu.tab_id);
    if (frames.empty())
    {
        frames.push_back(ui::PageFrame{});
    }
    frames.push_back(ui::PageFrame{.page_id = std::string(page_id),
                                   .focus_key = std::string(focus_row),
                                   .scroll = 0.0F,
                                   .search_query = {},
                                   .focus_index = 0});
}

void NavigateMenuPage(OverlayState& ov, std::string_view page_id, std::string_view focus_row)
{
    Settings fallback;
    ui::MenuContext context = MakeNavigationContext(ov, fallback);
    const ui::PageRegistry registry = BuildOverlayPageRegistry(ov, context);
    const ui::PageSpec* spec = registry.FindPage(page_id);
    if (spec == nullptr || !registry.IsPageVisible(*spec, context))
    {
        return;
    }
    ui::MenuState& menu = ov.menu;
    if (menu.CurrentPageID() != page_id)
    {
        menu.ClearExpandersForPage(page_id);
    }
    if (!spec->tab_id.empty() && spec->tab_id != menu.tab_id)
    {
        if (const ui::TabSpec* tab = registry.FindTab(spec->tab_id); tab != nullptr)
        {
            menu.SetTab(tab->id, tab->root_page);
        }
    }
    if (const SettingSpec* target = FindSetting(focus_row); target != nullptr)
    {
        if (target->advanced)
        {
            menu.expanders[std::string(page_id) + ":advanced"] = true;
        }
        if (page_id == "display.atmosphere")
        {
            menu.expanders["display.atmosphere:section:" + std::string(target->menu_section)] =
                true;
        }
    }
    menu.in_tabs = false;
    menu.ClearEdit();
    if (spec->tab_id.empty())
    {
        PushGlobalNavigationPage(menu, page_id, focus_row);
        return;
    }
    std::vector<ui::PageFrame>& frames = menu.FramesFor(menu.tab_id);
    frames = BuildNavigationFrames(registry, page_id, frames, focus_row);
}

} // namespace ui::detail
