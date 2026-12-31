#include "engine/cheats/cheats.h"
#include "engine/core/feature_flags.h"
#include "engine/core/math/math.h"
#include "engine/input/keybindings.h"
#include "engine/platform/window/host.h"
#include "engine/saves/saves.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{
constexpr int kMetricsHUDModeCount = 3;
constexpr int kRadialCount = 6;
constexpr std::size_t kRadialHintCount = 5U;
constexpr int kRadialOpenDelayVBlanks = 5;
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kHalfPi = 0.5F * std::numbers::pi_v<float>;
constexpr float kRadialStickThreshold = 0.35F;
constexpr int kArcSegments = 18;
constexpr float kRadialFontPx = 17.0F;
constexpr float kRadialHintHeightRatio = 4.0F;
constexpr float kRadialOuterMaxPx = 230.0F;
constexpr float kRadialMarginXPx = 12.0F;
constexpr float kRadialMarginYPx = 8.0F;
constexpr float kRadialInnerRatio = 0.36F;
constexpr float kRadialBackdropAlpha = 0.6F;
constexpr float kRadialHotBorderPx = 3.0F;
constexpr float kRadialLabelWidthRatio = 1.1F;
constexpr float kRadialHubInsetPx = 2.0F;
constexpr float kRadialHubFontRatio = 0.88F;
constexpr float kRadialSubFontRatio = 0.72F;
constexpr float kRadialHubWidthRatio = 1.6F;
constexpr float kRadialHintGapPx = 6.0F;
constexpr float kRadialHalf = 0.5F;

#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
constexpr std::array<OverlayCommand, kRadialCount> kDefaultRadialCommands = {
    OverlayCommand::SaveActiveSlot,    OverlayCommand::LoadActiveSlot,  OverlayCommand::OpenRewind,
    OverlayCommand::ToggleFastForward, OverlayCommand::ToggleFastStory, OverlayCommand::OpenMenu,
};
#else
constexpr std::array<OverlayCommand, kRadialCount> kDefaultRadialCommands = {
    OverlayCommand::CardSave,         OverlayCommand::TakeScreenshot,
    OverlayCommand::ToggleQuickPause, OverlayCommand::ToggleFastForward,
    OverlayCommand::ToggleFastStory,  OverlayCommand::OpenMenu,
};
#endif

bool ActionHit(ActionMask mask, InputAction action) noexcept
{
    return (mask & ActionBit(action)) != 0U;
}

std::string FormatFastForwardLabel(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? std::string("Fast-Forward Max")
                                              : std::format("Fast-Forward {}x", speed);
}

bool FastForwardHeld(const OverlayState& ov, const RouterOutput& router)
{
    if (ov.mode != OverlayMode::Hidden)
    {
        return false;
    }
    return ActionHit(router.shell_active, InputAction::FastForwardHold) ||
           (!ov.cfg.host.settings->fast_forward_toggle && !ov.fast_forward_suppress_hold &&
            ActionHit(router.shell_active, InputAction::FastForward));
}

void ToggleFastForward(OverlayState& ov)
{
    ov.fast_forward_toggled = !ov.fast_forward_active;
    ov.fast_forward_active = ov.fast_forward_toggled;
    ov.fast_forward_suppress_hold = false;
    SyncEffectiveAudio(ov);
    PushToast(ov,
              ov.fast_forward_active && ov.cfg.host.settings != nullptr
                  ? FormatFastForwardLabel(ov.cfg.host.settings->fast_forward_speed)
                  : "Normal Speed",
              ActiveTheme(ov).accent);
}

void ToggleFastStory(OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    int& speed = ov.cfg.host.settings->message_speed;
    if (speed == kInstantMessageSpeed)
    {
        speed = ov.previous_message_speed;
    }
    else
    {
        ov.previous_message_speed = std::exchange(speed, kInstantMessageSpeed);
    }
    SaveCurrentSettings(ov);
    PushToast(ov, speed == kInstantMessageSpeed ? "Fast Story ON" : "Fast Story OFF",
              ActiveTheme(ov).accent);
}

void ReleaseRadial(OverlayState& ov, const RouterOutput& router)
{
    const auto latch = std::exchange(ov.radial_latch, {});
    if (latch.held_vblanks == 0)
    {
        return;
    }
    if (ov.mode == OverlayMode::Radial && ActionHit(router.shell_triggers, InputAction::Menu))
    {
        OpenMenuOnTab(ov, "play");
    }
    else if (latch.armed && ov.mode == OverlayMode::Hidden)
    {
        SetMode(ov, OverlayMode::Radial);
    }
}

void ToggleMenuCommand(OverlayState& ov)
{
    if (ov.mode == OverlayMode::RewindBar)
    {
        CancelRewindBar(ov);
    }
    else if (ov.mode == OverlayMode::Radial)
    {
        ov.radial_latch.armed = false;
        CloseAllMenus(ov);
    }
    else if (ov.mode == OverlayMode::MainMenu && !ov.menu.dialog)
    {
        if (!RequestExitLivePreview(ov))
        {
            CloseAllMenus(ov);
        }
    }
    else if (ov.mode != OverlayMode::MainMenu)
    {
        OpenMenuOnTab(ov, "play");
    }
}

void StepActiveSlot(OverlayState& ov, int delta)
{
    ov.active_slot = core::math::PosMod(ov.active_slot - 1 + delta, kSaveStateSlotCount) + 1;
    PushToast(ov, std::format("Quick Slot {}", ov.active_slot), ActiveTheme(ov).accent);
}

void CycleFastForwardSpeed(OverlayState& ov)
{
    const SettingSpec* spec = FindSetting("qol.fast_forward_speed");
    if (ov.cfg.host.settings == nullptr || spec == nullptr || spec->choices.empty())
    {
        return;
    }
    const int cur =
        ChoiceIndexForValue(*spec, static_cast<int>(ov.cfg.host.settings->fast_forward_speed));
    const auto next_val = static_cast<unsigned>(
        ChoiceValueForIndex(*spec, (cur + 1) % static_cast<int>(spec->choices.size())));
    ov.cfg.host.settings->fast_forward_speed = next_val;
    SaveCurrentSettings(ov);
    PushToast(ov, FormatFastForwardLabel(next_val), ActiveTheme(ov).accent);
}

void CycleMetricsHUDMode(OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    ov.cfg.host.settings->metrics_hud_mode =
        (ov.cfg.host.settings->metrics_hud_mode + 1) % kMetricsHUDModeCount;
    SaveCurrentSettings(ov);
    static constexpr std::array<const char*, kMetricsHUDModeCount> kNames = {
        "Performance HUD: Off", "Performance HUD: Simple", "Performance HUD: Detailed"};
    PushToast(ov, kNames[static_cast<std::size_t>(ov.cfg.host.settings->metrics_hud_mode)],
              ActiveTheme(ov).accent);
}

void ToggleCheatBool(OverlayState& ov, bool CheatSettings::* field)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    bool& flag = ov.cfg.host.settings->cheats.*field;
    flag = !flag;
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(ov.cfg.host.settings->cheats);
    }
    SaveCurrentSettings(ov);
}

void RunCheatAction(OverlayState& ov, void (CheatSystem::*fn)())
{
    if (ov.cfg.host.cheats != nullptr)
    {
        (ov.cfg.host.cheats->*fn)();
    }
}

void CycleCheatMult(OverlayState& ov, int CheatSettings::* field)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    int& mult = ov.cfg.host.settings->cheats.*field;
    mult = NextCheatMultiplier(mult);
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(ov.cfg.host.settings->cheats);
    }
    SaveCurrentSettings(ov);
}

void CycleLevelingSpeed(OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    int& speed = ov.cfg.host.settings->cheats.leveling_speed;
    speed = NextLevelingSpeed(speed);
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(ov.cfg.host.settings->cheats);
    }
    SaveCurrentSettings(ov);
}

struct CommandSpec
{
    OverlayCommandInfo info;
    void (*run)(OverlayState&);
};

constexpr auto kCommandTable = std::to_array<CommandSpec>({
    {{OverlayCommand::Resume, "close", "Resume", false, false}, CloseAllMenus},
    {{OverlayCommand::OpenMenu, "menu", "Menu", false, true},
     [](OverlayState& ov) { OpenMenuOnTab(ov, "play"); }},
    {{OverlayCommand::ToggleMenu, "toggle_menu", "Menu", false, false}, ToggleMenuCommand},
    {{OverlayCommand::ToggleHelp, "help_tab", "Controls", false, false},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::MainMenu && ov.menu.tab_id == "controls")
         {
             CloseAllMenus(ov);
         }
         else
         {
             OpenMenuOnTab(ov, "controls");
         }
     }},
    {{OverlayCommand::ToggleQuickPause, "pause", "Pause", false, true},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::QuickPause)
         {
             CloseAllMenus(ov);
         }
         else if (ov.mode == OverlayMode::Hidden)
         {
             SetMode(ov, OverlayMode::QuickPause);
         }
     }},
    {{OverlayCommand::CardSave, "card_save", "Save to Card", true, true},
     [](OverlayState& ov) { RequestCardSave(ov); }},
    {{OverlayCommand::SaveActiveSlot, "save", "Save State", true, true},
     [](OverlayState& ov) { DoSaveSlot(ov, ov.active_slot); }},
    {{OverlayCommand::LoadActiveSlot, "load", "Load State", true, true},
     [](OverlayState& ov) { DoLoadSlot(ov, ov.active_slot); }},
    {{OverlayCommand::PrevSlot, "prev_slot", "Prev Slot", true, false},
     [](OverlayState& ov) { StepActiveSlot(ov, -1); }},
    {{OverlayCommand::NextSlot, "next_slot", "Next Slot", true, false},
     [](OverlayState& ov) { StepActiveSlot(ov, 1); }},
    {{OverlayCommand::OpenRewind, "rewind", "Rewind", true, true},
     [](OverlayState& ov)
     {
         OpenRewindBar(ov);
         if (ov.mode != OverlayMode::RewindBar)
         {
             CloseAllMenus(ov);
         }
     }},
    {{OverlayCommand::ToggleRewind, "toggle_rewind", "Rewind", true, false},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::RewindBar)
         {
             CancelRewindBar(ov);
         }
         else
         {
             OpenRewindBar(ov);
         }
     }},
    {{OverlayCommand::ToggleFastForward, "fast_forward", "Fast-Forward", true, true},
     ToggleFastForward},
    {{OverlayCommand::CycleFastForwardSpeed, "ff_speed", "FF Speed", true, false},
     CycleFastForwardSpeed},
    {{OverlayCommand::ToggleFastStory, "fast_story", "Text Speed", true, true}, ToggleFastStory},
    {{OverlayCommand::ToggleFullscreen, "fullscreen", "Fullscreen", false, true},
     [](OverlayState& ov)
     {
         if (ov.cfg.host.settings != nullptr)
         {
             ov.cfg.host.settings->fullscreen = !platform::IsFullscreen();
             SaveCurrentSettings(ov);
         }
     }},
    {{OverlayCommand::TakeScreenshot, "screenshot", "Screenshot", false, true},
     [](OverlayState& ov)
     {
         if (ov.mode != OverlayMode::Hidden)
         {
             CloseAllMenus(ov);
         }
         ov.pending_screenshot = true;
     }},
    {{OverlayCommand::CycleMetricsHUD, "hud_cycle", "Cycle HUD", false, true}, CycleMetricsHUDMode},
    {{OverlayCommand::ToggleNoEncounters, "no_encounters", "No Encounters", true, true},
     [](OverlayState& ov) { ToggleCheatBool(ov, &CheatSettings::no_random_encounters); }},
    {{OverlayCommand::ToggleFastRun, "fast_run", "Fast Run", true, true},
     [](OverlayState& ov) { ToggleCheatBool(ov, &CheatSettings::fast_run); }},
    {{OverlayCommand::RestoreParty, "heal_party", "Heal Party", true, true},
     [](OverlayState& ov) { RunCheatAction(ov, &CheatSystem::RequestRestoreParty); }},
    {{OverlayCommand::GrantMaxZenny, "max_zenny", "Max Zenny", true, true},
     [](OverlayState& ov) { RunCheatAction(ov, &CheatSystem::RequestMaxZenny); }},
    {{OverlayCommand::CycleLevelingSpeed, "cycle_leveling_speed", "Leveling Speed", true, true},
     [](OverlayState& ov) { CycleLevelingSpeed(ov); }},
    {{OverlayCommand::CycleZennyMultiplier, "cycle_zenny_multiplier", "Zenny Mult", true, true},
     [](OverlayState& ov) { CycleCheatMult(ov, &CheatSettings::zenny_multiplier); }},
    {{OverlayCommand::CycleDropRateMultiplier, "cycle_drop_rate_multiplier", "Drop Mult", true,
      true},
     [](OverlayState& ov) { CycleCheatMult(ov, &CheatSettings::drop_rate_multiplier); }},
    {{OverlayCommand::CycleItemMultiplier, "cycle_item_multiplier", "Item Mult", true, true},
     [](OverlayState& ov) { CycleCheatMult(ov, &CheatSettings::item_multiplier); }},
    {{OverlayCommand::PromptSoftReset, "prompt_reset", "Soft Reset", false, true},
     OpenSoftResetDialog},
    {{OverlayCommand::SoftReset, "soft_reset", "Soft Reset", false, false}, ExecuteSoftReset},
    {{OverlayCommand::OpenConsole, "console", "Console", false, false}, OpenConsole},
    {{OverlayCommand::ExitGame, "quit", "Exit Game", false, false},
     [](OverlayState&) { platform::RequestQuit(); }},
    {{OverlayCommand::PromptReturnToTitle, "prompt_title", "Return to Title", false, true},
     OpenReturnToTitleDialog},
    {{OverlayCommand::ReturnToTitle, "return_to_title", "Return to Title", false, false},
     ExecuteReturnToTitle},
    {{OverlayCommand::TogglePocketGuide, "pocket_guide", "Pocket Guide", false, true},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::PocketGuide)
         {
             CloseMenuTool(ov);
         }
         else
         {
             OpenPocketGuide(ov);
         }
     }},
});

[[maybe_unused]] constexpr bool SaveStateCommand(OverlayCommand cmd) noexcept
{
    return cmd == OverlayCommand::SaveActiveSlot || cmd == OverlayCommand::LoadActiveSlot ||
           cmd == OverlayCommand::PrevSlot || cmd == OverlayCommand::NextSlot ||
           cmd == OverlayCommand::OpenRewind || cmd == OverlayCommand::ToggleRewind;
}

bool CommandAvailable(OverlayCommand cmd) noexcept
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        if (SaveStateCommand(cmd))
        {
            return false;
        }
    }
    return true;
}

constexpr auto kCommandInfos = []()
{
    std::array<OverlayCommandInfo, kCommandTable.size()> out{};
    for (std::size_t i = 0U; i < kCommandTable.size(); ++i)
    {
        out[i] = kCommandTable[i].info;
    }
    return out;
}();

const CommandSpec* FindCommandSpec(OverlayCommand cmd) noexcept
{
    if (!CommandAvailable(cmd))
    {
        return nullptr;
    }
    for (const CommandSpec& spec : kCommandTable)
    {
        if (spec.info.id == cmd)
        {
            return &spec;
        }
    }
    return nullptr;
}

struct HotkeyCommand
{
    InputAction action;
    OverlayCommand cmd;
    bool exclusive;
};

constexpr std::array<HotkeyCommand, 14> kHotkeyCommands = {{
    {InputAction::Menu, OverlayCommand::ToggleMenu, true},
    {InputAction::Help, OverlayCommand::ToggleHelp, true},
    {InputAction::PocketGuide, OverlayCommand::TogglePocketGuide, true},
    {InputAction::Fullscreen, OverlayCommand::ToggleFullscreen, false},
    {InputAction::Screenshot, OverlayCommand::TakeScreenshot, false},
    {InputAction::PrevSlot, OverlayCommand::PrevSlot, false},
    {InputAction::NextSlot, OverlayCommand::NextSlot, false},
    {InputAction::QuickSave, OverlayCommand::SaveActiveSlot, false},
    {InputAction::QuickLoad, OverlayCommand::LoadActiveSlot, false},
    {InputAction::Rewind, OverlayCommand::ToggleRewind, false},
    {InputAction::Pause, OverlayCommand::ToggleQuickPause, false},
    {InputAction::SoftReset, OverlayCommand::PromptSoftReset, false},
    {InputAction::FastForwardCycle, OverlayCommand::CycleFastForwardSpeed, false},
    {InputAction::MetricsHUD, OverlayCommand::CycleMetricsHUD, false},
}};

struct RadialSlot
{
    OverlayCommand command = OverlayCommand::Count;
    std::string_view label;
    const SettingSpec* setting = nullptr;
};

RadialSlot CommandSlot(const OverlayCommandInfo& info) noexcept
{
    // Confirm toggles the mode; horizontal/wheel adjusts its speed when available.
    const SettingSpec* setting = nullptr;
    switch (info.id)
    {
    case OverlayCommand::ToggleFastStory:
        setting = FindSetting("qol.message_speed");
        break;
    case OverlayCommand::ToggleFastRun:
        setting = FindSetting("qol.fast_run_speed");
        break;
    default:
        break;
    }
    return {info.id, info.label, setting};
}

RadialSlot ResolveRadialSlot(const OverlayState& ov, int index) noexcept
{
    const auto idx = static_cast<std::size_t>(core::math::Clamp(index, 0, kRadialCount - 1));
    if (ov.cfg.host.settings != nullptr)
    {
        constexpr std::string_view kSettingPrefix = "setting:";
        const std::string_view id = ov.cfg.host.settings->radial_slots[idx];
        if (id.starts_with(kSettingPrefix))
        {
            const SettingSpec* spec = FindSetting(id.substr(kSettingPrefix.size()));
            if (spec != nullptr && IsRadialSetting(*spec))
            {
                return {OverlayCommand::Count, spec->label, spec};
            }
            return {OverlayCommand::Count, "Unavailable", nullptr};
        }
        if (const OverlayCommandInfo* found = FindOverlayCommand(id);
            found != nullptr && found->radial_assignable)
        {
            return CommandSlot(*found);
        }
    }
    if (const CommandSpec* fallback = FindCommandSpec(kDefaultRadialCommands[idx]);
        fallback != nullptr)
    {
        return CommandSlot(fallback->info);
    }
    return {kCommandInfos[0].id, kCommandInfos[0].label, nullptr};
}

bool UsesSaveSlot(const RadialSlot& slot)
{
    return slot.command == OverlayCommand::SaveActiveSlot ||
           slot.command == OverlayCommand::LoadActiveSlot;
}

bool RadialSlotDisabled(const OverlayState& ov, const RadialSlot& slot) noexcept
{
    const bool locked = AssistsLocked(ov);
    if (slot.setting != nullptr)
    {
        return locked && slot.setting->vanilla_off;
    }
    if (slot.command == OverlayCommand::CardSave &&
        (!ov.cfg.host.open_card_save || !HasGameSession(ov)))
    {
        return true;
    }
    if (slot.command == OverlayCommand::OpenRewind &&
        (!ov.cfg.host.settings || !ov.cfg.host.settings->rewind_enabled ||
         RewindFrameCount(ov) == 0U))
    {
        return true;
    }
    return slot.command == OverlayCommand::Count ||
           (locked && CommandDisabledInVanilla(slot.command));
}

void ExecuteRadialSelection(OverlayState& ov, int index)
{
    const RadialSlot slot = ResolveRadialSlot(ov, index);
    const bool adjusted =
        (slot.command == OverlayCommand::ToggleFastStory && ov.radial.message_speed_adjusted) ||
        (slot.command == OverlayCommand::ToggleFastRun && ov.radial.fast_run_speed_adjusted);
    CloseAllMenus(ov);
    if (index < 0 || index >= kRadialCount || adjusted || RadialSlotDisabled(ov, slot) ||
        slot.command == OverlayCommand::Count)
    {
        return;
    }
    DispatchCommand(ov, slot.command);
}

int PickRadial(ui::Vec2 center, float inner_r, float outer_r, ui::Vec2 stick, const ui::Vec2& mouse,
               bool mouse_moved)
{
    float angle = 0.0F;
    if ((stick.x * stick.x) + (stick.y * stick.y) >= kRadialStickThreshold * kRadialStickThreshold)
    {
        angle = std::atan2(stick.y, stick.x);
    }
    else if (mouse_moved)
    {
        const float dx = mouse.x - center.x;
        const float dy = mouse.y - center.y;
        const float d2 = (dx * dx) + (dy * dy);
        constexpr float kOuterPickFactor = 1.5F;
        if (d2 < (inner_r * inner_r) || d2 > (outer_r * outer_r * kOuterPickFactor))
        {
            return -1;
        }
        angle = std::atan2(dy, dx);
    }
    else
    {
        return -1;
    }
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float shifted = std::fmod(angle + kHalfPi + (sector * kRadialHalf) + kTwoPi, kTwoPi);
    return static_cast<int>(shifted / sector) % kRadialCount;
}

std::string FastForwardBadge(const OverlayState& ov)
{
    const unsigned speed = ov.cfg.host.settings != nullptr
                               ? ov.cfg.host.settings->fast_forward_speed
                               : kDefaultFastForwardSpeed;
    const char* state = ov.fast_forward_active ? "ON" : "OFF";
    return speed == kUncappedFastForwardSpeed ? std::format("{} Max", state)
                                              : std::format("{} {}x", state, speed);
}

std::string CheatMultiplierBadge(OverlayCommand cmd, const Settings* s)
{
    if (s == nullptr)
    {
        return {};
    }
    if (cmd == OverlayCommand::CycleLevelingSpeed)
    {
        return std::format("{}%", s->cheats.leveling_speed);
    }
    if (cmd == OverlayCommand::CycleZennyMultiplier)
    {
        return std::format("{}x", s->cheats.zenny_multiplier);
    }
    if (cmd == OverlayCommand::CycleDropRateMultiplier)
    {
        return std::format("{}x", s->cheats.drop_rate_multiplier);
    }
    return std::format("{}x", s->cheats.item_multiplier);
}

std::string SettingBadgeText(const OverlayState& ov, const RadialSlot& slot)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return {};
    }
    const ui::Row row =
        ui::MakeSettingRow(*slot.setting, *ov.cfg.host.settings, &ov.dynamic_choices);
    return row.get != nullptr ? row.ValueText(row.get()) : std::string{};
}

std::string CheatBadgeText(const OverlayState& ov, OverlayCommand cmd)
{
    const Settings* st = ov.cfg.host.settings;
    switch (cmd)
    {
    case OverlayCommand::ToggleNoEncounters:
        return (st != nullptr && st->cheats.no_random_encounters) ? "ON" : "";
    case OverlayCommand::ToggleFastRun:
        return (st != nullptr && st->cheats.fast_run) ? "ON" : "";
    default:
        return CheatMultiplierBadge(cmd, st);
    }
}

std::string CommandBadgeText(const OverlayState& ov, OverlayCommand cmd)
{
    switch (cmd)
    {
    case OverlayCommand::SaveActiveSlot:
    case OverlayCommand::LoadActiveSlot:
        return ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary.occupied
                   ? std::format("Slot {}", ov.active_slot)
                   : std::format("Slot {} - Empty", ov.active_slot);
    case OverlayCommand::ToggleFastForward:
        return FastForwardBadge(ov);
    case OverlayCommand::OpenRewind:
    {
        if (ov.cfg.host.settings == nullptr || !ov.cfg.host.settings->rewind_enabled)
        {
            return "Off";
        }
        if (RewindFrameCount(ov) == 0U)
        {
            return "Empty";
        }
        constexpr float kMinWholeSecondThreshold = 0.5F;
        const float sec = RewindBufferedSeconds(ov);
        return sec >= kMinWholeSecondThreshold ? std::format("{:.0f}s", sec) : "<1s";
    }
    case OverlayCommand::ToggleNoEncounters:
    case OverlayCommand::ToggleFastRun:
    case OverlayCommand::CycleLevelingSpeed:
    case OverlayCommand::CycleZennyMultiplier:
    case OverlayCommand::CycleDropRateMultiplier:
    case OverlayCommand::CycleItemMultiplier:
        return CheatBadgeText(ov, cmd);
    default:
        return {};
    }
}

std::string RadialBadgeText(const OverlayState& ov, int index)
{
    const RadialSlot slot = ResolveRadialSlot(ov, index);
    if (slot.setting != nullptr)
    {
        return SettingBadgeText(ov, slot);
    }
    return CommandBadgeText(ov, slot.command);
}

std::size_t RadialCommandIcon16(OverlayCommand cmd) noexcept
{
    struct IconEntry
    {
        OverlayCommand cmd;
        std::size_t icon;
    };

    static constexpr std::size_t kIconFastForward = 4U;
    static constexpr std::size_t kIconReset = 5U;
    static constexpr std::size_t kIconRewind = 6U;
    static constexpr std::size_t kIconNoEncounters = 7U;
    static constexpr std::size_t kIconHeal = 8U;
    static constexpr std::size_t kDefaultIcon = 9U;
    static constexpr std::size_t kIconMenu = 10U;
    static constexpr std::size_t kIconSave = 12U;
    static constexpr std::size_t kIconLoad = 13U;
    static constexpr std::size_t kIconTextSpeed = 14U;
    static constexpr std::size_t kIconScreenshot = 15U;
    static constexpr std::size_t kIconZenny = 16U;
    static constexpr std::array<IconEntry, 13> kIcons = {{
        {OverlayCommand::SaveActiveSlot, kIconSave},
        {OverlayCommand::LoadActiveSlot, kIconLoad},
        {OverlayCommand::CardSave, kIconSave},
        {OverlayCommand::OpenRewind, kIconRewind},
        {OverlayCommand::ToggleFastForward, kIconFastForward},
        {OverlayCommand::ToggleFastStory, kIconTextSpeed},
        {OverlayCommand::OpenMenu, kIconMenu},
        {OverlayCommand::TakeScreenshot, kIconScreenshot},
        {OverlayCommand::RestoreParty, kIconHeal},
        {OverlayCommand::GrantMaxZenny, kIconZenny},
        {OverlayCommand::ToggleNoEncounters, kIconNoEncounters},
        {OverlayCommand::PromptSoftReset, kIconReset},
        {OverlayCommand::PromptReturnToTitle, kIconReset},
    }};

    for (const IconEntry& e : kIcons)
    {
        if (e.cmd == cmd)
        {
            return e.icon;
        }
    }
    return kDefaultIcon;
}

// Use the same rectangles for drawing and hit testing. Keep space beside the hub
// for the two side columns even at 4:3 and at integer font scale boundaries.
ui::Rect GameRadialCard(ui::Vec2 center, float radius, float scale, int index)
{
    constexpr std::array<int, kRadialCount> kColumn{0, 1, 1, 0, -1, -1};
    constexpr std::array<int, kRadialCount> kRow{-2, -1, 1, 2, 1, -1};
    const auto i = static_cast<std::size_t>(index);
    const float half_w = std::min(center.x * 0.32F, 66.0F * scale);
    const float half_h = std::min(radius * 0.17F, 20.0F * scale);
    const float dx = half_w + std::min(center.x * 0.31F, 66.0F * scale);
    const float x = std::round(center.x + (static_cast<float>(kColumn[i]) * dx));
    const float y = std::round(center.y + (static_cast<float>(kRow[i]) * radius * 0.40F));
    return {x - half_w, y - half_h, x + half_w, y + half_h};
}

void DrawGameRadialCard(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float radius,
                        int index, bool hot, const ui::UITheme& ui_theme)
{
    constexpr float kSpokeAlpha = 0.55F;
    constexpr float kCardAlpha = 0.96F;
    constexpr float kCursorPadPx = 2.0F;
    constexpr float kGlyphH = 12.0F;
    const RadialSlot wedge = ResolveRadialSlot(ov, index);
    if (RadialSlotDisabled(ov, wedge))
    {
        return;
    }
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = kGlyphH * sf;
    const ui::Rect card = GameRadialCard(center, radius, sf, index);
    const float mx = (card.x0 + card.x1) * kRadialHalf;
    const float my = (card.y0 + card.y1) * kRadialHalf;
    c.Line(center, {mx, my}, ui::Color(hot ? ui_theme.accent : ui_theme.border, kSpokeAlpha), sf);
    ui::DrawGameSubBox(c, card, ui_theme, kCardAlpha, hot, false);
    constexpr float kIcon16Px = 16.0F;
    const float icon_x = card.x0 + (6.0F * sf);
    ui::DrawGameIcon16(c, {icon_x, card.y0 + ((card.H() - (kIcon16Px * sf)) * kRadialHalf)},
                       RadialCommandIcon16(wedge.command), px, ui_theme, 1.0F);
    const float tx = icon_x + (20.0F * sf);
    const float avail_w = std::max(1.0F, card.x1 - tx - (5.0F * sf));
    const std::string label = ui::FitUIText(c, wedge.label, font_px, avail_w, ui_theme, true);
    const std::string badge = RadialBadgeText(ov, index);
    const ui::Vec2 lt = ui::MeasureUIText(c, label, font_px, ui_theme, true);
    const float sub_f = font_px;
    const float ty = card.y0 + ((card.H() - lt.y - (badge.empty() ? 0.0F : sub_f)) * kRadialHalf);
    ui::DrawUIText(c, {tx, ty}, font_px, hot ? ui_theme.accent : ui_theme.text_primary, 1.0F, label,
                   ui_theme, true, hot);
    if (!badge.empty())
    {
        ui::DrawUIText(c, {tx, ty + lt.y}, sub_f,
                       badge.starts_with("ON") ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
                       ui::FitUIText(c, badge, sub_f, avail_w, ui_theme), ui_theme);
    }
    if (hot)
    {
        constexpr float kCursorSpace = 25.0F;
        if (card.x0 >= kCursorSpace * sf)
        {
            ui::DrawCursorSprite(c, {card.x0 + (kCursorPadPx * sf), my}, font_px, ui_theme, 1.0F);
        }
        c.Note(ui::ProbeKind::Region, "focus", card);
    }
    c.Note(ui::ProbeKind::Label, label, ui::Rect{tx, ty, tx + lt.x, ty + lt.y});
}

std::pair<std::string, std::string> RadialHubText(const OverlayState& ov, int hovered)
{
    const RadialSlot slot = ResolveRadialSlot(ov, hovered);
    if (hovered < 0 || RadialSlotDisabled(ov, slot))
    {
        return {std::string(ov.localization.Text("menu.hint.select", "Select")),
                std::string(ov.localization.Text("radial.hint.close", "Close"))};
    }
    if (slot.command == OverlayCommand::ToggleFastForward)
    {
        return {"Speed", std::format("<  {}  >", FastForwardBadge(ov))};
    }
    if (UsesSaveSlot(slot))
    {
        const auto label = ov.localization.Text("radial.hint.slot", "Slot");
        return {std::string(label), std::format("<  {}  >", ov.active_slot)};
    }
    if (slot.setting != nullptr)
    {
        return {std::string(ov.localization.Text("menu.hint.adjust", "Adjust")),
                SettingBadgeText(ov, slot)};
    }
    return {std::string(slot.label),
            std::string(ov.localization.Text("menu.hint.confirm", "Confirm"))};
}

void DrawGameRadialHub(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                       int hovered, const ui::UITheme& ui_theme)
{
    constexpr float kHubAlpha = 0.98F;
    constexpr float kHubGapPx = 2.0F;
    constexpr float kGlyphH = 12.0F;
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = kGlyphH * sf;
    const float hw = std::min(center.x * 0.28F, 56.0F * sf);
    const float hh = std::min(inner * 0.60F, 21.0F * sf);
    const ui::Rect hub_r{std::floor(center.x - hw), std::floor(center.y - hh),
                         std::floor(center.x + hw), std::floor(center.y + hh)};
    ui::DrawGameSubBox(c, hub_r, ui_theme, kHubAlpha, false, true);
    auto [hub, sub] = RadialHubText(ov, hovered);
    const std::string fit =
        ui::FitUIText(c, hub, font_px, std::max(1.0F, hub_r.W() - (kGlyphH * sf)), ui_theme, true);
    const ui::Vec2 ht = ui::MeasureUIText(c, fit, font_px, ui_theme, true);
    const float sub_f =
        hub_r.H() >= font_px * 3.0F ? font_px : (static_cast<float>(std::max(1, px - 1)) * kGlyphH);
    sub = ui::FitUIText(c, sub, sub_f, hub_r.W() - (kGlyphH * sf), ui_theme);
    const ui::Vec2 st = ui::MeasureUIText(c, sub, sub_f, ui_theme);
    const float y0 = hub_r.y0 + ((hub_r.H() - (ht.y + st.y + (kHubGapPx * sf))) * kRadialHalf);
    ui::DrawUIText(c, {center.x - (ht.x * kRadialHalf), y0}, font_px, ui_theme.accent, 1.0F, fit,
                   ui_theme, true);
    ui::DrawUIText(c, {center.x - (st.x * kRadialHalf), y0 + ht.y + (kHubGapPx * sf)}, sub_f,
                   ui_theme.text_secondary, 1.0F, sub, ui_theme);
}

void AdjustRadialSetting(OverlayState& ov, const SettingSpec& spec, int direction)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    ui::Row row = ui::MakeSettingRow(spec, *ov.cfg.host.settings, &ov.dynamic_choices);
    if (row.get == nullptr || row.set == nullptr)
    {
        return;
    }
    const int current = row.get();
    const std::int64_t min_v = row.slider ? row.HardMin() : row.min;
    const std::int64_t max_v = row.slider ? row.HardMax() : row.max;
    const std::int64_t steps = max_v - min_v + 1;
    if (steps <= 0)
    {
        return;
    }
    const std::int64_t step = std::max<std::int64_t>(1, row.step);
    const std::int64_t next64 =
        row.slider
            ? core::math::Clamp<std::int64_t>(static_cast<std::int64_t>(current) +
                                                  (static_cast<std::int64_t>(direction) * step),
                                              min_v, max_v)
            : min_v +
                  core::math::PosMod(static_cast<std::int64_t>(current) - min_v + direction, steps);
    const int next = static_cast<int>(next64);
    if (next == current)
    {
        return;
    }
    if (spec.id == "qol.message_speed")
    {
        ov.radial.message_speed_adjusted = true;
        if (ov.cfg.host.settings->message_speed != kInstantMessageSpeed)
        {
            ov.previous_message_speed = ov.cfg.host.settings->message_speed;
        }
    }
    if (spec.id == "qol.fast_run_speed")
    {
        ov.radial.fast_run_speed_adjusted = true;
    }
    row.set(next);
    SaveCurrentSettings(ov);
    PlayUISfx(ov, runtime::SkinSfxID::Toggle);
}

void StepRadialAdjustment(OverlayState& ov, int dir)
{
    if (dir == 0)
    {
        return;
    }
    const RadialSlot slot =
        ov.radial.hovered >= 0 ? ResolveRadialSlot(ov, ov.radial.hovered) : RadialSlot{};
    const SettingSpec* adjustment = slot.command == OverlayCommand::ToggleFastForward
                                        ? FindSetting("qol.fast_forward_speed")
                                        : slot.setting;
    if (adjustment != nullptr)
    {
        if (!RadialSlotDisabled(ov, slot))
        {
            AdjustRadialSetting(ov, *adjustment, dir);
        }
        return;
    }
    if (UsesSaveSlot(slot) && !RadialSlotDisabled(ov, slot))
    {
        ov.active_slot = core::math::PosMod(ov.active_slot - 1 + dir, kSaveStateSlotCount) + 1;
        PlayUISfx(ov, runtime::SkinSfxID::Toggle);
    }
}

void StepRadialDirection(OverlayState& ov)
{
    const auto pressed = [&](ui::NavKey key) { return (ov.nav_fired & ui::Bit(key)) != 0U; };
    const bool vertical = pressed(ui::NavKey::Up) || pressed(ui::NavKey::Down);
    if (!vertical && !pressed(ui::NavKey::Left) && !pressed(ui::NavKey::Right))
    {
        return;
    }
    const int step = pressed(ui::NavKey::Left) ? -1 : 1;
    int index = vertical ? (pressed(ui::NavKey::Up) ? 0 : kRadialCount / 2)
                         : (ov.radial.hovered < 0 && step < 0 ? 0 : ov.radial.hovered) + step;
    for (int i = 0; i < kRadialCount; ++i, index += step)
    {
        const int next = core::math::PosMod(index, kRadialCount);
        if (!RadialSlotDisabled(ov, ResolveRadialSlot(ov, next)))
        {
            ov.radial.hovered = next;
            PlayUISfx(ov, runtime::SkinSfxID::Move);
            return;
        }
    }
    ov.radial.hovered = -1;
}

int RadialAdjustmentDirection(const OverlayState& ov, const ui::InputState& in)
{
    if (in.mouse_wheel != 0.0F)
    {
        if (ov.radial.hovered < 0)
        {
            return 0;
        }
        return in.mouse_wheel > 0.0F ? 1 : -1;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::TabPrev)) != 0U)
    {
        return -1;
    }
    return (ov.nav_fired & ui::Bit(ui::NavKey::TabNext)) != 0U ? 1 : 0;
}

int PointerSelection(ui::Vec2 center, float inner, float outer, ui::Vec2 mouse, float scale)
{
    if (scale <= 0.0F)
    {
        return PickRadial(center, inner, outer, {}, mouse, true);
    }
    for (int i = 0; i < kRadialCount; ++i)
    {
        if (GameRadialCard(center, outer, scale, i).Contains(mouse))
        {
            return i;
        }
    }
    return -1;
}

void StepRadialInput(OverlayState& ov, ui::Vec2 center, float inner, float outer,
                     const ui::InputState& in, float card_scale)
{
    const bool moved = ov.radial.origin_set && (in.mouse_pos.x != ov.radial.mouse_origin.x ||
                                                in.mouse_pos.y != ov.radial.mouse_origin.y);
    ov.radial.origin_set = true;
    ov.radial.mouse_origin = in.mouse_pos;
    const PadDeviceState pad = ActivePadState(ov);
    const auto len2 = [](float x, float y) { return (x * x) + (y * y); };
    const ui::Vec2 stick = len2(pad.right_x, pad.right_y) >= len2(pad.left_x, pad.left_y)
                               ? ui::Vec2{pad.right_x, pad.right_y}
                               : ui::Vec2{pad.left_x, pad.left_y};
    const bool active = len2(stick.x, stick.y) >= kRadialStickThreshold * kRadialStickThreshold;
    if (moved || in.mouse_left_clicked || in.mouse_wheel != 0.0F)
    {
        ov.radial.hovered = PointerSelection(center, inner, outer, in.mouse_pos, card_scale);
    }
    else if (active)
    {
        ov.radial.hovered = PickRadial(center, inner, outer, stick, {}, false);
    }
    else
    {
        StepRadialDirection(ov);
    }
    if (ov.radial.hovered >= 0 && RadialSlotDisabled(ov, ResolveRadialSlot(ov, ov.radial.hovered)))
    {
        ov.radial.hovered = -1;
    }
    StepRadialAdjustment(ov, RadialAdjustmentDirection(ov, in));
}

void ActivateRadialSelection(OverlayState& ov)
{
    const auto slot = ResolveRadialSlot(ov, ov.radial.hovered);
    if (ov.radial.hovered >= 0 && slot.setting != nullptr && slot.command == OverlayCommand::Count)
    {
        StepRadialAdjustment(ov, 1);
        return;
    }
    ov.radial_latch.armed = false;
    ExecuteRadialSelection(ov, ov.radial.hovered);
}

void DrawRadialSectorBadge(const ui::Canvas& c, float cx, float y, std::string_view badge,
                           float sub_f, const ui::UITheme& ui_theme)
{
    if (badge.empty())
    {
        return;
    }
    const bool is_on = badge.starts_with("ON");
    const ui::Color4 off_fg =
        badge.ends_with("Empty") ? ui_theme.text_muted : ui_theme.text_secondary;
    const ui::Color4 fg = is_on ? ui_theme.backdrop : off_fg;
    ui::DrawPillBadge(c, {cx - (ui::MeasurePillBadge(c, badge, sub_f) * kRadialHalf), y}, badge,
                      sub_f, is_on ? ui_theme.accent : ui_theme.rail, fg, 1.0F);
}

void DrawRadialSector(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                      float outer, int index, bool hot, float font_px, const ui::UITheme& ui_theme)
{
    const RadialSlot wedge = ResolveRadialSlot(ov, index);
    if (RadialSlotDisabled(ov, wedge))
    {
        return;
    }
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float a0 = -kHalfPi - (sector * kRadialHalf) + (static_cast<float>(index) * sector);
    constexpr std::size_t kPolyVerts = (static_cast<std::size_t>(kArcSegments) + 1U) * 2U;
    std::array<ui::Vec2, kPolyVerts> poly{};
    for (int s = 0; s <= kArcSegments; ++s)
    {
        const float a = a0 + (sector * static_cast<float>(s) / static_cast<float>(kArcSegments));
        poly[static_cast<std::size_t>(s)] = {center.x + (std::cos(a) * outer),
                                             center.y + (std::sin(a) * outer)};
        poly[(static_cast<std::size_t>(kArcSegments) * 2U) + 1U - static_cast<std::size_t>(s)] = {
            center.x + (std::cos(a) * inner), center.y + (std::sin(a) * inner)};
    }
    const ui::Color32 fill_col = ui::Color(hot ? ui_theme.card_active : ui_theme.card);
    for (std::size_t s = 0U; s < static_cast<std::size_t>(kArcSegments); ++s)
    {
        const ui::Vec2 o0 = poly[s];
        const ui::Vec2 o1 = poly[s + 1U];
        const ui::Vec2 i1 = poly[kPolyVerts - 2U - s];
        const ui::Vec2 i0 = poly[kPolyVerts - 1U - s];
        c.TriangleFilled(o0, o1, i1, fill_col);
        c.TriangleFilled(o0, i1, i0, fill_col);
    }
    c.Polyline(poly, ui::Color(hot ? ui_theme.accent : ui_theme.border),
               hot ? c.Px(kRadialHotBorderPx) : 1.0F, true);
    const float mid = a0 + (sector * kRadialHalf);
    const float lr = (inner + outer) * kRadialHalf;
    const std::string label =
        c.Fit(wedge.label, font_px, (outer - inner) * kRadialLabelWidthRatio, true);
    const ui::Vec2 t = c.Measure(label, font_px, true);
    const std::string badge = RadialBadgeText(ov, index);
    const float sub_f = font_px * kRadialSubFontRatio;
    const ui::Vec2 p(center.x + (std::cos(mid) * lr) - (t.x * kRadialHalf),
                     center.y + (std::sin(mid) * lr) - (t.y * kRadialHalf) -
                         (badge.empty() ? 0.0F : sub_f * kRadialHalf));
    c.Text(p, font_px, ui::Color(hot ? ui_theme.accent : ui_theme.text_primary), label, true);
    const ui::Rect lbl_rect{p.x, p.y, p.x + t.x, p.y + t.y};
    c.Note(ui::ProbeKind::Label, label, lbl_rect);
    if (hot)
    {
        c.Note(ui::ProbeKind::Region, "focus", lbl_rect);
    }
    DrawRadialSectorBadge(c, center.x + (std::cos(mid) * lr), p.y + t.y, badge, sub_f, ui_theme);
}

void DrawRadialHub(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                   int hovered, float font_px, const ui::UITheme& ui_theme)
{
    c.CircleFilled(center, inner - c.Px(kRadialHubInsetPx), ui::Color(ui_theme.rail));
    const auto [hub, sub] = RadialHubText(ov, hovered);
    const float hub_font = font_px * kRadialHubFontRatio;
    const std::string fit = c.Fit(hub, hub_font, inner * kRadialHubWidthRatio, true);
    const ui::Vec2 ht = c.Measure(fit, hub_font, true);
    const float sub_font = font_px * kRadialSubFontRatio;
    const ui::Vec2 st = c.Measure(sub, sub_font);
    constexpr float kHubSubGapFrac = 0.2F;
    c.Text(ui::Vec2(center.x - (ht.x * kRadialHalf), center.y - ht.y), hub_font,
           ui::Color(ui_theme.accent), fit, true);
    c.Text(ui::Vec2(center.x - (st.x * kRadialHalf), center.y + (sub_font * kHubSubGapFrac)),
           sub_font, ui::Color(ui_theme.text_secondary), sub);
}

std::array<ui::HintSpec, kRadialHintCount>
RadialHints(const OverlayState& ov, std::array<std::string, kRadialHintCount>& labels)
{
    std::array<ui::HintSpec, kRadialHintCount> hints = {{
        ui::kRadialHints[0],
        ui::kRadialHints[1],
        {"Select", {ui::NavKey::Left, ui::NavKey::Right}},
        {"Confirm", {ui::NavKey::Confirm, ui::NavKey::Count}},
        {"Cancel", {ui::NavKey::Back, ui::NavKey::Count}},
    }};
    std::array<std::string_view, kRadialHintCount> ids = {"radial.hint.close", "radial.hint.slot",
                                                          "menu.hint.select", "menu.hint.confirm",
                                                          "menu.hint.cancel"};
    const auto slot =
        ov.radial.hovered >= 0 ? ResolveRadialSlot(ov, ov.radial.hovered) : RadialSlot{};
    const bool speed = slot.command == OverlayCommand::ToggleFastForward ||
                       slot.command == OverlayCommand::ToggleFastStory ||
                       slot.command == OverlayCommand::ToggleFastRun;
    const bool disabled = ov.radial.hovered < 0 || RadialSlotDisabled(ov, slot);
    if (disabled || (!UsesSaveSlot(slot) && !speed && !slot.setting))
    {
        hints[1] = hints.back();
        ids[1] = ids.back();
        hints.back() = {};
    }
    else if (speed || slot.setting)
    {
        const bool keyboard = ActiveDevice(ov) == ui::Device::Keyboard;
        hints[1].label =
            keyboard ? (speed ? "Speed / wheel" : "Adjust / wheel") : (speed ? "Speed" : "Adjust");
        ids[1] = keyboard ? (speed ? "radial.hint.speed_wheel" : "radial.hint.adjust_wheel")
                          : (speed ? "radial.hint.speed" : "menu.hint.adjust");
    }
    if (disabled || (slot.command == OverlayCommand::LoadActiveSlot &&
                     !ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary.occupied))
    {
        hints[3] = {};
    }
    for (std::size_t i = 0; i < hints.size(); ++i)
    {
        if (hints[i].label[0] == '\0')
        {
            continue;
        }
        labels[i] = ov.localization.Text(ids[i], hints[i].label);
        hints[i].label = labels[i].c_str();
    }
    return hints;
}

ui::Rect DrawRadialHints(const ui::Canvas& c, ui::Rect area, float font,
                         std::span<const ui::HintSpec> hints, const OverlayState& ov,
                         const ui::UITheme& ui_theme, bool draw)
{
    const float mid = (area.y0 + area.y1) * kRadialHalf;
    const auto first = ui::DrawHints(c, {area.x0, area.y0, area.x1, mid}, font, hints.first(2),
                                     ov.bindings, ActiveDevice(ov), draw, &ui_theme);
    const auto second = ui::DrawHints(c, {area.x0, mid, area.x1, area.y1}, font, hints.subspan(2),
                                      ov.bindings, ActiveDevice(ov), draw, &ui_theme);
    return {area.x0, first.y0, std::max(first.x1, second.x1), second.y1};
}

void DrawRadialLegend(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float outer,
                      float hint_y, float hint_h, float font_px, const ui::UITheme& ui_theme)
{
    const float hint_f = ui_theme.HasGameStyle() ? static_cast<float>(ui::GamePixelScale(c)) * 12.0F
                                                 : (font_px * kRadialHubFontRatio);
    const ui::Rect safe = c.Frame().Safe();
    const float max_w =
        std::min(safe.W(), std::max(outer * 2.0F, safe.W() - (c.Px(kRadialMarginXPx) * 2.0F)));
    std::array<std::string, kRadialHintCount> labels;
    const auto hints = RadialHints(ov, labels);
    const ui::Rect measured = DrawRadialHints(c, {0.0F, hint_y, max_w, hint_y + hint_h}, hint_f,
                                              hints, ov, ui_theme, false);
    if (measured.Empty())
    {
        return;
    }
    constexpr float kLegendPadXEm = 0.85F;
    constexpr float kLegendPadYEm = 0.35F;
    constexpr float kLegendAlpha = 0.92F;
    const float pad_x = hint_f * kLegendPadXEm;
    const float pad_y = hint_f * kLegendPadYEm;
    const float plate_w = measured.W() + (pad_x * 2.0F);
    const float plate_h = measured.H() + (pad_y * 2.0F);
    const ui::Rect plate{center.x - (plate_w * kRadialHalf), hint_y,
                         center.x + (plate_w * kRadialHalf), hint_y + plate_h};
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, plate, ui_theme, kLegendAlpha, false, true);
    }
    else
    {
        ui::DrawThemedPanel(c, plate, ui_theme, kLegendAlpha, hint_f * kRadialHalf);
    }
    c.Note(ui::ProbeKind::Region, "radial-legend", plate);
    DrawRadialHints(c,
                    {plate.x0 + pad_x, plate.y0 + pad_y, plate.x1 - pad_x + 1.0F, plate.y1 - pad_y},
                    hint_f, hints, ov, ui_theme, true);
}

void DrawRadialWheel(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                     float outer, float font_px, const ui::UITheme& ui_theme)
{
    for (int i = 0; i < kRadialCount; ++i)
    {
        if (ui_theme.HasGameStyle())
        {
            DrawGameRadialCard(c, ov, center, outer, i, ov.radial.hovered == i, ui_theme);
        }
        else
        {
            DrawRadialSector(c, ov, center, inner, outer, i, ov.radial.hovered == i, font_px,
                             ui_theme);
        }
    }
    if (ui_theme.HasGameStyle())
    {
        DrawGameRadialHub(c, ov, center, inner, ov.radial.hovered, ui_theme);
    }
    else
    {
        DrawRadialHub(c, ov, center, inner, ov.radial.hovered, font_px, ui_theme);
    }
}

}

void DrawRadialMode(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::UITheme ui_theme = ActiveTheme(ov);
    const ui::UIFrame frame = CurrentFrame(ov);
    const ui::Canvas c(ov.active_backend, frame);
    const ui::Rect safe = frame.Safe();
    const ui::Vec2 center(safe.x0 + (safe.W() * kRadialHalf), safe.y0 + (safe.H() * kRadialHalf));
    const float f = c.Px(kRadialFontPx);
    const float hint_h = ui_theme.HasGameStyle() ? 48.0F * static_cast<float>(ui::GamePixelScale(c))
                                                 : f * kRadialHintHeightRatio;
    const float outer =
        std::min({ui_theme.HasGameStyle() ? safe.H() * 0.34F : c.Px(kRadialOuterMaxPx),
                  (safe.W() * kRadialHalf) - c.Px(kRadialMarginXPx),
                  (safe.H() * kRadialHalf) - hint_h - c.Px(kRadialMarginYPx)});
    const float inner = outer * kRadialInnerRatio;
    const ui::InputState in = c.Input();
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U || in.mouse_right_clicked)
    {
        ov.radial_latch.armed = false;
        CloseAllMenus(ov);
        return;
    }
    StepRadialInput(ov, center, inner, outer, in,
                    ui_theme.HasGameStyle() ? static_cast<float>(ui::GamePixelScale(c)) : 0.0F);
    c.Fill(frame.Window(), ui::Color(ui_theme.backdrop, kRadialBackdropAlpha));
    c.Note(ui::ProbeKind::Region, "radial",
           ui::Rect{center.x - outer, center.y - outer, center.x + outer, center.y + outer});
    DrawRadialWheel(c, ov, center, inner, outer, f, ui_theme);
    DrawRadialLegend(c, ov, center, outer, center.y + outer + c.Px(kRadialHintGapPx), hint_h, f,
                     ui_theme);
    if (in.mouse_left_clicked || (ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        ActivateRadialSelection(ov);
    }
}

bool IsRadialSetting(const SettingSpec& spec) noexcept
{
    if (spec.menu_page == SettingPage::None || spec.apply_mode != ApplyMode::Immediate)
    {
        return false;
    }
    switch (spec.type)
    {
    case SettingType::Bool:
        return spec.get_bool != nullptr && spec.set_bool != nullptr;
    case SettingType::Choice:
        return spec.choices.size() > 1U && spec.get_int != nullptr && spec.set_int != nullptr;
    case SettingType::IntRange:
        return spec.get_int != nullptr && spec.set_int != nullptr && spec.int_max > spec.int_min;
    case SettingType::FloatRange:
        return spec.get_float != nullptr && spec.set_float != nullptr &&
               spec.float_max > spec.float_min;
    case SettingType::String:
    case SettingType::Path:
    case SettingType::StringList:
        return false;
    }
    return false;
}

std::span<const OverlayCommandInfo> OverlayCommandCatalog() noexcept
{
    if constexpr (core::kSaveStatesEnabled)
    {
        return kCommandInfos;
    }
    static const std::vector<OverlayCommandInfo> s_filtered = []()
    {
        std::vector<OverlayCommandInfo> out;
        out.reserve(kCommandInfos.size());
        for (const OverlayCommandInfo& info : kCommandInfos)
        {
            if (CommandAvailable(info.id))
            {
                out.push_back(info);
            }
        }
        return out;
    }();
    return s_filtered;
}

const OverlayCommandInfo* FindOverlayCommand(std::string_view name) noexcept
{
    for (const OverlayCommandInfo& info : OverlayCommandCatalog())
    {
        if (info.name == name)
        {
            return &info;
        }
    }
    return nullptr;
}

bool BindingAvailable(const OverlayState& ov, InputAction action) noexcept
{
    const auto hotkey = std::ranges::find(kHotkeyCommands, action, &HotkeyCommand::action);
    if (hotkey != kHotkeyCommands.end())
    {
        return CommandAvailable(hotkey->cmd) &&
               !(AssistsLocked(ov) && CommandDisabledInVanilla(hotkey->cmd));
    }
    return !AssistsLocked(ov) ||
           (action != InputAction::FastForward && action != InputAction::FastForwardHold);
}

bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept
{
    const CommandSpec* spec = FindCommandSpec(cmd);
    return spec != nullptr && spec->info.vanilla_disabled;
}

void DispatchCommand(OverlayState& ov, OverlayCommand cmd)
{
    const CommandSpec* spec = FindCommandSpec(cmd);
    if (spec == nullptr)
    {
        return;
    }
    if (AssistsLocked(ov) && spec->info.vanilla_disabled)
    {
        return;
    }
    spec->run(ov);
}

void HandleHotkeys(OverlayState& ov, const RouterOutput& router)
{
    if (ov.rebind.active || ov.mode == OverlayMode::Radial)
    {
        return;
    }
    const bool in_rewind = ov.mode == OverlayMode::RewindBar;
    for (const HotkeyCommand& hk : kHotkeyCommands)
    {
        if (in_rewind && hk.action != InputAction::Rewind && hk.action != InputAction::Menu &&
            hk.action != InputAction::Fullscreen && hk.action != InputAction::Screenshot &&
            hk.action != InputAction::MetricsHUD)
        {
            continue;
        }
        if (ActionHit(router.shell_triggers, hk.action))
        {
            DispatchCommand(ov, hk.cmd);
            if (hk.exclusive)
            {
                return;
            }
        }
    }
}

void UpdateFastForward(OverlayState& ov, const RouterOutput& router)
{
    if (ov.cfg.host.settings == nullptr || AssistsLocked(ov))
    {
        ov.fast_forward_toggled = false;
        ov.fast_forward_active = false;
        ov.fast_forward_suppress_hold = false;
        return;
    }
    if (!ActionHit(router.shell_active, InputAction::FastForward))
    {
        ov.fast_forward_suppress_hold = false;
    }
    const bool ff_trig = ov.mode == OverlayMode::Hidden &&
                         ActionHit(router.shell_triggers, InputAction::FastForward);
    const bool prev_ff = ov.fast_forward_active;
    const bool toggle_mode = ov.cfg.host.settings->fast_forward_toggle;
    if (ff_trig && (toggle_mode || ov.fast_forward_toggled))
    {
        const bool was_toggled = ov.fast_forward_toggled;
        ov.fast_forward_toggled = !ov.fast_forward_toggled;
        if (!toggle_mode && was_toggled)
        {
            ov.fast_forward_suppress_hold = true;
        }
    }
    ov.fast_forward_active = ov.fast_forward_toggled || FastForwardHeld(ov, router);
    if (ov.fast_forward_active == prev_ff)
    {
        return;
    }
    SyncEffectiveAudio(ov);
    if (toggle_mode && ff_trig)
    {
        PushToast(ov,
                  ov.fast_forward_active
                      ? FormatFastForwardLabel(ov.cfg.host.settings->fast_forward_speed)
                      : "Normal Speed",
                  ActiveTheme(ov).accent);
    }
}

void UpdateRadial(OverlayState& ov, const RouterOutput& router)
{
    auto& latch = ov.radial_latch;
    if (!router.radial_held)
    {
        ReleaseRadial(ov, router);
        return;
    }
    if (!latch.armed)
    {
        return;
    }
    if (ov.mode != OverlayMode::Hidden)
    {
        latch.armed = false;
        if (ov.mode == OverlayMode::Radial)
        {
            CloseAllMenus(ov);
        }
        return;
    }
    if (++latch.held_vblanks >= kRadialOpenDelayVBlanks)
    {
        latch.armed = false;
        SetMode(ov, OverlayMode::Radial);
    }
}

void UpdateFastForwardAndRadial(OverlayState& ov, const RouterOutput& router)
{
    UpdateFastForward(ov, router);
    UpdateRadial(ov, router);
}
}
